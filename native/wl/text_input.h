// zwp_text_input_manager_v3 2 and zwp_text_input_manager_v1 (wl/text_input_v1.cc, Chromium and Electron without
// flags, which map onto the same path): Android's input method types into Linux apps. The text-input focus follows
// the keyboard focus; the enabled text input of the focused surface is reported to the scene (its kind,
// its surrounding text, its cursor rectangle in window pixels), and what the input method does comes
// back as one batch of preedit, commit, delete and action events closed by done. One text input is
// served at a time (an input method on the seat, when there is one, takes the field instead of Android: wl/input_method.cc): an enable while another is enabled is ignored, as the protocol asks.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "core/text_input_state.h"
#include "wl/scene.h"

namespace pcwl {

class Seat;
class Surface;

struct Preedit {
    std::string text;  // UTF-8
    int32_t cursorBegin = 0;  // bytes in text; both -1 hides the cursor
    int32_t cursorEnd = 0;
};

// One step of the input method, applied by the client in the protocol's order: the old preedit goes,
// the surrounding bytes are deleted, the commit is inserted, the new preedit is shown, then the action.
// Keys come before all of that: the client's own Backspace and Delete (Firefox leaves delete_surrounding_text
// undone, #794), and the rest waits until the client has read them.
struct ImeEdit {
    std::optional<Preedit> preedit;
    std::string commit;
    uint32_t deleteBefore = 0;  // bytes
    uint32_t deleteAfter = 0;
    bool isSubmit = false;
    uint32_t keysBefore = 0;  // Backspace presses
    uint32_t keysAfter = 0;   // Delete presses

    bool hasText() const { return preedit || !commit.empty() || deleteBefore || deleteAfter || isSubmit; }
};

class TextInput;

// The zwp_text_input_manager_v1 global (wl/text_input_v1.cc).
void createTextInputV1Global(wl_display* display, TextInput* owner);

class TextInput {
public:
    explicit TextInput(Seat& seat);
    ~TextInput();

    // The keyboard focus moved ([surface] null: nowhere). Called after wl_keyboard.enter.
    void setFocus(Surface* surface, WindowId window);
    void onSurfaceGone(Surface& surface);
    // From Android: dropped unless [window] has the enabled text input.
    void sendEdit(WindowId window, const ImeEdit& edit);

    // A Wayland input method (wl/input_method.cc) appeared or went away: the enabled field moves between it and
    // Android's keyboard. What the input method commits is applied like what Android's does.
    void onInputMethodChanged();
    void applyInputMethodEdit(const ImeEdit& edit) { sendEdit(window_, edit); }

    // What differs between the protocol versions: the events a client gets and when a binding takes the focus.
    struct Binding;
    struct Dialect {
        bool (*wantsFocus)(const Binding&, const Surface& focus);
        void (*enter)(Binding&);
        void (*leave)(Binding&);
        void (*sendEdit)(Binding&, const ImeEdit&, bool canSubmit);
        // The preedit leaves the field before keys reach the client.
        void (*hidePreedit)(Binding&);
    };
    // One zwp_text_input_v3 or zwp_text_input_v1.
    struct Binding {
        TextInput* owner = nullptr;
        wl_resource* resource = nullptr;
        const Dialect* dialect = nullptr;
        Surface* entered = nullptr;  // the surface of the last enter, until its leave
        TextInputState state;
        Surface* activated = nullptr;  // v1: the surface of the last activate, until deactivate
        uint32_t clientSerial = 0;     // v1: the serial of the last commit_state
        bool hasContentType = false;   // v1
        bool hasPreedit = false;       // the last edit showed one
    };

    // Bookkeeping for bound resources.
    void addBinding(Binding* binding);
    void removeBinding(Binding* binding);
    void onCommitted(Binding& binding, bool isChanged);
    void onInputPanel(Binding& binding, bool isShown);
    // v1: activate and deactivate name the surface (and seat) themselves.
    void onActivated(Binding& binding, Surface& surface);
    void onDeactivated(Binding& binding);
    // v1 reset: the text changed outside of the input method.
    void onTextReset(Binding& binding);
    // xdg_wm_base.pong: the client read everything sent before the ping.
    void onPong(wl_client* client, uint32_t serial);

private:
    void enter(Binding& binding);
    void leave(Binding& binding);
    void report(const TextInputFields& fields, bool isNewField = false);
    void reportToAndroid(const TextInputFields& fields, bool isNewField);
    std::optional<Rect> cursorInWindow(const TextInputFields& fields) const;
    void apply(const ImeEdit& edit);
    void sendNow(const ImeEdit& edit);
    void holdUntilRead();
    void release();
    void dropHeld();
    static int onHoldTimeout(void* data);

    Seat& seat_;
    std::vector<Binding*> bindings_;
    Surface* focus_ = nullptr;
    WindowId window_ = 0;
    Binding* active_ = nullptr;  // the enabled text input of the focused surface
    // Edits waiting until the client has read the keys sent before them: GTK applies a done at once but queues
    // keys, so a commit sent right after the Backspaces of a replacement would land before them.
    std::deque<ImeEdit> held_;
    bool isHolding_ = false;
    uint32_t pingSerial_ = 0;
    wl_event_source* holdTimer_ = nullptr;
};

}  // namespace pcwl
