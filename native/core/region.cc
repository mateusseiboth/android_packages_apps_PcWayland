#include "core/region.h"

#include <algorithm>

namespace pcwl {
namespace {

constexpr int32_t kFar = 1 << 29;

int64_t rightOf(const Rect& r) { return int64_t(r.x) + r.w; }
int64_t bottomOf(const Rect& r) { return int64_t(r.y) + r.h; }

Rect intersectionOf(const Rect& a, const Rect& b) {
    int64_t left = std::max(a.x, b.x);
    int64_t top = std::max(a.y, b.y);
    int64_t right = std::min(rightOf(a), rightOf(b));
    int64_t bottom = std::min(bottomOf(a), bottomOf(b));
    if (right <= left || bottom <= top) return {};
    return {int32_t(left), int32_t(top), int32_t(right - left), int32_t(bottom - top)};
}

// The parts of `r` outside `cut`: up to four rects (a band above, below, left and right).
void appendOutside(const Rect& r, const Rect& cut, std::vector<Rect>& out) {
    Rect inside = intersectionOf(r, cut);
    if (inside.isEmpty()) {
        out.push_back(r);
        return;
    }
    auto push = [&out](int64_t x, int64_t y, int64_t w, int64_t h) {
        if (w > 0 && h > 0) out.push_back({int32_t(x), int32_t(y), int32_t(w), int32_t(h)});
    };
    push(r.x, r.y, r.w, int64_t(inside.y) - r.y);
    push(r.x, bottomOf(inside), r.w, bottomOf(r) - bottomOf(inside));
    push(r.x, inside.y, int64_t(inside.x) - r.x, inside.h);
    push(rightOf(inside), inside.y, rightOf(r) - rightOf(inside), inside.h);
}

}  // namespace

Region Region::infinite() {
    Region region;
    region.add({-kFar, -kFar, 2 * kFar - 1, 2 * kFar - 1});
    return region;
}

void Region::add(Rect rect) {
    if (rect.isEmpty()) return;
    std::vector<Rect> pieces{rect};
    for (const Rect& existing : rects_) {
        std::vector<Rect> next;
        for (const Rect& piece : pieces) appendOutside(piece, existing, next);
        pieces.swap(next);
    }
    rects_.insert(rects_.end(), pieces.begin(), pieces.end());
}

void Region::subtract(Rect rect) {
    if (rect.isEmpty()) return;
    std::vector<Rect> next;
    for (const Rect& existing : rects_) appendOutside(existing, rect, next);
    rects_.swap(next);
}

void Region::clear() { rects_.clear(); }

bool Region::isEmpty() const { return rects_.empty(); }

bool Region::contains(double x, double y) const {
    return std::any_of(rects_.begin(), rects_.end(), [x, y](const Rect& r) {
        return x >= r.x && y >= r.y && x < double(rightOf(r)) && y < double(bottomOf(r));
    });
}

Rect Region::bounds() const {
    if (rects_.empty()) return {};
    int64_t left = rects_[0].x, top = rects_[0].y;
    int64_t right = rightOf(rects_[0]), bottom = bottomOf(rects_[0]);
    for (const Rect& r : rects_) {
        left = std::min<int64_t>(left, r.x);
        top = std::min<int64_t>(top, r.y);
        right = std::max(right, rightOf(r));
        bottom = std::max(bottom, bottomOf(r));
    }
    return {int32_t(left), int32_t(top), int32_t(right - left), int32_t(bottom - top)};
}

Region Region::clipped(Rect clip) const {
    Region out;
    for (const Rect& r : rects_) {
        Rect inside = intersectionOf(r, clip);
        if (!inside.isEmpty()) out.rects_.push_back(inside);
    }
    return out;
}

Region Region::scaled(int32_t factor) const {
    Region out;
    for (const Rect& r : rects_) {
        out.rects_.push_back({r.x * factor, r.y * factor, r.w * factor, r.h * factor});
    }
    return out;
}

const std::vector<Rect>& Region::rects() const { return rects_; }

}  // namespace pcwl
