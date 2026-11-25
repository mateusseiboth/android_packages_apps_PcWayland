// Rectangles and regions in integer coordinates: surface damage, opaque and input regions.
#pragma once

#include <cstdint>
#include <vector>

namespace pcwl {

struct Rect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;

    bool isEmpty() const { return w <= 0 || h <= 0; }
    bool operator==(const Rect&) const = default;
};

class Region {
public:
    static Region infinite();

    void add(Rect rect);
    void subtract(Rect rect);
    void clear();

    bool isEmpty() const;
    bool contains(double x, double y) const;
    Rect bounds() const;
    Region clipped(Rect clip) const;
    Region scaled(int32_t factor) const;
    const std::vector<Rect>& rects() const;

private:
    std::vector<Rect> rects_;
};

}  // namespace pcwl
