// wl_seat 9 with a pointer and a keyboard, fed by the Activity's MotionEvents and KeyEvents.
// Also zwp_relative_pointer_manager_v1 1 and zwp_pointer_constraints_v1 1 (locked pointers become
// Android pointer capture), wp_cursor_shape_manager_v1 2, cursor surfaces (wl_pointer.set_cursor to PointerIcon) and xdg_popup grabs.
// Touch, tablets and text input are not here (phase 3); the clipboard is wl/selection.cc.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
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

class Seat {
public:
    explicit Seat(Server& server);
    ~Seat();

    // Input from Android. Positions are window pixels; times are milliseconds (CLOCK_MONOTONIC).
    void pointerMotion(WindowId window, double xPx, double yPx, uint32_t timeMs);
    void pointerButton(WindowId window, uint32_t button, bool isPressed, uint32_t timeMs);
    void pointerAxisStop(WindowId window, uint32_t axis, uint32_t source, uint32_t timeMs);
    void pointerAxis(WindowId window, uint32_t axis, double value, int32_t value120, uint32_t source,
                     uint32_t timeMs);
    void pointerLeave(WindowId window);
    void relativeMotion(WindowId window, double dx, double dy, double dxRaw, double dyRaw,
                        uint64_t timeUs);
    void key(WindowId window, uint32_t evdevCode, bool isPressed, uint32_t timeMs);
    void setKeyboardFocus(WindowId window, bool isFocused);
    bool setKeymap(const std::string& keymapText);

    // Hooks from the shell.
    void addPopupGrab(XdgPopup& popup);
    void onPopupUnmapped(XdgPopup& popup);
    void onSurfaceGone(Surface& surface);
    void onCursorCommitted(CursorRole& cursor);
    // wp_cursor_shape_device_v1.set_shape: the cursor is the Android pointer of that shape.
    void onCursorShape(wl_client* client, uint32_t shape);
    void onConstraintChanged();

    // Bookkeeping for bound resources.
    void addPointer(wl_resource* r);
    void addKeyboard(wl_resource* r);
    void addRelativePointer(wl_resource* r);
    void removeResource(wl_resource* r);
    void addConstraint(PointerConstraint* constraint);
    void removeConstraint(PointerConstraint* constraint);
    PointerConstraint* constraintOf(const Surface* surface) const;
    Server& server() const { return server_; }
    Surface* pointerFocus() const { return pointerFocus_; }
    WindowId pointerWindow() const { return pointerWindow_; }
    std::vector<CursorRole*>& cursors() { return cursors_; }

private:
    struct Hit {
        Surface* surface = nullptr;
        double x = 0;
        double y = 0;
    };

    Hit hitTest(Window& window, double x, double y) const;
    void setPointerFocus(Window* window, const Hit& hit);
    void sendPointerFrame(wl_client* client);
    void sendModifiers(wl_client* client);
    void updateKeyboardFocus();
    void setKeyboardSurface(Surface* surface);
    bool isInsideGrab(Surface* surface) const;
    void dismissGrabs();
    void updateConstraint();
    template <typename F>
    void forPointers(wl_client* client, F send);
    template <typename F>
    void forKeyboards(wl_client* client, F send);

    Server& server_;
    wl_global* global_ = nullptr;
    std::vector<wl_resource*> pointers_;
    std::vector<wl_resource*> keyboards_;
    std::vector<wl_resource*> relativePointers_;
    std::vector<CursorRole*> cursors_;
    std::vector<PointerConstraint*> constraints_;
    PointerConstraint* activeConstraint_ = nullptr;

    WindowId pointerWindow_ = 0;
    Surface* pointerFocus_ = nullptr;
    double pointerX_ = 0;
    double pointerY_ = 0;
    std::vector<uint32_t> swallowedButtons_;

    WindowId keyboardWindow_ = 0;
    Surface* keyboardFocus_ = nullptr;
    std::vector<uint32_t> pressedKeys_;
    std::vector<XdgPopup*> grabs_;

    xkb_context* xkbContext_ = nullptr;
    xkb_keymap* xkbKeymap_ = nullptr;
    xkb_state* xkbState_ = nullptr;
    int keymapFd_ = -1;
    uint32_t keymapSize_ = 0;
    uint32_t mods_[4] = {0, 0, 0, 0};
};

}  // namespace pcwl
