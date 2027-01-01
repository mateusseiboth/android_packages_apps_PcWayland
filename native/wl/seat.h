// wl_seat 9 with a pointer, a keyboard and (when Android has a touch screen) touch, fed by the Activity's
// MotionEvents and KeyEvents. Also zwp_relative_pointer_manager_v1 1 and zwp_pointer_constraints_v1 1
// (locked pointers become Android pointer capture), wp_cursor_shape_manager_v1 2, cursor surfaces
// (wl_pointer.set_cursor to PointerIcon) and xdg_popup grabs. Touchpad gestures are wl/gestures.cc, pens
// wl/tablet.cc, text input (Android's input method) wl/text_input.cc, Wayland input methods wl/input_method.cc, virtual keyboards wl/virtual_keyboard.cc; the clipboard is wl/selection.cc.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "wl/scene.h"

struct xkb_context;
struct xkb_keymap;
struct xkb_state;

namespace pcwl {

class Server;
class Surface;
class Window;
class XdgPopup;
class CursorRole;
class PointerConstraint;
class Gestures;
class Tablet;
class TextInput;
class InputMethod;

class Seat {
public:
    explicit Seat(Server& server);
    ~Seat();

    // Input from Android. Positions are window pixels; times are milliseconds (CLOCK_MONOTONIC).
    void pointerMotion(WindowId window, double xPx, double yPx, uint32_t timeMs);
    void pointerButton(WindowId window, uint32_t button, bool isPressed, uint32_t timeMs);
    // The end of a scroll: both axes stop, in one frame.
    void pointerScrollStop(WindowId window, uint32_t source, uint32_t timeMs);
    void pointerAxis(WindowId window, uint32_t axis, double value, int32_t value120, uint32_t source,
                     uint32_t timeMs);
    void pointerLeave(WindowId window);
    void relativeMotion(WindowId window, double dx, double dy, double dxRaw, double dyRaw,
                        uint64_t timeUs);
    void key(WindowId window, uint32_t evdevCode, bool isPressed, uint32_t timeMs);
    void setKeyboardFocus(WindowId window, bool isFocused);
    bool setKeymap(const std::string& keymapText);

    // Remote control (the RemoteDesktop portal, through Android): the keys of [source] (a session) go to the
    // focused window, pressed only while that window's app runs in [container]. A keysym is typed with the
    // key and the level (Shift, AltGr) of the keymap that makes it; one it has not is dropped.
    // [releaseInjected] lets go of every key the session still holds (it ended).
    void injectKey(const std::string& container, uint64_t source, uint32_t evdevCode, bool isPressed);
    void injectKeysym(const std::string& container, uint64_t source, uint32_t keysym, bool isPressed);
    void releaseInjected(uint64_t source);

    // Virtual keyboards (wl/virtual_keyboard.cc): keys and modifiers with the keymap [owner] set ([fd], [size]) go to
    // the focused client, which gets that keymap first; the next physical key (or the end of the keyboard that
    // set it) brings the seat's own keymap back.
    void virtualKeymapChanged(const void* owner, int fd, uint32_t size);
    void virtualKey(const void* owner, int fd, uint32_t size, uint32_t timeMs, uint32_t evdevCode, uint32_t state);
    void virtualModifiers(const void* owner, int fd, uint32_t size, uint32_t depressed, uint32_t latched,
                          uint32_t locked, uint32_t group);
    void releaseVirtualKeyboard(const void* owner);
    void restoreKeymap();
    // Android's keyboard deleting in the focused client's field: Backspace and Delete, each pressed and
    // released. A key held on the keyboard is left alone (the client repeats it).
    void sendImeKeys(uint32_t backspaces, uint32_t deletes);

    // Touch screen fingers ([id] is Android's pointer id). A finger on a client that bound no wl_touch
    // moves the pointer and holds the left button instead (one finger at a time). [touchFrame] ends the
    // batch of one MotionEvent; [touchCancel] ends every finger on the window (the system took them).
    void touchDown(WindowId window, int32_t id, double xPx, double yPx, uint32_t timeMs);
    void touchMotion(WindowId window, int32_t id, double xPx, double yPx, uint32_t timeMs);
    void touchUp(WindowId window, int32_t id, uint32_t timeMs);
    void touchFrame();
    void touchCancel(WindowId window);
    // What Android has: the seat offers touch only with a touch screen, tablets only with a stylus.
    void setInputDevices(bool hasTouchScreen, bool hasStylus);

    // Hooks from the shell.
    void addPopupGrab(XdgPopup& popup);
    void onPopupUnmapped(XdgPopup& popup);
    void onSurfaceGone(Surface& surface);
    void onCursorCommitted(CursorRole& cursor);
    // wp_cursor_shape_device_v1.set_shape: the cursor is the Android pointer of that shape.
    void onCursorShape(wl_client* client, uint32_t shape);
    void onConstraintChanged();
    // wl_pointer.set_cursor and zwp_tablet_tool_v2.set_cursor: [surface] (or none) becomes the cursor of
    // [window] when [client] is the one under it.
    void setCursorSurface(wl_client* client, WindowId window, wl_resource* errorTarget, uint32_t roleError,
                          wl_resource* surface, int32_t hotspotX, int32_t hotspotY);

    // Bookkeeping for bound resources.
    void addPointer(wl_resource* r);
    void addKeyboard(wl_resource* r);
    // wl_keyboard.repeat_info with the server's config to every keyboard that takes it (version 4 on).
    void sendRepeatInfo();
    void addRelativePointer(wl_resource* r);
    void addTouch(wl_resource* r);
    void addSeat(wl_resource* r);
    void removeResource(wl_resource* r);
    void addConstraint(PointerConstraint* constraint);
    void removeConstraint(PointerConstraint* constraint);
    PointerConstraint* constraintOf(const Surface* surface) const;
    Server& server() const { return server_; }
    Surface* pointerFocus() const { return pointerFocus_; }
    // The window Android says has the keyboard, and the surface that has it (null when none can take keys).
    WindowId keyboardWindow() const { return keyboardWindow_; }
    Surface* keyboardFocus() const { return keyboardFocus_; }
    WindowId pointerWindow() const { return pointerWindow_; }
    std::vector<CursorRole*>& cursors() { return cursors_; }
    Gestures& gestures() const { return *gestures_; }
    Tablet& tablet() const { return *tablet_; }
    TextInput& textInput() const { return *textInput_; }
    InputMethod& inputMethod() const { return *inputMethod_; }
    // The seat's keymap (a sealed file) and its modifiers (depressed, latched, locked, group).
    int keymapFd() const { return keymapFd_; }
    uint32_t keymapSize() const { return keymapSize_; }
    const uint32_t* modifiers() const { return mods_; }
    uint32_t capabilities() const;

    // The surface under (x, y) logical of the window, coordinates local to it.
    struct Hit {
        Surface* surface = nullptr;
        double x = 0;
        double y = 0;
    };
    Hit hitTest(Window& window, double x, double y) const;
    // Where window pixels (xPx, yPx) fall in [surface], which keeps the events it took even when they
    // leave it; nullopt once it is no longer in the window.
    std::optional<Hit> localTo(Window& window, Surface* surface, double xPx, double yPx) const;
    bool isInsideGrab(Surface* surface) const;
    // A popup of [window] holds a grab (xdg_popup.grab).
    bool hasGrabIn(const Window& window) const;
    void dismissGrabs();

private:
    // A finger on the screen: it stays with the surface it went down on.
    struct TouchPoint {
        int32_t id = 0;
        WindowId window = 0;
        Surface* surface = nullptr;
        bool isEmulated = false;   // drives the pointer: the client has no wl_touch
        bool isSwallowed = false;  // it dismissed a popup grab: nothing of it reaches a client
    };

    // A keysym typed by a session: its key, and the modifiers pressed for its level (released after it).
    struct InjectedKeysym {
        uint32_t evdevCode = 0;
        std::vector<uint32_t> modifiers;
    };

    bool isKeyTakenByMonitor(WindowId window, uint32_t evdevCode, bool isPressed);
    bool isInjectionTarget(const std::string& container) const;
    // The key and level (0 plain, 1 Shift, 2 AltGr, 3 Shift+AltGr) that make [keysym] now.
    bool findKeysym(uint32_t keysym, uint32_t& evdevCode, uint32_t& level) const;
    void setPointerFocus(Window* window, const Hit& hit);
    void sendPointerFrame(wl_client* client);
    void sendModifiers(wl_client* client);
    void updateKeyboardFocus();
    void setKeyboardSurface(Surface* surface);
    void useVirtualKeymap(const void* owner, int fd, uint32_t size);
    void updateConstraint();
    void unlockWindow();
    bool hasTouch(wl_client* client) const;
    TouchPoint* findTouch(WindowId window, int32_t id);
    void sendTouchDown(const TouchPoint& point, const Hit& hit, uint32_t timeMs);
    void markTouchFrame(wl_client* client);
    template <typename F>
    void forPointers(wl_client* client, F send);
    template <typename F>
    void forKeyboards(wl_client* client, F send);
    template <typename F>
    void forTouches(wl_client* client, F send);

    Server& server_;
    wl_global* global_ = nullptr;
    std::vector<wl_resource*> pointers_;
    std::vector<wl_resource*> keyboards_;
    std::vector<wl_resource*> relativePointers_;
    std::vector<wl_resource*> touches_;
    std::vector<wl_resource*> seats_;
    std::vector<CursorRole*> cursors_;
    std::vector<PointerConstraint*> constraints_;
    PointerConstraint* activeConstraint_ = nullptr;
    WindowId lockedWindow_ = 0;  // the window told about activeConstraint_; pointerWindow_ may be 0 by the unlock

    WindowId pointerWindow_ = 0;
    Surface* pointerFocus_ = nullptr;
    double pointerX_ = 0;
    double pointerY_ = 0;
    std::vector<uint32_t> swallowedButtons_;

    WindowId keyboardWindow_ = 0;
    Surface* keyboardFocus_ = nullptr;
    std::vector<uint32_t> pressedKeys_;
    std::vector<uint32_t> takenKeys_;       // presses a screen reader took: their releases go to it too
    std::vector<uint32_t> heldMonitorKeys_;  // of those, the screen reader's own modifiers still down
    std::vector<XdgPopup*> grabs_;
    std::map<uint64_t, std::vector<uint32_t>> injectedKeys_;  // by session: the keys it holds down
    std::map<std::pair<uint64_t, uint32_t>, InjectedKeysym> injectedKeysyms_;  // by (session, keysym)

    xkb_context* xkbContext_ = nullptr;
    xkb_keymap* xkbKeymap_ = nullptr;
    xkb_state* xkbState_ = nullptr;
    int keymapFd_ = -1;
    uint32_t keymapSize_ = 0;
    uint32_t mods_[4] = {0, 0, 0, 0};
    const void* keymapOwner_ = nullptr;  // the virtual keyboard whose keymap the clients hold (none: the seat's)

    bool hasTouchScreen_ = false;
    std::vector<TouchPoint> touchPoints_;
    std::vector<wl_client*> touchFrameClients_;  // clients with touch events since the last frame

    std::unique_ptr<Gestures> gestures_;
    std::unique_ptr<Tablet> tablet_;
    std::unique_ptr<TextInput> textInput_;
    std::unique_ptr<InputMethod> inputMethod_;
};

}  // namespace pcwl
