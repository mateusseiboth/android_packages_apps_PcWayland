// The xkb keymap clients receive, built from the Android keyboard layout: the app reads what each
// key types at the four levels (plain, Shift, AltGr, Shift+AltGr) from KeyCharacterMap, and keys that
// type nothing (Escape, arrows, F keys, modifiers, keypad) come from a fixed table of evdev codes.
// The text is complete (no includes), so it compiles without xkeyboard-config on the device. A layout with
// letters but no Latin ones (Russian) gets the US layout as Group2, where clients find Ctrl+N and Ctrl+Q.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pcwl {

struct KeySymbol {
    uint32_t codepoint = 0;  // 0: nothing at this level
    bool isDead = false;     // codepoint is a combining accent (U+0300..U+036F)
};

struct KeyLevels {
    uint32_t evdevCode;
    KeySymbol levels[4];
};

std::string buildKeymapText(const std::vector<KeyLevels>& keys);

}  // namespace pcwl
