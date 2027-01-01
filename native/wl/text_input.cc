#include "wl/text_input.h"

#include <algorithm>
#include <cmath>

#include "text-input-unstable-v3-server-protocol.h"
#include "wl/input_method.h"
#include "wl/seat.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/xdg.h"

namespace pcwl {

namespace {

constexpr uint32_t kTextInputVersion = 2;
// A client that never answers the ping (none of its objects is an xdg_wm_base) still gets the rest of an edit.
constexpr int kHoldTimeoutMs = 200;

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

bool wantsFocusV3(const TextInput::Binding& binding, const Surface& focus) {
    return wl_resource_get_client(binding.resource) == focus.client();
}

void enterV3(TextInput::Binding& binding) {
    binding.state.reset();
    zwp_text_input_v3_send_enter(binding.resource, binding.entered->resource());
}

void leaveV3(TextInput::Binding& binding) {
    zwp_text_input_v3_send_leave(binding.resource, binding.entered->resource());
}

void sendEditV3(TextInput::Binding& binding, const ImeEdit& edit, bool canSubmit) {
    wl_resource* r = binding.resource;
    if (edit.preedit) {
        zwp_text_input_v3_send_preedit_string(r, edit.preedit->text.c_str(), edit.preedit->cursorBegin,
                                              edit.preedit->cursorEnd);
    }
    if (!edit.commit.empty()) zwp_text_input_v3_send_commit_string(r, edit.commit.c_str());
    if (edit.deleteBefore || edit.deleteAfter) {
        zwp_text_input_v3_send_delete_surrounding_text(r, edit.deleteBefore, edit.deleteAfter);
    }
    uint32_t serial = binding.state.serial();
    bool isActionSupported = wl_resource_get_version(r) >= ZWP_TEXT_INPUT_V3_ACTION_SINCE_VERSION;
    if (edit.isSubmit && canSubmit && isActionSupported) {
        zwp_text_input_v3_send_action(r, ZWP_TEXT_INPUT_V3_ACTION_SUBMIT, serial);
    }
    zwp_text_input_v3_send_done(r, serial);
}

// A done with no preedit_string: the client drops its preedit.
void hidePreeditV3(TextInput::Binding& binding) { zwp_text_input_v3_send_done(binding.resource, binding.state.serial()); }

const TextInput::Dialect kDialectV3 = {wantsFocusV3, enterV3, leaveV3, sendEditV3, hidePreeditV3};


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
    binding->dialect = &kDialectV3;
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
    createTextInputV1Global(seat.server().display(), this);
    holdTimer_ = wl_event_loop_add_timer(seat.server().loop(), &TextInput::onHoldTimeout, this);
}

TextInput::~TextInput() {
    for (Binding* binding : bindings_) binding->owner = nullptr;
    wl_event_source_remove(holdTimer_);
}

void TextInput::addBinding(Binding* binding) {
    bindings_.push_back(binding);
    if (focus_ && binding->dialect->wantsFocus(*binding, *focus_)) enter(*binding);
}

void TextInput::removeBinding(Binding* binding) {
    std::erase(bindings_, binding);
    if (active_ != binding) return;
    dropHeld();
    active_ = nullptr;
    report(TextInputFields{});
}

void TextInput::enter(Binding& binding) {
    binding.entered = focus_;
    binding.dialect->enter(binding);
}

void TextInput::leave(Binding& binding) {
    binding.dialect->leave(binding);
    binding.entered = nullptr;
    binding.state.reset();
}

void TextInput::setFocus(Surface* surface, WindowId window) {
    if (surface == focus_ && window == window_) return;
    dropHeld();
    if (active_) report(TextInputFields{});
    active_ = nullptr;
    for (Binding* binding : bindings_) {
        if (binding->entered) leave(*binding);
    }
    focus_ = surface;
    window_ = surface ? window : 0;
    if (!surface) return;
    for (Binding* binding : bindings_) {
        if (binding->dialect->wantsFocus(*binding, *surface)) enter(*binding);
    }
}

// The surface is going away: no leave can name it any more.
void TextInput::onSurfaceGone(Surface& surface) {
    for (Binding* binding : bindings_) {
        if (binding->activated && surface.isAncestorOf(binding->activated)) binding->activated = nullptr;
    }
    if (!focus_ || !surface.isAncestorOf(focus_)) return;
    dropHeld();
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
    dropHeld();
    active_ = nullptr;
    report(fields);
}

// v1 activate: the text input names the surface itself, which may not have the keyboard yet.
void TextInput::onActivated(Binding& binding, Surface& surface) {
    if (binding.entered) leave(binding);
    binding.activated = &surface;
    if (!focus_ || !binding.dialect->wantsFocus(binding, *focus_)) return;
    enter(binding);
}

void TextInput::onDeactivated(Binding& binding) {
    binding.activated = nullptr;
    if (!binding.entered) return binding.state.disable();
    binding.state.disable();
    onCommitted(binding, true);
    leave(binding);
}

void TextInput::onTextReset(Binding& binding) { binding.state.setTextChangeCause(1); }

void TextInput::onInputPanel(Binding& binding, bool isShown) {
    if (!focus_ || binding.entered != focus_ || seat_.inputMethod().isAvailable()) return;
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

void TextInput::onInputMethodChanged() {
    if (!active_) return;
    const TextInputFields& fields = active_->state.current();
    if (!seat_.inputMethod().isAvailable()) return reportToAndroid(fields, true);
    reportToAndroid(TextInputFields{}, false);
    seat_.inputMethod().onField(focus_, window_, fields, true);
}

// The input method of the seat serves the field when there is one, Android's keyboard otherwise.
void TextInput::report(const TextInputFields& fields, bool isNewField) {
    if (!seat_.inputMethod().isAvailable()) return reportToAndroid(fields, isNewField);
    seat_.inputMethod().onField(focus_, window_, fields, isNewField);
}

void TextInput::reportToAndroid(const TextInputFields& fields, bool isNewField) {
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
    if (isHolding_) return held_.push_back(edit);
    apply(edit);
}

// Keys go at once, after the preedit leaves; the rest of the edit waits until the client has read them.
void TextInput::apply(const ImeEdit& edit) {
    if (!edit.keysBefore && !edit.keysAfter) return sendNow(edit);
    if (active_->hasPreedit) active_->dialect->hidePreedit(*active_);
    active_->hasPreedit = false;
    seat_.sendImeKeys(edit.keysBefore, edit.keysAfter);
    ImeEdit rest = edit;
    rest.keysBefore = 0;
    rest.keysAfter = 0;
    if (rest.hasText()) held_.push_front(rest);
    holdUntilRead();
}

void TextInput::sendNow(const ImeEdit& edit) {
    active_->hasPreedit = edit.preedit && !edit.preedit->text.empty();
    active_->dialect->sendEdit(*active_, edit, active_->state.current().canSubmit());
}

// The client answers a ping once it has read everything sent before it, the keys included.
void TextInput::holdUntilRead() {
    isHolding_ = true;
    pingSerial_ = seat_.server().nextSerial();
    pingClient(wl_resource_get_client(active_->resource), pingSerial_);
    wl_event_source_timer_update(holdTimer_, kHoldTimeoutMs);
}

void TextInput::onPong(wl_client* client, uint32_t serial) {
    if (!isHolding_ || serial != pingSerial_ || !active_ || wl_resource_get_client(active_->resource) != client) return;
    release();
}

int TextInput::onHoldTimeout(void* data) {
    auto* self = static_cast<TextInput*>(data);
    if (self->isHolding_ && self->active_) self->release();
    return 0;
}

// What waited goes in order, until an edit with keys holds again.
void TextInput::release() {
    isHolding_ = false;
    wl_event_source_timer_update(holdTimer_, 0);
    while (!held_.empty() && !isHolding_) {
        ImeEdit next = std::move(held_.front());
        held_.pop_front();
        apply(next);
    }
}

// The field went away: nothing that waited belongs to the next one.
void TextInput::dropHeld() {
    held_.clear();
    isHolding_ = false;
    wl_event_source_timer_update(holdTimer_, 0);
}

}  // namespace pcwl
