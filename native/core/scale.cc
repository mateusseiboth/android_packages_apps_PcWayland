#include "core/scale.h"

#include <cmath>

namespace pcwl {
namespace {

bool isIntegral(double v) { return std::floor(v) == v; }

bool isInside(const SourceRect& s, int32_t width, int32_t height) {
    return s.x >= 0 && s.y >= 0 && s.x + s.width <= width && s.y + s.height <= height;
}

// The source rect in surface-scaled buffer coordinates; the whole buffer without a viewport source.
SourceRect sourceOf(const SurfaceContent& c) {
    if (c.source) return *c.source;
    return {0, 0, double(c.bufferWidth) / c.bufferScale, double(c.bufferHeight) / c.bufferScale};
}

}  // namespace

int32_t outputScaleFor(double density) { return std::max(1, int32_t(std::ceil(density - 1e-3))); }

// Never below 1: Chromium (and so every Electron app) clamps its Wayland scale to 1 (wl::ClampScale) but still
// draws at the announced 0.9, so it never sends the wp_viewport destination and its window came out scaled twice,
// smaller than the Android window and with the pointer off. At 1 clients draw in logical pixels and the surface is
// scaled down like an integer buffer_scale one.
uint32_t fractionalScaleFor(double density) { return uint32_t(std::lround(std::max(density, 1.0) * 120)); }

Size logicalSizeOf(int32_t widthPx, int32_t heightPx, double density) {
    return {int32_t(std::lround(widthPx / density)), int32_t(std::lround(heightPx / density))};
}

int32_t pixelsOf(int32_t logical, double density) { return int32_t(std::lround(logical * density)); }

SizeResult surfaceSizeOf(const SurfaceContent& c) {
    if (c.bufferWidth % c.bufferScale || c.bufferHeight % c.bufferScale) {
        return {SizeError::NotDivisible};
    }
    int32_t scaledWidth = c.bufferWidth / c.bufferScale;
    int32_t scaledHeight = c.bufferHeight / c.bufferScale;
    if (c.source && !isInside(*c.source, scaledWidth, scaledHeight)) {
        return {SizeError::SourceOutside};
    }
    if (c.destination) return {SizeError::None, c.destination->width, c.destination->height};
    if (!c.source) return {SizeError::None, scaledWidth, scaledHeight};
    if (!isIntegral(c.source->width) || !isIntegral(c.source->height)) {
        return {SizeError::BadSource};
    }
    return {SizeError::None, int32_t(c.source->width), int32_t(c.source->height)};
}

Placement placementOf(const SurfaceContent& c, double density) {
    SourceRect s = sourceOf(c);
    Rect crop{int32_t(std::lround(s.x * c.bufferScale)), int32_t(std::lround(s.y * c.bufferScale)),
              int32_t(std::lround(s.width * c.bufferScale)),
              int32_t(std::lround(s.height * c.bufferScale))};
    SizeResult size = surfaceSizeOf(c);
    double shownWidth = size.width * density;
    double shownHeight = size.height * density;
    double scaleX = crop.w > 0 ? shownWidth / crop.w : 1;
    double scaleY = crop.h > 0 ? shownHeight / crop.h : 1;
    return {crop, scaleX, scaleY};
}

}  // namespace pcwl
