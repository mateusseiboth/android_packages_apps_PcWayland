#include "core/region.h"
#include "tests/check.hh"

using pcwl::Rect;
using pcwl::Region;

static int64_t areaOf(const Region& region) {
    int64_t area = 0;
    for (const Rect& r : region.rects()) area += int64_t(r.w) * r.h;
    return area;
}

static void anEmptyRegionContainsNothing() {
    Region region;
    CHECK(region.isEmpty());
    CHECK(!region.contains(0, 0));
}

static void addingOverlappingRectsCountsTheOverlapOnce() {
    Region region;
    region.add({0, 0, 10, 10});
    region.add({5, 5, 10, 10});
    CHECK_EQ(areaOf(region), int64_t(175));
    CHECK(region.contains(12, 12));
    CHECK(!region.contains(12, 2));
    CHECK(region.bounds() == (Rect{0, 0, 15, 15}));
}

static void subtractingMakesAHole() {
    Region region;
    region.add({0, 0, 10, 10});
    region.subtract({2, 2, 4, 4});
    CHECK_EQ(areaOf(region), int64_t(84));
    CHECK(!region.contains(3, 3));
    CHECK(region.contains(1, 1));
    CHECK(region.contains(7.5, 7.5));
}

static void edgesAreHalfOpen() {
    Region region;
    region.add({0, 0, 10, 10});
    CHECK(region.contains(0, 0));
    CHECK(region.contains(9.99, 9.99));
    CHECK(!region.contains(10, 5));
}

static void anInfiniteRegionContainsEverything() {
    Region region = Region::infinite();
    CHECK(region.contains(-100000, 100000));
    region.subtract({0, 0, 10, 10});
    CHECK(!region.contains(5, 5));
    CHECK(region.contains(50, 5));
}

static void clippingKeepsTheIntersection() {
    Region region;
    region.add({0, 0, 10, 10});
    region.add({20, 0, 10, 10});
    Region clipped = region.clipped({5, 0, 20, 5});
    CHECK_EQ(areaOf(clipped), int64_t(50));
    CHECK(clipped.bounds() == (Rect{5, 0, 20, 5}));
}

static void scalingMultipliesEveryRect() {
    Region region;
    region.add({1, 2, 3, 4});
    Region scaled = region.scaled(2);
    CHECK(scaled.bounds() == (Rect{2, 4, 6, 8}));
}

static void emptyRectsAreIgnored() {
    Region region;
    region.add({0, 0, 0, 10});
    region.add({0, 0, 10, -1});
    CHECK(region.isEmpty());
}

int main() {
    RUN(anEmptyRegionContainsNothing);
    RUN(addingOverlappingRectsCountsTheOverlapOnce);
    RUN(subtractingMakesAHole);
    RUN(edgesAreHalfOpen);
    RUN(anInfiniteRegionContainsEverything);
    RUN(clippingKeepsTheIntersection);
    RUN(scalingMultipliesEveryRect);
    RUN(emptyRectsAreIgnored);
    return CHECK_DONE();
}
