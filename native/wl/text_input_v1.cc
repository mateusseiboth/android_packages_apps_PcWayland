// zwp_text_input_manager_v1: what Chromium and Electron use without flags. It rides on the same TextInput as
// v3 (wl/text_input.cc), and so on Android's input method: activate and deactivate take the place of
// enable and disable, commit_state of commit (its serial is the one the events carry back), the preedit
// goes out as preedit_cursor, preedit_styling and preedit_string, a delete and a commit as
// delete_surrounding_text and commit_string. The keyboard's Enter and Backspace stay real wl_keyboard keys
// (no available action: Android sends KEYCODE_ENTER; with no surrounding text it sends KEYCODE_DEL), so
// the keysym event is never needed. The language, the text direction, modifiers_map and invoke_action
// have nothing to carry.
#include <cstdint>

#include "core/text_input_state.h"
#include "text-input-unstable-v1-server-protocol.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/text_input.h"

namespace pcwl {

namespace {

using Binding = TextInput::Binding;

Binding* bindingOf(wl_resource* r) { return static_cast<Binding*>(wl_resource_get_user_data(r)); }

void activate(wl_client*, wl_resource* r, wl_resource*, wl_resource* surface) {
    Binding* binding = bindingOf(r);
    Surface* target = Surface::from(surface);
    if (binding->owner && target) binding->owner->onActivated(*binding, *target);
}

void deactivate(wl_client*, wl_resource* r, wl_resource*) {
    Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->onDeactivated(*binding);
}

void showInputPanel(wl_client*, wl_resource* r) {
    Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->onInputPanel(*binding, true);
}

void hideInputPanel(wl_client*, wl_resource* r) {
    Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->onInputPanel(*binding, false);
}

void reset(wl_client*, wl_resource* r) {
    Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->onTextReset(*binding);
}

void setSurroundingText(wl_client*, wl_resource* r, const char* text, uint32_t cursor, uint32_t anchor) {
    bindingOf(r)->state.setSurroundingText(text, int32_t(cursor), int32_t(anchor));
}

void setContentType(wl_client*, wl_resource* r, uint32_t hint, uint32_t purpose) {
    Binding* binding = bindingOf(r);
    binding->hasContentType = true;
    binding->state.setContentType(hint, textInputPurposeFromV1(purpose));
}

void setCursorRectangle(wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t width, int32_t height) {
    bindingOf(r)->state.setCursorRectangle({x, y, width, height});
}

void setPreferredLanguage(wl_client*, wl_resource*, const char*) {}

void commitState(wl_client*, wl_resource* r, uint32_t serial) {
    Binding* binding = bindingOf(r);
    binding->clientSerial = serial;
    bool isChanged = binding->state.commit();
    if (binding->owner) binding->owner->onCommitted(*binding, isChanged);
}

void invokeAction(wl_client*, wl_resource*, uint32_t, uint32_t) {}

const struct zwp_text_input_v1_interface kTextInputImpl = {
    activate,           deactivate,         showInputPanel,       hideInputPanel,
    reset,              setSurroundingText, setContentType,       setCursorRectangle,
    setPreferredLanguage, commitState,      invokeAction};

// The surface the client activated, or one inside its tree, has the keyboard.
bool wantsFocus(const Binding& binding, const Surface& focus) {
    return binding.activated && binding.activated->isAncestorOf(&focus);
}

void enter(Binding& binding) {
    binding.state.activate();
    if (!binding.hasContentType) binding.state.setContentType(kTextInputV1DefaultHint, 0);
    zwp_text_input_v1_send_enter(binding.resource, binding.activated->resource());
}

void leave(Binding& binding) {
    binding.hasContentType = false;
    zwp_text_input_v1_send_leave(binding.resource);
}

void sendPreedit(wl_resource* r, uint32_t serial, const Preedit& preedit) {
    zwp_text_input_v1_send_preedit_cursor(r, preedit.cursorBegin < 0 ? -1 : preedit.cursorBegin);
    if (!preedit.text.empty()) {
        zwp_text_input_v1_send_preedit_styling(r, 0, uint32_t(preedit.text.size()),
                                               ZWP_TEXT_INPUT_V1_PREEDIT_STYLE_UNDERLINE);
    }
    zwp_text_input_v1_send_preedit_string(r, serial, preedit.text.c_str(), preedit.text.c_str());
}

// The old preedit goes with the commit_string; a delete only counts with a commit_string after it.
void sendEdit(Binding& binding, const ImeEdit& edit, bool) {
    wl_resource* r = binding.resource;
    uint32_t serial = binding.clientSerial;
    bool isDelete = edit.deleteBefore || edit.deleteAfter;
    if (isDelete) {
        zwp_text_input_v1_send_delete_surrounding_text(r, -int32_t(edit.deleteBefore),
                                                       edit.deleteBefore + edit.deleteAfter);
    }
    if (isDelete || !edit.commit.empty()) zwp_text_input_v1_send_commit_string(r, serial, edit.commit.c_str());
    if (edit.preedit) sendPreedit(r, serial, *edit.preedit);
}

void hidePreedit(Binding& binding) {
    zwp_text_input_v1_send_preedit_string(binding.resource, binding.clientSerial, "", "");
}

const TextInput::Dialect kDialectV1 = {wantsFocus, enter, leave, sendEdit, hidePreedit};

void createTextInput(wl_client* client, wl_resource* manager, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &zwp_text_input_v1_interface, wl_resource_get_version(manager), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* binding = new Binding();
    binding->owner = static_cast<TextInput*>(wl_resource_get_user_data(manager));
    binding->resource = resource;
    binding->dialect = &kDialectV1;
    wl_resource_set_implementation(resource, &kTextInputImpl, binding, [](wl_resource* r) {
        Binding* b = bindingOf(r);
        if (b->owner) b->owner->removeBinding(b);
        delete b;
    });
    binding->owner->addBinding(binding);
}

const struct zwp_text_input_manager_v1_interface kManagerImpl = {createTextInput};

void bindManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_text_input_manager_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kManagerImpl, data, nullptr);
}

}  // namespace

void createTextInputV1Global(wl_display* display, TextInput* owner) {
    wl_global_create(display, &zwp_text_input_manager_v1_interface, 1, owner, bindManager);
}

}  // namespace pcwl
