// Notify's actions and hints. Hints an app sends with another type than the spec's are skipped, as are
// the ones Android has no place for (x, y, sound-file, sound-name, action-icons).
#include <functional>

#include "bus.h"
#include "notifications.h"

namespace pcnotify {
namespace {

using HintReader = std::function<int(sd_bus_message*, Notification&)>;

int readText(sd_bus_message* m, std::string& out) {
    int r = pctray::readString(m, out);
    out = clipped(out, kMaxTextBytes);
    return r;
}

int readFlag(sd_bus_message* m, bool& out) {
    int value = 0;
    int r = sd_bus_message_read(m, "b", &value);
    out = value != 0;
    return r;
}

struct RawImage {
    int32_t width = 0;
    int32_t height = 0;
    int32_t rowstride = 0;
    int hasAlpha = 0;
    int32_t bitsPerSample = 0;
    int32_t channels = 0;
    const uint8_t* data = nullptr;
    size_t size = 0;

    bool isValid() const {
        int32_t expected = hasAlpha ? 4 : 3;
        bool hasSize = width > 0 && height > 0 && width <= 4096 && height <= 4096;
        return hasSize && bitsPerSample == 8 && channels == expected && rowstride >= width * channels &&
               size >= size_t(rowstride) * size_t(height - 1) + size_t(width) * size_t(channels);
    }
};

// RGB(A) rows to ARGB32 in network byte order (as the tray's pixmaps), shrunk to kMaxImageSide by taking
// every n-th pixel: a notification shows it small.
Icon argbOf(const RawImage& raw) {
    Icon icon;
    if (!raw.isValid()) return icon;
    int32_t side = raw.width > raw.height ? raw.width : raw.height;
    int32_t step = (side + kMaxImageSide - 1) / kMaxImageSide;
    icon.format = pctray::kIconArgb32;
    icon.width = uint32_t(raw.width / step);
    icon.height = uint32_t(raw.height / step);
    icon.bytes.reserve(size_t(icon.width) * icon.height * 4);
    for (uint32_t y = 0; y < icon.height; y++)
        for (uint32_t x = 0; x < icon.width; x++) {
            const uint8_t* p = raw.data + size_t(y * step) * raw.rowstride + size_t(x * step) * raw.channels;
            icon.bytes += char(raw.hasAlpha ? p[3] : 0xff);
            icon.bytes.append(reinterpret_cast<const char*>(p), 3);
        }
    if (icon.width == 0 || icon.height == 0) return Icon{};
    return icon;
}

int readImageData(sd_bus_message* m, Icon& out) {
    RawImage raw;
    const void* data = nullptr;
    int r = sd_bus_message_read(m, "iiibii", &raw.width, &raw.height, &raw.rowstride, &raw.hasAlpha, &raw.bitsPerSample,
                                &raw.channels);
    if (r >= 0) r = sd_bus_message_read_array(m, 'y', &data, &raw.size);
    if (r < 0) return r;
    raw.data = static_cast<const uint8_t*>(data);
    out = argbOf(raw);
    return 0;
}

// readVariant enters the variant; the image is a struct inside it.
int readImageStruct(sd_bus_message* m, Icon& out) {
    int r = sd_bus_message_enter_container(m, 'r', "iiibiiay");
    if (r < 0) return r;
    r = readImageData(m, out);
    if (r < 0) return r;
    return sd_bus_message_exit_container(m);
}

std::string withoutDesktopSuffix(std::string id) {
    const std::string suffix = ".desktop";
    bool hasSuffix = id.size() > suffix.size() && id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0;
    if (hasSuffix) id.resize(id.size() - suffix.size());
    return id;
}

const std::map<std::string, std::pair<const char*, HintReader>>& hintReaders() {
    static const HintReader kImage = [](sd_bus_message* m, Notification& n) { return readImageStruct(m, n.image); };
    static const HintReader kImagePath = [](sd_bus_message* m, Notification& n) { return readText(m, n.imagePath); };
    static const std::map<std::string, std::pair<const char*, HintReader>> readers = {
        {"urgency", {"y", [](sd_bus_message* m, Notification& n) {
             uint8_t urgency = kUrgencyNormal;
             int r = sd_bus_message_read(m, "y", &urgency);
             n.urgency = urgency > kUrgencyCritical ? kUrgencyCritical : urgency;
             return r;
         }}},
        {"category", {"s", [](sd_bus_message* m, Notification& n) { return readText(m, n.category); }}},
        {"desktop-entry", {"s", [](sd_bus_message* m, Notification& n) {
             int r = readText(m, n.desktopEntry);
             n.desktopEntry = withoutDesktopSuffix(n.desktopEntry);
             return r;
         }}},
        {"transient", {"b", [](sd_bus_message* m, Notification& n) { return readFlag(m, n.isTransient); }}},
        {"resident", {"b", [](sd_bus_message* m, Notification& n) { return readFlag(m, n.isResident); }}},
        {"suppress-sound", {"b", [](sd_bus_message* m, Notification& n) { return readFlag(m, n.isSilent); }}},
        {"value", {"i", [](sd_bus_message* m, Notification& n) {
             int32_t value = -1;
             int r = sd_bus_message_read(m, "i", &value);
             n.progress = value < 0 ? -1 : value > 100 ? 100 : value;
             return r;
         }}},
        // The spec's names, and the older ones apps still send.
        {"image-data", {"(iiibiiay)", kImage}},
        {"image_data", {"(iiibiiay)", kImage}},
        {"icon_data", {"(iiibiiay)", kImage}},
        {"image-path", {"s", kImagePath}},
        {"image_path", {"s", kImagePath}},
    };
    return readers;
}

int readHint(sd_bus_message* m, Notification& n) {
    std::string key;
    int r = pctray::readString(m, key);
    if (r < 0) return r;
    auto reader = hintReaders().find(key);
    if (reader == hintReaders().end()) return sd_bus_message_skip(m, "v");
    const HintReader& read = reader->second.second;
    return pctray::readVariant(m, reader->second.first, [&](sd_bus_message* inner) { return read(inner, n); });
}

}  // namespace

std::string clipped(std::string text, size_t maxBytes) {
    if (text.size() <= maxBytes) return text;
    size_t end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) end--;
    text.resize(end);
    return text;
}

// Pairs of key and label; the label of "default" is not shown (the notification itself is the button).
int readActions(sd_bus_message* m, std::vector<Action>& out) {
    int r = sd_bus_message_enter_container(m, 'a', "s");
    if (r < 0) return r;
    std::vector<std::string> words;
    for (std::string word; (r = sd_bus_message_peek_type(m, nullptr, nullptr)) > 0;) {
        r = readText(m, word);
        if (r < 0) return r;
        words.push_back(word);
    }
    if (r < 0) return r;
    for (size_t i = 0; i + 1 < words.size() && out.size() < kMaxActions; i += 2) out.push_back({words[i], words[i + 1]});
    return sd_bus_message_exit_container(m);
}

int readHints(sd_bus_message* m, Notification& n) {
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        r = readHint(m, n);
        if (r < 0) return r;
        r = sd_bus_message_exit_container(m);
        if (r < 0) return r;
    }
    if (r < 0) return r;
    return sd_bus_message_exit_container(m);
}

bool Notification::hasAction(const std::string& key) const {
    for (const Action& action : actions)
        if (action.key == key) return true;
    return false;
}

}  // namespace pcnotify
