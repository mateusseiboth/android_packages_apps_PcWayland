#include "core/slot_damage.h"

namespace pcwl {

SlotDamage::SlotDamage(size_t slots, Rect full) : full_(full), missed_(slots) { reset(full); }

void SlotDamage::reset(Rect full) {
    full_ = full;
    for (Region& region : missed_) {
        region.clear();
        region.add(full_);
    }
}

size_t SlotDamage::next() {
    size_t slot = next_;
    next_ = (next_ + 1) % missed_.size();
    return slot;
}

Region SlotDamage::takeForWrite(size_t slot, const Region& damage) {
    for (Region& region : missed_) {
        for (const Rect& r : damage.rects()) region.add(r);
    }
    Region out = missed_[slot].clipped(full_);
    missed_[slot].clear();
    return out;
}

}  // namespace pcwl
