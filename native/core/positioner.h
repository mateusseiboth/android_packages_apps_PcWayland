// xdg_positioner: where a popup goes relative to its parent, kept inside the window when the client
// allows it (flip, slide, resize). Coordinates are the parent's window geometry coordinates.
#pragma once

#include <cstdint>

#include "core/region.h"

namespace pcwl {

// Values shared by xdg_positioner.anchor and xdg_positioner.gravity.
enum class Edge : uint32_t {
    None = 0,
    Top = 1,
    Bottom = 2,
    Left = 3,
    Right = 4,
    TopLeft = 5,
    BottomLeft = 6,
    TopRight = 7,
    BottomRight = 8,
};

// xdg_positioner.constraint_adjustment bits.
constexpr uint32_t kSlideX = 1;
constexpr uint32_t kSlideY = 2;
constexpr uint32_t kFlipX = 4;
constexpr uint32_t kFlipY = 8;
constexpr uint32_t kResizeX = 16;
constexpr uint32_t kResizeY = 32;

struct Positioner {
    int32_t width = 0;
    int32_t height = 0;
    Rect anchorRect;
    Edge anchor = Edge::None;
    Edge gravity = Edge::None;
    uint32_t adjustment = 0;
    int32_t offsetX = 0;
    int32_t offsetY = 0;
    bool reactive = false;

    bool isComplete() const { return width > 0 && height > 0 && !anchorRect.isEmpty(); }
};

// The popup's rect in parent coordinates; `bounds` is the area it should stay in, in the same
// coordinates (the window's content area moved by the parent's position).
Rect placePopup(const Positioner& positioner, Rect bounds);

}  // namespace pcwl
