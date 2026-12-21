#include "core/keymap.h"

#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace pcwl {
namespace {

constexpr uint32_t kRightAlt = 100;

// Keys that type no character: evdev code to keysyms per level (keypad: without and with NumLock).
const std::map<uint32_t, std::vector<std::string>> kFixedKeys = {
    {1, {"Escape"}}, {14, {"BackSpace"}}, {15, {"Tab", "ISO_Left_Tab"}}, {28, {"Return"}},
    {29, {"Control_L"}}, {42, {"Shift_L"}}, {54, {"Shift_R"}}, {56, {"Alt_L"}}, {57, {"space"}},
    {58, {"Caps_Lock"}}, {59, {"F1"}}, {60, {"F2"}}, {61, {"F3"}}, {62, {"F4"}}, {63, {"F5"}},
    {64, {"F6"}}, {65, {"F7"}}, {66, {"F8"}}, {67, {"F9"}}, {68, {"F10"}}, {69, {"Num_Lock"}},
    {70, {"Scroll_Lock"}}, {55, {"KP_Multiply"}}, {71, {"KP_Home", "KP_7"}},
    {72, {"KP_Up", "KP_8"}}, {73, {"KP_Prior", "KP_9"}}, {74, {"KP_Subtract"}},
    {75, {"KP_Left", "KP_4"}}, {76, {"KP_Begin", "KP_5"}}, {77, {"KP_Right", "KP_6"}},
    {78, {"KP_Add"}}, {79, {"KP_End", "KP_1"}}, {80, {"KP_Down", "KP_2"}},
    {81, {"KP_Next", "KP_3"}}, {82, {"KP_Insert", "KP_0"}}, {83, {"KP_Delete", "KP_Decimal"}},
    {87, {"F11"}}, {88, {"F12"}}, {96, {"KP_Enter"}}, {97, {"Control_R"}}, {98, {"KP_Divide"}},
    {99, {"Print"}}, {102, {"Home"}}, {103, {"Up"}}, {104, {"Prior"}}, {105, {"Left"}},
    {106, {"Right"}}, {107, {"End"}}, {108, {"Down"}}, {109, {"Next"}}, {110, {"Insert"}},
    {111, {"Delete"}}, {113, {"XF86AudioMute"}}, {114, {"XF86AudioLowerVolume"}},
    {115, {"XF86AudioRaiseVolume"}}, {116, {"XF86PowerOff"}}, {117, {"KP_Equal"}},
    {119, {"Pause"}}, {121, {"KP_Separator"}}, {125, {"Super_L"}}, {126, {"Super_R"}},
    {127, {"Menu"}}, {163, {"XF86AudioNext"}}, {164, {"XF86AudioPlay"}},
    {165, {"XF86AudioPrev"}}, {166, {"XF86AudioStop"}}, {183, {"F13"}}, {184, {"F14"}},
    {185, {"F15"}}, {186, {"F16"}}, {187, {"F17"}}, {188, {"F18"}}, {189, {"F19"}},
    {190, {"F20"}}, {191, {"F21"}}, {192, {"F22"}}, {193, {"F23"}}, {194, {"F24"}},
    {224, {"XF86MonBrightnessDown"}}, {225, {"XF86MonBrightnessUp"}},
};

// Keypad keys keep the fixed KEYPAD type even when the layout types digits on them.
const std::set<uint32_t> kKeypadKeys = {55, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81, 82, 83,
                                        96, 98, 117, 121};

// Combining accents (what Android's KeyCharacterMap reports for dead keys) to dead keysyms.
const std::map<uint32_t, std::string> kDeadKeys = {
    {0x0300, "dead_grave"},   {0x0301, "dead_acute"},     {0x0302, "dead_circumflex"},
    {0x0303, "dead_tilde"},   {0x0304, "dead_macron"},    {0x0306, "dead_breve"},
    {0x0307, "dead_abovedot"}, {0x0308, "dead_diaeresis"}, {0x030a, "dead_abovering"},
    {0x030b, "dead_doubleacute"}, {0x030c, "dead_caron"}, {0x0327, "dead_cedilla"},
    {0x0328, "dead_ogonek"},
};

// The US layout's typing keys, the Latin group added after a layout with no Latin letters (Russian, Greek,
// Arabic): clients look up Ctrl+N and Ctrl+Q in it when the active group types Cyrillic (#468), as on GNOME and
// KDE with "us,ru". Evdev code to the plain and Shift keysyms.
const std::map<uint32_t, std::vector<std::string>> kLatinKeys = {
    {2, {"1", "exclam"}}, {3, {"2", "at"}}, {4, {"3", "numbersign"}}, {5, {"4", "dollar"}},
    {6, {"5", "percent"}}, {7, {"6", "asciicircum"}}, {8, {"7", "ampersand"}}, {9, {"8", "asterisk"}},
    {10, {"9", "parenleft"}}, {11, {"0", "parenright"}}, {12, {"minus", "underscore"}},
    {13, {"equal", "plus"}}, {16, {"q", "Q"}}, {17, {"w", "W"}}, {18, {"e", "E"}}, {19, {"r", "R"}},
    {20, {"t", "T"}}, {21, {"y", "Y"}}, {22, {"u", "U"}}, {23, {"i", "I"}}, {24, {"o", "O"}},
    {25, {"p", "P"}}, {26, {"bracketleft", "braceleft"}}, {27, {"bracketright", "braceright"}},
    {30, {"a", "A"}}, {31, {"s", "S"}}, {32, {"d", "D"}}, {33, {"f", "F"}}, {34, {"g", "G"}},
    {35, {"h", "H"}}, {36, {"j", "J"}}, {37, {"k", "K"}}, {38, {"l", "L"}},
    {39, {"semicolon", "colon"}}, {40, {"apostrophe", "quotedbl"}}, {41, {"grave", "asciitilde"}},
    {43, {"backslash", "bar"}}, {44, {"z", "Z"}}, {45, {"x", "X"}}, {46, {"c", "C"}}, {47, {"v", "V"}},
    {48, {"b", "B"}}, {49, {"n", "N"}}, {50, {"m", "M"}}, {51, {"comma", "less"}},
    {52, {"period", "greater"}}, {53, {"slash", "question"}},
};

const char kTypes[] = R"(xkb_types "pc-wayland" {
    virtual_modifiers NumLock,Alt,LevelThree,Super;
    type "ONE_LEVEL" { modifiers= none; level_name[Level1]= "Any"; };
    type "TWO_LEVEL" { modifiers= Shift; map[Shift]= Level2;
        level_name[Level1]= "Base"; level_name[Level2]= "Shift"; };
    type "ALPHABETIC" { modifiers= Shift+Lock; map[Shift]= Level2; map[Lock]= Level2;
        level_name[Level1]= "Base"; level_name[Level2]= "Caps"; };
    type "KEYPAD" { modifiers= Shift+NumLock; map[None]= Level1; map[Shift]= Level2;
        map[NumLock]= Level2; map[Shift+NumLock]= Level1;
        level_name[Level1]= "Base"; level_name[Level2]= "Number"; };
    type "FOUR_LEVEL" { modifiers= Shift+LevelThree; map[None]= Level1; map[Shift]= Level2;
        map[LevelThree]= Level3; map[Shift+LevelThree]= Level4;
        level_name[Level1]= "Base"; level_name[Level2]= "Shift";
        level_name[Level3]= "Alt Base"; level_name[Level4]= "Shift Alt"; };
    type "FOUR_LEVEL_ALPHABETIC" { modifiers= Shift+Lock+LevelThree; map[None]= Level1;
        map[Shift]= Level2; map[Lock]= Level2; map[LevelThree]= Level3;
        map[Shift+LevelThree]= Level4; map[Lock+LevelThree]= Level4;
        map[Lock+Shift+LevelThree]= Level3;
        level_name[Level1]= "Base"; level_name[Level2]= "Shift";
        level_name[Level3]= "Alt Base"; level_name[Level4]= "Shift Alt"; };
};
)";

const char kCompat[] = R"(xkb_compatibility "pc-wayland" {
    virtual_modifiers NumLock,Alt,LevelThree,Super;
    interpret.useModMapMods= AnyLevel;
    interpret.repeat= False;
    interpret Shift_L+AnyOfOrNone(all) { action= SetMods(modifiers=Shift,clearLocks); };
    interpret Shift_R+AnyOfOrNone(all) { action= SetMods(modifiers=Shift,clearLocks); };
    interpret Control_L+AnyOfOrNone(all) { action= SetMods(modifiers=Control,clearLocks); };
    interpret Control_R+AnyOfOrNone(all) { action= SetMods(modifiers=Control,clearLocks); };
    interpret Caps_Lock+AnyOfOrNone(all) { action= LockMods(modifiers=Lock); };
    interpret Alt_L+AnyOfOrNone(all) { virtualModifier= Alt;
        action= SetMods(modifiers=modMapMods,clearLocks); };
    interpret Alt_R+AnyOfOrNone(all) { virtualModifier= Alt;
        action= SetMods(modifiers=modMapMods,clearLocks); };
    interpret Super_L+AnyOfOrNone(all) { virtualModifier= Super;
        action= SetMods(modifiers=modMapMods,clearLocks); };
    interpret Super_R+AnyOfOrNone(all) { virtualModifier= Super;
        action= SetMods(modifiers=modMapMods,clearLocks); };
    interpret ISO_Level3_Shift+AnyOfOrNone(all) { virtualModifier= LevelThree; useModMapMods= level1;
        action= SetMods(modifiers=LevelThree,clearLocks); };
    interpret Num_Lock+AnyOfOrNone(all) { virtualModifier= NumLock;
        action= LockMods(modifiers=NumLock); };
    indicator "Caps Lock" { whichModState= locked; modifiers= Lock; };
    indicator "Num Lock" { whichModState= locked; modifiers= NumLock; };
};
)";

struct KeyEntry {
    std::string type;
    std::vector<std::string> symbols;
    std::vector<std::string> latinSymbols;  // Group2, only when the keymap has the Latin group
};

std::string nameOf(const KeySymbol& s) {
    if (s.codepoint == 0) return "NoSymbol";
    if (s.isDead) {
        auto dead = kDeadKeys.find(s.codepoint);
        if (dead != kDeadKeys.end()) return dead->second;
    }
    char buffer[64];
    xkb_keysym_get_name(xkb_utf32_to_keysym(s.codepoint), buffer, sizeof buffer);
    return buffer;
}

bool isLetter(const KeyLevels& key) {
    xkb_keysym_t lower = xkb_utf32_to_keysym(key.levels[0].codepoint);
    xkb_keysym_t upper = xkb_utf32_to_keysym(key.levels[1].codepoint);
    return !key.levels[0].isDead && lower != upper && xkb_keysym_to_lower(upper) == lower;
}

size_t levelCountOf(const KeyLevels& key) {
    size_t count = 0;
    for (size_t i = 0; i < 4; i++) {
        if (key.levels[i].codepoint) count = i + 1;
    }
    return count;
}

std::string typeOf(const KeyLevels& key) {
    size_t levels = levelCountOf(key);
    bool letter = levels >= 2 && isLetter(key);
    if (levels <= 1) return "ONE_LEVEL";
    if (levels == 2) return letter ? "ALPHABETIC" : "TWO_LEVEL";
    return letter ? "FOUR_LEVEL_ALPHABETIC" : "FOUR_LEVEL";
}

KeyEntry entryOf(const KeyLevels& key) {
    size_t levels = levelCountOf(key);
    size_t shown = levels <= 2 ? std::max<size_t>(levels, 1) : 4;
    KeyEntry entry{typeOf(key), {}, {}};
    for (size_t i = 0; i < shown; i++) entry.symbols.push_back(nameOf(key.levels[i]));
    return entry;
}

KeyEntry fixedEntryOf(const std::vector<std::string>& symbols, bool isKeypad) {
    if (symbols.size() == 2) return {isKeypad ? "KEYPAD" : "TWO_LEVEL", symbols, {}};
    return {"ONE_LEVEL", symbols, {}};
}

bool hasThirdLevel(const std::vector<KeyLevels>& keys) {
    return std::any_of(keys.begin(), keys.end(), [](const KeyLevels& k) {
        return k.levels[2].codepoint || k.levels[3].codepoint;
    });
}

bool isLatinLetter(uint32_t codepoint) {
    return (codepoint >= 'a' && codepoint <= 'z') || (codepoint >= 'A' && codepoint <= 'Z');
}

// A layout that types Latin letters needs no second group; one with letters, none of them Latin, does.
bool needsLatinGroup(const std::vector<KeyLevels>& keys) {
    bool hasLetters = false;
    for (const KeyLevels& key : keys) {
        if (isLatinLetter(key.levels[0].codepoint) || isLatinLetter(key.levels[1].codepoint)) return false;
        hasLetters = hasLetters || isLetter(key);
    }
    return hasLetters;
}

void addLatinGroup(std::map<uint32_t, KeyEntry>& entries) {
    for (const auto& [code, symbols] : kLatinKeys) {
        KeyEntry& entry = entries[code];
        if (entry.type.empty()) entry = {"ONE_LEVEL", {"NoSymbol"}, {}};
        entry.latinSymbols = symbols;
    }
}

std::map<uint32_t, KeyEntry> entriesOf(const std::vector<KeyLevels>& keys) {
    std::map<uint32_t, KeyEntry> entries;
    for (const auto& [code, symbols] : kFixedKeys) {
        entries[code] = fixedEntryOf(symbols, kKeypadKeys.count(code) != 0);
    }
    for (const KeyLevels& key : keys) {
        if (kKeypadKeys.count(key.evdevCode) || levelCountOf(key) == 0) continue;
        entries[key.evdevCode] = entryOf(key);
    }
    bool levelThree = hasThirdLevel(keys);
    entries[kRightAlt] = {"ONE_LEVEL", {levelThree ? "ISO_Level3_Shift" : "Alt_R"}, {}};
    if (needsLatinGroup(keys)) addLatinGroup(entries);
    return entries;
}

std::string keyName(uint32_t code) { return "<E" + std::to_string(code) + ">"; }

void writeSymbols(std::ostringstream& out, const std::vector<std::string>& symbols) {
    out << "[ ";
    for (size_t i = 0; i < symbols.size(); i++) out << (i ? ", " : "") << symbols[i];
    out << " ]";
}

// A Latin letter of Group2 is ALPHABETIC (Caps Lock), the rest TWO_LEVEL.
std::string latinTypeOf(const std::vector<std::string>& symbols) {
    bool isLetter = symbols[0].size() == 1 && isLatinLetter(static_cast<unsigned char>(symbols[0][0]));
    return isLetter ? "ALPHABETIC" : "TWO_LEVEL";
}

void writeKey(std::ostringstream& out, uint32_t code, const KeyEntry& entry) {
    out << "    key " << keyName(code) << " { ";
    if (entry.latinSymbols.empty()) {
        out << "type= \"" << entry.type << "\", symbols[Group1]= ";
        writeSymbols(out, entry.symbols);
        out << " };\n";
        return;
    }
    out << "type[Group1]= \"" << entry.type << "\", type[Group2]= \"" << latinTypeOf(entry.latinSymbols)
        << "\", symbols[Group1]= ";
    writeSymbols(out, entry.symbols);
    out << ", symbols[Group2]= ";
    writeSymbols(out, entry.latinSymbols);
    out << " };\n";
}

void writeModifierMaps(std::ostringstream& out, bool levelThree) {
    out << "    modifier_map Shift { <E42>, <E54> };\n"
           "    modifier_map Lock { <E58> };\n"
           "    modifier_map Control { <E29>, <E97> };\n"
           "    modifier_map Mod2 { <E69> };\n"
           "    modifier_map Mod4 { <E125>, <E126> };\n";
    out << (levelThree ? "    modifier_map Mod1 { <E56> };\n    modifier_map Mod5 { <E100> };\n"
                       : "    modifier_map Mod1 { <E56>, <E100> };\n");
}

}  // namespace

std::string buildKeymapText(const std::vector<KeyLevels>& keys) {
    std::map<uint32_t, KeyEntry> entries = entriesOf(keys);
    std::ostringstream out;
    out << "xkb_keymap {\nxkb_keycodes \"pc-wayland\" {\n    minimum = 8;\n    maximum = 255;\n";
    for (const auto& [code, entry] : entries) out << "    " << keyName(code) << " = " << code + 8 << ";\n";
    out << "    indicator 1 = \"Caps Lock\";\n    indicator 2 = \"Num Lock\";\n};\n";
    out << kTypes << kCompat;
    bool hasLatinGroup = std::any_of(entries.begin(), entries.end(), [](const auto& e) { return !e.second.latinSymbols.empty(); });
    out << "xkb_symbols \"pc-wayland\" {\n    name[Group1] = \"Android\";\n";
    if (hasLatinGroup) out << "    name[Group2] = \"English (US)\";\n";
    for (const auto& [code, entry] : entries) writeKey(out, code, entry);
    writeModifierMaps(out, hasThirdLevel(keys));
    out << "};\n};\n";
    return out.str();
}

}  // namespace pcwl
