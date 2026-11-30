#include "core/tray_state.h"

namespace pcwl {

namespace {

bool isContinuationByte(char c) { return (static_cast<unsigned char>(c) & 0xc0) == 0x80; }

}  // namespace

std::string clampTrayText(std::string_view text, size_t maxBytes) {
    size_t end = text.size() <= maxBytes ? text.size() : maxBytes;
    // Do not keep the start of a character whose last bytes were cut off.
    if (end < text.size())
        while (end > 0 && isContinuationByte(text[end])) end--;
    std::string out(text.substr(0, end));
    for (char& c : out)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    return out;
}

TrayStatus toTrayStatus(uint32_t value) {
    if (value == static_cast<uint32_t>(TrayStatus::Passive)) return TrayStatus::Passive;
    if (value == static_cast<uint32_t>(TrayStatus::NeedsAttention)) return TrayStatus::NeedsAttention;
    return TrayStatus::Active;
}

bool isTrayIconAcceptable(TrayIconFormat format, uint32_t size, uint32_t width, uint32_t height) {
    if (size == 0 || size > tray_limits::kIconBytes) return false;
    if (format == TrayIconFormat::Png || format == TrayIconFormat::Svg) return true;
    if (format != TrayIconFormat::Argb32) return false;
    if (width == 0 || height == 0 || width > tray_limits::kIconPixels || height > tray_limits::kIconPixels)
        return false;
    return uint64_t(width) * height * 4 == size;
}

int TrayMenuBuilder::depthOf(int32_t id) const {
    int depth = 0;
    for (int32_t at = id; at != 0 && depth <= tray_limits::kMenuDepth; depth++) {
        int32_t parent = 0;
        for (const TrayMenuEntry& e : entries_)
            if (e.id == at) parent = e.parent;
        at = parent;
    }
    return depth;
}

bool TrayMenuBuilder::add(TrayMenuEntry entry) {
    if (entries_.size() >= size_t(tray_limits::kMenuEntries)) return false;
    if (entry.id == 0 || ids_.count(entry.id)) return false;
    if (entry.parent != 0 && !ids_.count(entry.parent)) return false;
    if (depthOf(entry.parent) + 1 > tray_limits::kMenuDepth) return false;
    entry.flags &= kTrayMenuKnownFlags;
    entry.label = clampTrayText(entry.label, tray_limits::kLabelBytes);
    ids_.insert(entry.id);
    entries_.push_back(std::move(entry));
    return true;
}

void TrayMenuBuilder::clear() {
    entries_.clear();
    ids_.clear();
}

}  // namespace pcwl
