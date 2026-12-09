// Icon files of the container, for pc-tray and pc-notifications: a named icon from an app's own folder or
// the icon themes (Flatpak's exports and a Flatpak app's own home included), or an absolute path.
#pragma once

#include <cstddef>
#include <string>

#include "compositor.h"

namespace pctray {

// The compositor caps icon bytes at this; the bridge takes the same.
constexpr size_t kMaxIconBytes = 512 * 1024;

// The file of icon `name` (a theme name, or an absolute path), `themePath` searched first; "" when none.
std::string findIconFile(const std::string& name, const std::string& themePath);

// The file as an SVG icon (by its suffix) or a PNG one (any other picture the receiver decodes); no icon
// when it is empty or bigger than kMaxIconBytes.
Icon readIconFile(const std::string& path);

}  // namespace pctray
