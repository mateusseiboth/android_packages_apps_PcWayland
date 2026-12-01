#include "pixels.h"

#include <algorithm>

namespace pctray {

Icon toIcon(const uint8_t* data, int width, int height, bool hasAlpha) {
    const int count = width * height;
    // An app that draws in a 32-bit window without knowing of alpha leaves it at 0 everywhere.
    bool isAlphaUsed = false;
    for (int i = 0; i < count && hasAlpha; i++) isAlphaUsed = isAlphaUsed || data[i * 4 + 3] != 0;

    Icon icon;
    bool isBlank = true;
    icon.bytes.resize(size_t(count) * 4);
    for (int i = 0; i < count; i++) {
        uint8_t b = data[i * 4], g = data[i * 4 + 1], r = data[i * 4 + 2];
        uint32_t rgb = uint32_t(r) << 16 | uint32_t(g) << 8 | b;
        uint32_t a = isAlphaUsed ? data[i * 4 + 3] : (rgb == (hasAlpha ? 0 : kBackgroundKey) ? 0 : 255);
        auto straighten = [a](uint8_t c) { return a ? char(std::min(255u, (c * 255u + a / 2) / a)) : char(0); };
        isBlank = isBlank && a == 0;
        icon.bytes[size_t(i) * 4] = char(a);
        icon.bytes[size_t(i) * 4 + 1] = straighten(r);
        icon.bytes[size_t(i) * 4 + 2] = straighten(g);
        icon.bytes[size_t(i) * 4 + 3] = straighten(b);
    }
    if (isBlank) return {};
    icon.format = kIconArgb32;
    icon.width = uint32_t(width);
    icon.height = uint32_t(height);
    return icon;
}

}  // namespace pctray
