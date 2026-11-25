// Cursor images: a client's cursor buffer (premultiplied, little-endian DRM layout) to Android color
// ints (0xAARRGGBB, not premultiplied) for Bitmap.createBitmap and PointerIcon.
#pragma once

#include <cstdint>
#include <vector>

namespace pcwl {

std::vector<uint32_t> cursorPixelsOf(const uint8_t* data, int32_t stride, int32_t width,
                                     int32_t height, uint32_t drmFormat);

}  // namespace pcwl
