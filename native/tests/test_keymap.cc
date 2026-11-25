#include <xkbcommon/xkbcommon.h>

#include <memory>

#include "core/keymap.h"
#include "tests/check.hh"

using namespace pcwl;

namespace {

constexpr uint32_t kKeyA = 30, kKey2 = 3, kKeyE = 18, kKeyApostrophe = 40, kKeyEsc = 1;
constexpr uint32_t kKeyLeftShift = 42, kKeyRightAlt = 100, kKeyCapsLock = 58, kKeyKp7 = 71;
constexpr uint32_t kKeyNumLock = 69, kKeyF5 = 63;

struct Compiled {
    xkb_context* context = nullptr;
    xkb_keymap* keymap = nullptr;
    xkb_state* state = nullptr;

    explicit Compiled(const std::string& text) {
        context = xkb_context_new(XKB_CONTEXT_NO_DEFAULT_INCLUDES);
        keymap = xkb_keymap_new_from_string(context, text.c_str(), XKB_KEYMAP_FORMAT_TEXT_V1,
                                            XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (keymap) state = xkb_state_new(keymap);
    }
    ~Compiled() {
        if (state) xkb_state_unref(state);
        if (keymap) xkb_keymap_unref(keymap);
        xkb_context_unref(context);
    }
    xkb_keysym_t symOf(uint32_t evdev) { return xkb_state_key_get_one_sym(state, evdev + 8); }
    void press(uint32_t evdev) { xkb_state_update_key(state, evdev + 8, XKB_KEY_DOWN); }
    void release(uint32_t evdev) { xkb_state_update_key(state, evdev + 8, XKB_KEY_UP); }
};

std::vector<KeyLevels> portugueseKeys() {
    return {
        {kKeyA, {{'a'}, {'A'}, {0xe6}, {0xc6}}},
        {kKey2, {{'2'}, {'@'}, {0xb2}, {}}},
        {kKeyE, {{'e'}, {'E'}, {0x20ac}, {}}},
        {kKeyApostrophe, {{0x0303, true}, {0x0302, true}, {}, {}}},
    };
}

}  // namespace

static void theKeymapCompiles() {
    Compiled c(buildKeymapText(portugueseKeys()));
    CHECK(c.keymap != nullptr);
}

static void lettersFollowShiftAndCapsLock() {
    Compiled c(buildKeymapText(portugueseKeys()));
    CHECK_EQ(c.symOf(kKeyA), xkb_keysym_t(XKB_KEY_a));
    c.press(kKeyLeftShift);
    CHECK_EQ(c.symOf(kKeyA), xkb_keysym_t(XKB_KEY_A));
    c.release(kKeyLeftShift);
    c.press(kKeyCapsLock);
    c.release(kKeyCapsLock);
    CHECK_EQ(c.symOf(kKeyA), xkb_keysym_t(XKB_KEY_A));
}

static void altGrReachesTheThirdLevel() {
    Compiled c(buildKeymapText(portugueseKeys()));
    c.press(kKeyRightAlt);
    CHECK_EQ(c.symOf(kKeyE), xkb_keysym_t(XKB_KEY_EuroSign));
    CHECK_EQ(c.symOf(kKey2), xkb_keysym_t(XKB_KEY_twosuperior));
    c.press(kKeyLeftShift);
    CHECK_EQ(c.symOf(kKeyA), xkb_keysym_t(XKB_KEY_AE));
}

static void withoutThirdLevelsRightAltIsAlt() {
    Compiled c(buildKeymapText({{kKeyA, {{'a'}, {'A'}, {}, {}}}}));
    CHECK_EQ(c.symOf(kKeyRightAlt), xkb_keysym_t(XKB_KEY_Alt_R));
    c.press(kKeyRightAlt);
    CHECK(xkb_state_mod_name_is_active(c.state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0);
}

static void combiningAccentsBecomeDeadKeys() {
    Compiled c(buildKeymapText(portugueseKeys()));
    CHECK_EQ(c.symOf(kKeyApostrophe), xkb_keysym_t(XKB_KEY_dead_tilde));
    c.press(kKeyLeftShift);
    CHECK_EQ(c.symOf(kKeyApostrophe), xkb_keysym_t(XKB_KEY_dead_circumflex));
}

static void functionKeysComeFromTheFixedTable() {
    Compiled c(buildKeymapText(portugueseKeys()));
    CHECK_EQ(c.symOf(kKeyEsc), xkb_keysym_t(XKB_KEY_Escape));
    CHECK_EQ(c.symOf(kKeyF5), xkb_keysym_t(XKB_KEY_F5));
    CHECK_EQ(c.symOf(kKeyKp7), xkb_keysym_t(XKB_KEY_KP_Home));
    c.press(kKeyNumLock);
    c.release(kKeyNumLock);
    CHECK_EQ(c.symOf(kKeyKp7), xkb_keysym_t(XKB_KEY_KP_7));
}

static void controlAndSuperAreModifiers() {
    Compiled c(buildKeymapText(portugueseKeys()));
    c.press(29);
    CHECK(xkb_state_mod_name_is_active(c.state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
    c.press(125);
    CHECK(xkb_state_mod_name_is_active(c.state, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0);
}

static void aLayoutKeyOverridesTheFixedTable() {
    // Android layouts may put characters on keys the fixed table knows (102nd key, keypad comma).
    Compiled c(buildKeymapText({{kKeyEsc, {{'x'}, {}, {}, {}}}}));
    CHECK_EQ(c.symOf(kKeyEsc), xkb_keysym_t(XKB_KEY_x));
}

static void keypadKeysKeepTheirFixedType() {
    Compiled c(buildKeymapText({{kKeyKp7, {{'7'}, {}, {}, {}}}}));
    CHECK_EQ(c.symOf(kKeyKp7), xkb_keysym_t(XKB_KEY_KP_Home));
}

int main() {
    RUN(theKeymapCompiles);
    RUN(lettersFollowShiftAndCapsLock);
    RUN(altGrReachesTheThirdLevel);
    RUN(withoutThirdLevelsRightAltIsAlt);
    RUN(combiningAccentsBecomeDeadKeys);
    RUN(functionKeysComeFromTheFixedTable);
    RUN(controlAndSuperAreModifiers);
    RUN(aLayoutKeyOverridesTheFixedTable);
    RUN(keypadKeysKeepTheirFixedType);
    return CHECK_DONE();
}
