#include "core/clipboard.h"

#include <algorithm>
#include <map>

namespace pcwl {
namespace {

constexpr size_t kMaxTextBytes = 256 * 1024;
constexpr size_t kMaxImageBytes = 16 * 1024 * 1024;

}  // namespace

const std::vector<ClipFormat>& readableFormats() {
    static const std::vector<ClipFormat> formats = {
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
    };
    return limits.at(kind);
}

}  // namespace pcwl
