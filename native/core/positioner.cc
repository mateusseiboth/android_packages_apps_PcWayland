#include "core/positioner.h"

#include <algorithm>
#include <map>

namespace pcwl {
namespace {

// Where an edge value points on each axis: -1 the start, 0 the middle, 1 the end.
struct Sides {
    int x;
    int y;
};

const std::map<Edge, Sides> kSides = {
    {Edge::None, {0, 0}},        {Edge::Top, {0, -1}},       {Edge::Bottom, {0, 1}},
    {Edge::Left, {-1, 0}},       {Edge::Right, {1, 0}},      {Edge::TopLeft, {-1, -1}},
    {Edge::BottomLeft, {-1, 1}}, {Edge::TopRight, {1, -1}},  {Edge::BottomRight, {1, 1}},
};

Sides sidesOf(Edge edge) {
    auto found = kSides.find(edge);
    return found == kSides.end() ? Sides{0, 0} : found->second;
}

// One axis of the problem: the anchor rect's span, the popup's size and the allowed span.
struct Axis {
    int32_t anchorStart;
    int32_t anchorLength;
    int anchorSide;
    int gravitySide;
    int32_t size;
    int32_t offset;
    int32_t boundStart;
    int32_t boundEnd;
    bool canFlip;
    bool canSlide;
    bool canResize;
};

struct Span {
    int32_t start;
    int32_t size;
};

int32_t startFor(const Axis& a, int anchorSide, int gravitySide, int32_t offset) {
    int32_t point = a.anchorStart + (anchorSide + 1) * a.anchorLength / 2;
    int32_t shift = gravitySide > 0 ? 0 : gravitySide < 0 ? -a.size : -a.size / 2;
    return point + shift + offset;
}

bool fits(const Axis& a, int32_t start) {
    return start >= a.boundStart && start + a.size <= a.boundEnd;
}

Span slide(const Axis& a, int32_t start) {
    int32_t moved = std::min(start, a.boundEnd - a.size);
    return {std::max(moved, a.boundStart), a.size};
}

Span resize(const Axis& a, int32_t start) {
    int32_t first = std::max(start, a.boundStart);
    int32_t last = std::min(start + a.size, a.boundEnd);
    return last > first ? Span{first, last - first} : Span{start, a.size};
}

Span solve(const Axis& a) {
    int32_t start = startFor(a, a.anchorSide, a.gravitySide, a.offset);
    if (fits(a, start)) return {start, a.size};
    if (a.canFlip) {
        int32_t flipped = startFor(a, -a.anchorSide, -a.gravitySide, -a.offset);
        if (fits(a, flipped)) return {flipped, a.size};
    }
    if (a.canSlide) return slide(a, start);
    if (a.canResize) return resize(a, start);
    return {start, a.size};
}

}  // namespace

Rect placePopup(const Positioner& p, Rect bounds) {
    Sides anchor = sidesOf(p.anchor);
    Sides gravity = sidesOf(p.gravity);
    Axis x{p.anchorRect.x, p.anchorRect.w, anchor.x, gravity.x, p.width, p.offsetX,
           bounds.x, bounds.x + bounds.w, (p.adjustment & kFlipX) != 0,
           (p.adjustment & kSlideX) != 0, (p.adjustment & kResizeX) != 0};
    Axis y{p.anchorRect.y, p.anchorRect.h, anchor.y, gravity.y, p.height, p.offsetY,
           bounds.y, bounds.y + bounds.h, (p.adjustment & kFlipY) != 0,
           (p.adjustment & kSlideY) != 0, (p.adjustment & kResizeY) != 0};
    Span sx = solve(x);
    Span sy = solve(y);
    return {sx.start, sy.start, sx.size, sy.size};
}

}  // namespace pcwl
