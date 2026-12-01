// From an X server's picture of an icon window to the pixels of a tray icon.
#pragma once

#include <cstdint>

#include "compositor.h"

namespace pctray {

// What lies under an icon without alpha: these pixels become transparent.
constexpr uint32_t kBackgroundKey = 0x7f7e81;

// 32-bit ZPixmap rows, least significant byte first: premultiplied ARGB, or RGB over kBackgroundKey.
// An empty icon when nothing can be seen in it.
Icon toIcon(const uint8_t* data, int width, int height, bool hasAlpha);

}  // namespace pctray
