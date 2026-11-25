#include "core/cursor.h"

#include <functional>
#include <map>

#include "core/formats.h"

namespace pcwl {
namespace {

struct Rgba {
    uint32_t r, g, b, a;
};

using PixelReader = std::function<Rgba(const uint8_t*)>;

const std::map<uint32_t, PixelReader> kReaders = {
    {kDrmArgb8888, [](const uint8_t* p) { return Rgba{p[2], p[1], p[0], p[3]}; }},
    {kDrmXrgb8888, [](const uint8_t* p) { return Rgba{p[2], p[1], p[0], 255}; }},
    {kDrmAbgr8888, [](const uint8_t* p) { return Rgba{p[0], p[1], p[2], p[3]}; }},
    {kDrmXbgr8888, [](const uint8_t* p) { return Rgba{p[0], p[1], p[2], 255}; }},
};

uint32_t unpremultiply(uint32_t channel, uint32_t alpha) {
    if (alpha == 0) return 0;
    uint32_t value = (channel * 255 + alpha / 2) / alpha;
    return value > 255 ? 255 : value;
}

uint32_t colorOf(Rgba p) {
    return p.a << 24 | unpremultiply(p.r, p.a) << 16 | unpremultiply(p.g, p.a) << 8 |
           unpremultiply(p.b, p.a);
}

}  // namespace

std::vector<uint32_t> cursorPixelsOf(const uint8_t* data, int32_t stride, int32_t width,
                                     int32_t height, uint32_t drmFormat) {
    auto reader = kReaders.find(drmFormat);
    if (reader == kReaders.end() || width <= 0 || height <= 0) return {};
    std::vector<uint32_t> out;
    out.reserve(size_t(width) * height);
    for (int32_t y = 0; y < height; y++) {
        const uint8_t* row = data + size_t(y) * stride;
        for (int32_t x = 0; x < width; x++) out.push_back(colorOf(reader->second(row + x * 4)));
    }
    return out;
}

}  // namespace pcwl
