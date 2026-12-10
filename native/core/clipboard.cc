#include "core/clipboard.h"

#include <algorithm>
#include <map>

namespace pcwl {
namespace {

constexpr size_t kMaxTextBytes = 256 * 1024;
constexpr size_t kMaxImageBytes = 16 * 1024 * 1024;
constexpr size_t kMaxFilesBytes = 256 * 1024;
constexpr const char* kGnomeCopiedFiles = "x-special/gnome-copied-files";

}  // namespace

const std::vector<ClipFormat>& readableFormats() {
    static const std::vector<ClipFormat> formats = {
        {"text/uri-list", ClipKind::Files},
        {"text/plain;charset=utf-8", ClipKind::Text},
        {"UTF8_STRING", ClipKind::Text},
        {"text/plain", ClipKind::Text},
        {"TEXT", ClipKind::Text},
        {"STRING", ClipKind::Text},
        {"image/png", ClipKind::Image},
    };
    return formats;
}

const std::vector<const char*>& offeredMimes(ClipKind kind) {
    static const std::map<ClipKind, std::vector<const char*>> table = {
        {ClipKind::Text, {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "TEXT", "STRING"}},
        {ClipKind::Image, {"image/png"}},
        {ClipKind::Files, {"text/uri-list", "x-special/gnome-copied-files"}},
    };
    return table.at(kind);
}

std::optional<ClipFormat> pickReadableFormat(const std::vector<std::string>& offered) {
    for (const ClipFormat& format : readableFormats()) {
        if (std::find(offered.begin(), offered.end(), format.mime) != offered.end()) return format;
    }
    return std::nullopt;
}

size_t maxClipBytes(ClipKind kind) {
    static const std::map<ClipKind, size_t> limits = {
        {ClipKind::Text, kMaxTextBytes},
        {ClipKind::Image, kMaxImageBytes},
        {ClipKind::Files, kMaxFilesBytes},
    };
    return limits.at(kind);
}

std::vector<uint8_t> encodeClip(ClipKind kind, const std::vector<uint8_t>& bytes, const std::string& mime) {
    if (kind != ClipKind::Files || mime != kGnomeCopiedFiles) return bytes;
    // "copy", then the URIs one per line, no CR and no final newline.
    std::string out = "copy";
    std::string line;
    for (uint8_t c : bytes) {
        if (c == '\r') continue;
        if (c != '\n') {
            line.push_back(char(c));
            continue;
        }
        if (!line.empty()) out += "\n" + line;
        line.clear();
    }
    if (!line.empty()) out += "\n" + line;
    return std::vector<uint8_t>(out.begin(), out.end());
}

}  // namespace pcwl
