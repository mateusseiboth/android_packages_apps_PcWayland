// What a screen reader (Orca, through org.freedesktop.a11y.KeyboardMonitor) asked to see before the focused
// Linux app does: every key, or its modifiers and its key combinations. Plain C++, one set per container.
#pragma once

#include <cstdint>
#include <set>
#include <utility>

namespace pcwl {

// X11's modifier bits as the monitor interface speaks them: Shift 1, Lock 2, Control 4, Mod1 (Alt) 8,
// Mod2 (Num Lock) 16, Mod4 (Super) 64. Lock and Num Lock never decide a match.
constexpr uint32_t kModifierMatchMask = ~uint32_t(2 | 16);

struct KeyGrabs {
    bool isAllKeys = false;                              // GrabKeyboard
    bool isWatching = false;                             // WatchKeyboard: every key is reported, none taken
    std::set<uint32_t> modifiers;                        // keysyms of the screen reader's own modifiers
    std::set<std::pair<uint32_t, uint32_t>> keystrokes;  // (keysym, modifiers)

    bool isEmpty() const { return !isAllKeys && !isWatching && modifiers.empty() && keystrokes.empty(); }
    bool isModifier(uint32_t keysym) const { return modifiers.count(keysym) != 0; }
    // A key press the screen reader takes: a grabbed key, a modifier of its own, a combination it listed,
    // or any key while one of its modifiers is held ([isModifierHeld]).
    bool takesPress(uint32_t keysym, uint32_t state, bool isModifierHeld) const;
};

}  // namespace pcwl
