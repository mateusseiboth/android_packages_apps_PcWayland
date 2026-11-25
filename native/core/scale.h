// Sizes between the three coordinate spaces: Android pixels (the window), logical surface
// coordinates (what Wayland clients see) and buffer pixels. Android's density is the scale between
// logical coordinates and pixels.
#pragma once

#include <cstdint>
#include <optional>

#include "core/region.h"

namespace pcwl {

struct Size {
    int32_t width = 0;
    int32_t height = 0;
    bool operator==(const Size&) const = default;
};

// wp_viewport.set_source, in surface-scaled buffer coordinates.
struct SourceRect {
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};

struct SurfaceContent {
    int32_t bufferWidth = 0;
    int32_t bufferHeight = 0;
    int32_t bufferScale = 1;
    std::optional<SourceRect> source;
    std::optional<Size> destination;
};

enum class SizeError { None, NotDivisible, BadSource, SourceOutside };

struct SizeResult {
    SizeError error = SizeError::None;
    int32_t width = 0;
    int32_t height = 0;
};

// What SurfaceFlinger needs: the buffer crop and the scale from crop to window pixels.
struct Placement {
    Rect crop;
    double scaleX = 1;
    double scaleY = 1;
};

int32_t outputScaleFor(double density);
uint32_t fractionalScaleFor(double density);
Size logicalSizeOf(int32_t widthPx, int32_t heightPx, double density);
int32_t pixelsOf(int32_t logical, double density);
SizeResult surfaceSizeOf(const SurfaceContent& content);
Placement placementOf(const SurfaceContent& content, double density);

}  // namespace pcwl
