#include "core/key_grabs.h"

namespace pcwl {

bool KeyGrabs::takesPress(uint32_t keysym, uint32_t state, bool isModifierHeld) const {
    if (isAllKeys || isModifierHeld || isModifier(keysym)) return true;
    return keystrokes.count({keysym, state & kModifierMatchMask}) != 0;
}

}  // namespace pcwl
