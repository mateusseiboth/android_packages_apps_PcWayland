#include "wl/text_input.h"

#include <algorithm>
#include <cmath>

#include "text-input-unstable-v3-server-protocol.h"
#include "wl/seat.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/xdg.h"

namespace pcwl {

struct TextInput::Binding {
    TextInput* owner = nullptr;
    wl_resource* resource = nullptr;
    Surface* entered = nullptr;  // the surface of the last enter, until its leave
    TextInputState state;
};

namespace {

constexpr uint32_t kTextInputVersion = 2;

// Requests before an enter or after a leave change only state that the next enter throws away.
TextInput::Binding* bindingOf(wl_resource* r) { return static_cast<TextInput::Binding*>(wl_resource_get_user_data(r)); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void enable(wl_client*, wl_resource* r) { bindingOf(r)->state.enable(); }

void disable(wl_client*, wl_resource* r) { bindingOf(r)->state.disable(); }

void setSurroundingText(wl_client*, wl_resource* r, const char* text, int32_t cursor, int32_t anchor) {
    bindingOf(r)->state.setSurroundingText(text, cursor, anchor);
}

void setTextChangeCause(wl_client*, wl_resource* r, uint32_t cause) { bindingOf(r)->state.setTextChangeCause(cause); }

void setContentType(wl_client*, wl_resource* r, uint32_t hint, uint32_t purpose) {
    bindingOf(r)->state.setContentType(hint, purpose);
}

void setCursorRectangle(wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t width, int32_t height) {
    bindingOf(r)->state.setCursorRectangle({x, y, width, height});
}

void commit(wl_client*, wl_resource* r) {
    TextInput::Binding* binding = bindingOf(r);
    bool isChanged = binding->state.commit();
    if (binding->owner) binding->owner->onCommitted(*binding, isChanged);
}

void setAvailableActions(wl_client*, wl_resource* r, wl_array* actions) {
    std::vector<uint32_t> list(static_cast<uint32_t*>(actions->data),
                               static_cast<uint32_t*>(actions->data) + actions->size / sizeof(uint32_t));
    if (bindingOf(r)->state.setAvailableActions(list)) return;
    wl_resource_post_error(r, ZWP_TEXT_INPUT_V3_ERROR_INVALID_ACTION, "none or a repeated action");
}

void showInputPanel(wl_client*, wl_resource* r) {
    TextInput::Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->onInputPanel(*binding, true);
}

void hideInputPanel(wl_client*, wl_resource* r) {
    TextInput::Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->onInputPanel(*binding, false);
}

const struct zwp_text_input_v3_interface kTextInputImpl = {
    destroyRequest,     enable, disable, setSurroundingText, setTextChangeCause, setContentType,
    setCursorRectangle, commit, setAvailableActions, showInputPanel, hideInputPanel};

void destroyBinding(wl_resource* r) {
    TextInput::Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->removeBinding(binding);
    delete binding;
}

void getTextInput(wl_client* client, wl_resource* manager, uint32_t id, wl_resource*) {
    wl_resource* resource =
        wl_resource_create(client, &zwp_text_input_v3_interface, wl_resource_get_version(manager), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* binding = new TextInput::Binding();
    binding->owner = static_cast<TextInput*>(wl_resource_get_user_data(manager));
    binding->resource = resource;
    wl_resource_set_implementation(resource, &kTextInputImpl, binding, destroyBinding);
    binding->owner->addBinding(binding);
}

const struct zwp_text_input_manager_v3_interface kManagerImpl = {destroyRequest, getTextInput};

void bindManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_text_input_manager_v3_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kManagerImpl, data, nullptr);
}

int32_t toPixels(int32_t logical, double density) { return int32_t(std::lround(logical * density)); }

}  // namespace

TextInput::TextInput(Seat& seat) : seat_(seat) {
    wl_global_create(seat.server().display(), &zwp_text_input_manager_v3_interface, kTextInputVersion, this,
                     bindManager);
}

TextInput::~TextInput() {
    for (Binding* binding : bindings_) binding->owner = nullptr;
}

void TextInput::addBinding(Binding* binding) {
    bindings_.push_back(binding);
    if (focus_ && focus_->client() == wl_resource_get_client(binding->resource)) enter(*binding);
}

void TextInput::removeBinding(Binding* binding) {
    std::erase(bindings_, binding);
    if (active_ != binding) return;
    active_ = nullptr;
    report(TextInputFields{});
}

void TextInput::enter(Binding& binding) {
    binding.entered = focus_;
    binding.state.reset();
    zwp_text_input_v3_send_enter(binding.resource, focus_->resource());
}

void TextInput::setFocus(Surface* surface, WindowId window) {
    if (surface == focus_ && window == window_) return;
    if (active_) report(TextInputFields{});
    active_ = nullptr;
    for (Binding* binding : bindings_) {
        if (!binding->entered) continue;
        zwp_text_input_v3_send_leave(binding->resource, binding->entered->resource());
        binding->entered = nullptr;
        binding->state.reset();
    }
    focus_ = surface;
    window_ = surface ? window : 0;
    if (!surface) return;
    for (Binding* binding : bindings_) {
        if (wl_resource_get_client(binding->resource) == surface->client()) enter(*binding);
    }
}

// The surface is going away: no leave can name it any more.
void TextInput::onSurfaceGone(Surface& surface) {
    if (!focus_ || !surface.isAncestorOf(focus_)) return;
    if (active_) report(TextInputFields{});
    active_ = nullptr;
    for (Binding* binding : bindings_) {
        binding->entered = nullptr;
        binding->state.reset();
    }
    focus_ = nullptr;
    window_ = 0;
}

void TextInput::onCommitted(Binding& binding, bool isChanged) {
    if (!focus_ || binding.entered != focus_) return;
    const TextInputFields& fields = binding.state.current();
    if (fields.isEnabled) {
        if (active_ && active_ != &binding) return;  // another text input is enabled: ignored
        bool isNew = active_ != &binding;
        active_ = &binding;
        if (isChanged || isNew) report(fields, binding.state.isNewField() || isNew);
        return;
    }
    if (active_ != &binding) return;
    active_ = nullptr;
    report(fields);
}

void TextInput::onInputPanel(Binding& binding, bool isShown) {
    if (!focus_ || binding.entered != focus_) return;
    seat_.server().scene().onInputPanel(window_, isShown);
}

std::optional<Rect> TextInput::cursorInWindow(const TextInputFields& fields) const {
    if (!fields.cursorRectangle) return std::nullopt;
    Window* window = seat_.server().findWindow(window_);
    if (!window) return std::nullopt;
    std::vector<TreeEntry> tree = window->tree();
    auto entry = std::find_if(tree.begin(), tree.end(), [this](const TreeEntry& e) { return e.surface == focus_; });
    if (entry == tree.end()) return std::nullopt;
    double density = seat_.server().densityOf(*window);
    const Rect& r = *fields.cursorRectangle;
    return Rect{toPixels(r.x + entry->windowX, density), toPixels(r.y + entry->windowY, density),
                toPixels(r.w, density), toPixels(r.h, density)};
}

void TextInput::report(const TextInputFields& fields, bool isNewField) {
    TextInputReport out;
    out.isEnabled = fields.isEnabled;
    out.hint = fields.hint;
    out.purpose = fields.purpose;
    out.hasSurrounding = fields.surrounding.has_value();
    if (fields.surrounding) {
        out.surrounding = fields.surrounding->text;
        out.cursor = fields.surrounding->cursor;
        out.anchor = fields.surrounding->anchor;
    }
    out.cursorPx = cursorInWindow(fields);
    out.canSubmit = fields.canSubmit();
    out.isChangedOutside = fields.changeCause != 0;
    out.isNewField = isNewField;
    seat_.server().scene().onTextInput(window_, out);
}

void TextInput::sendEdit(WindowId window, const ImeEdit& edit) {
    if (!active_ || window != window_ || !active_->entered) return;
    wl_resource* r = active_->resource;
    if (edit.preedit) {
        zwp_text_input_v3_send_preedit_string(r, edit.preedit->text.c_str(), edit.preedit->cursorBegin,
                                              edit.preedit->cursorEnd);
    }
    if (!edit.commit.empty()) zwp_text_input_v3_send_commit_string(r, edit.commit.c_str());
    if (edit.deleteBefore || edit.deleteAfter) {
        zwp_text_input_v3_send_delete_surrounding_text(r, edit.deleteBefore, edit.deleteAfter);
    }
    uint32_t serial = active_->state.serial();
    bool canSubmit = wl_resource_get_version(r) >= ZWP_TEXT_INPUT_V3_ACTION_SINCE_VERSION &&
                     active_->state.current().canSubmit();
    if (edit.isSubmit && canSubmit) zwp_text_input_v3_send_action(r, ZWP_TEXT_INPUT_V3_ACTION_SUBMIT, serial);
    zwp_text_input_v3_send_done(r, serial);
}

}  // namespace pcwl
