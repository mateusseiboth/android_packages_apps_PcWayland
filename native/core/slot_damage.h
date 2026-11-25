// Damage for a ring of buffers: wl_shm content is copied into one of a few AHardwareBuffers
// (SurfaceFlinger may still read the others). A slot written frames ago needs every rect that changed
// since then, not just this frame's damage.
#pragma once

#include <cstddef>
#include <vector>

#include "core/region.h"

namespace pcwl {

class SlotDamage {
public:
    SlotDamage(size_t slots, Rect full);

    // A new buffer size: every slot must be copied whole.
    void reset(Rect full);
    // The slot to write next, in turn.
    size_t next();
    // Records this frame's damage and returns what `slot` must copy now.
    Region takeForWrite(size_t slot, const Region& damage);

private:
    Rect full_;
    std::vector<Region> missed_;
    size_t next_ = 0;
};

}  // namespace pcwl
