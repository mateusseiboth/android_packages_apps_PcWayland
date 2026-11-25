#include "core/slot_damage.h"
#include "tests/check.hh"

using namespace pcwl;

static int64_t areaOf(const Region& r) {
    int64_t a = 0;
    for (const Rect& x : r.rects()) a += int64_t(x.w) * x.h;
    return a;
}

static void aFreshSlotIsCopiedWhole() {
    SlotDamage slots(3, {0, 0, 100, 50});
    Region small;
    small.add({0, 0, 10, 10});
    CHECK_EQ(areaOf(slots.takeForWrite(0, small)), int64_t(5000));
}

static void aSlotGetsWhatChangedSinceItWasWritten() {
    SlotDamage slots(2, {0, 0, 100, 100});
    Region a, b, c;
    a.add({0, 0, 10, 10});
    b.add({50, 50, 10, 10});
    c.add({90, 90, 10, 10});
    slots.takeForWrite(0, a);  // whole (fresh)
    slots.takeForWrite(1, b);  // whole (fresh)
    Region forZero = slots.takeForWrite(0, c);  // missed b and c
    CHECK_EQ(areaOf(forZero), int64_t(200));
    CHECK(forZero.contains(55, 55));
    CHECK(forZero.contains(95, 95));
    CHECK(!forZero.contains(5, 5));
}

static void aNewSizeMakesEverySlotWhole() {
    SlotDamage slots(2, {0, 0, 10, 10});
    slots.takeForWrite(0, {});
    slots.takeForWrite(1, {});
    slots.reset({0, 0, 20, 20});
    CHECK_EQ(areaOf(slots.takeForWrite(1, {})), int64_t(400));
}

static void theNextSlotRotates() {
    SlotDamage slots(3, {0, 0, 1, 1});
    CHECK_EQ(slots.next(), size_t(0));
    CHECK_EQ(slots.next(), size_t(1));
    CHECK_EQ(slots.next(), size_t(2));
    CHECK_EQ(slots.next(), size_t(0));
}

int main() {
    RUN(aFreshSlotIsCopiedWhole);
    RUN(aSlotGetsWhatChangedSinceItWasWritten);
    RUN(aNewSizeMakesEverySlotWhole);
    RUN(theNextSlotRotates);
    return CHECK_DONE();
}
