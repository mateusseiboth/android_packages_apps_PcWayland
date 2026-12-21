// What the protocol side asks of the presenter: one Android window per toplevel and one layer per
// surface. android/ implements it with Activities and ASurfaceControls; tests record the calls.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/clipboard.h"
#include "core/region.h"
#include "core/scale.h"
#include "core/tray_state.h"

namespace pcwl {

class Buffer;

using WindowId = uint32_t;
using NodeId = uint32_t;

// Android's display id; the default display is the primary one, where windows open until Android says otherwise.
using DisplayId = int32_t;
constexpr DisplayId kPrimaryDisplay = 0;

// One Android display as a wl_output: its size in its own pixels, its density, and where it sits among the
// others in dp (Android's display topology), which is the logical position of the output.
struct DisplayInfo {
    DisplayId id = kPrimaryDisplay;
    int32_t widthPx = 1920;
    int32_t heightPx = 1080;
    double density = 1.0;
    int32_t refreshMilliHz = 60000;
    int32_t leftDp = 0;
    int32_t topDp = 0;
    // The display without its status bar and taskbar, in pixels (0: not known, the whole display).
    int32_t workWidthPx = 0;
    int32_t workHeightPx = 0;
};

struct WindowInfo {
    std::string title;
    std::string appId;
    WindowId parent = 0;
    Size size;  // the window geometry in logical coordinates
    Size minSize;
    Size maxSize;
    // The client draws its own title bar: when first mapped it had no zxdg_toplevel_decoration_v1, or it
    // had asked for client_side.
    bool isSelfDecorated = false;
};

enum class WindowRequest { Fullscreen, ExitFullscreen, Minimize, Maximize, ExitMaximize, Activate };

// One surface of a window's tree, as it should look after the commit. Positions are logical and
// relative to the parent node (the window's content origin for the root).
struct NodeState {
    NodeId id = 0;
    NodeId parent = 0;  // 0: the window itself
    int32_t x = 0;
    int32_t y = 0;
    int32_t z = 0;  // among siblings; below zero is under the parent
    bool isVisible = false;
    Buffer* buffer = nullptr;
    bool hasNewBuffer = false;
    SurfaceContent content;
    Region damage;  // buffer pixels, only with hasNewBuffer
    Region opaque;  // logical
};

struct WindowFrame {
    WindowId window = 0;
    uint64_t frameId = 0;
    std::vector<NodeState> nodes;  // parents before children
    std::vector<NodeId> removed;
};

struct CursorImage {
    // wp_cursor_shape_device_v1.shape the client asked for, 0 when it sent an image instead. The
    // presenter shows Android's pointer of that shape and ignores the pixels.
    uint32_t shape = 0;
    int32_t width = 0;  // pixels of the buffer
    int32_t height = 0;
    // The cursor surface's size in logical coordinates: the buffer over its scale, or the
    // wp_viewport destination (GTK 4 draws fractional-scale cursors that way).
    int32_t surfaceWidth = 0;
    int32_t surfaceHeight = 0;
    int32_t hotspotX = 0;  // logical, from the surface's top left
    int32_t hotspotY = 0;
    std::vector<uint32_t> pixels;  // 0xAARRGGBB, not premultiplied
};

// The text field a window's focused surface edits (zwp_text_input_v3), for Android's input method.
struct TextInputReport {
    bool isEnabled = false;
    uint32_t hint = 0;     // zwp_text_input_v3.content_hint bits
    uint32_t purpose = 0;  // zwp_text_input_v3.content_purpose
    bool hasSurrounding = false;
    std::string surrounding;  // UTF-8
    int32_t cursor = 0;       // byte offsets in surrounding
    int32_t anchor = 0;
    std::optional<Rect> cursorPx;   // window pixels
    bool canSubmit = false;         // the client takes the submit action
    bool isChangedOutside = false;  // the text changed by other means than the input method
    bool isNewField = false;        // an enable: what the input method knew of the field is gone
};

// What a Linux app drags (wl_data_device.start_drag), read up front for the Android apps that may take the
// drop: text and a list of files (text/uri-list, as the app wrote it). [mimes] is everything it offers.
//
// [icon] is the surface the app drew for the drag (hotspot: where the pointer is in it, logical), when it gave one
// and its buffer could be read; [density] is Android pixels per logical unit on the window's display, so the icon
// shows at the size the app drew it.
struct DragStart {
    std::vector<std::string> mimes;
    std::optional<std::vector<uint8_t>> text;
    std::optional<std::vector<uint8_t>> uriList;
    std::optional<CursorImage> icon;
    double density = 1.0;
};

// A key a screen reader asked to see (org.freedesktop.a11y.KeyboardMonitor's KeyEvent): the focused app did
// not get it.
struct KeyReport {
    bool isReleased = false;
    uint32_t state = 0;    // X11 modifier bits
    uint32_t keysym = 0;
    uint32_t unichar = 0;
    uint16_t keycode = 0;  // evdev code + 8
};

class Scene {
public:
    virtual ~Scene() = default;
    virtual void onWindowMapped(WindowId window, const WindowInfo& info) = 0;
    virtual void onWindowChanged(WindowId window, const WindowInfo& info) = 0;
    virtual void onWindowUnmapped(WindowId window) = 0;
    virtual void onWindowRequest(WindowId window, WindowRequest request) = 0;
    // xdg_toplevel.set_fullscreen named an output: the window should go to that Android display. Sent before the
    // Fullscreen request it belongs to.
    virtual void onWindowDisplayRequest(WindowId /*window*/, DisplayId /*display*/) {}
    // xdg_toplevel.move (edges 0) or resize (xdg_toplevel.resize_edge): the window follows the
    // pointer until its button is released.
    virtual void onWindowDrag(WindowId window, uint32_t edges) = 0;
    // Shows the frame; the presenter reports back through Server::onFrameLatched and
    // Server::onFramePresented, and unlocks every buffer it no longer reads.
    virtual void present(const WindowFrame& frame) = 0;
    virtual void onCursor(WindowId window, const std::optional<CursorImage>& image) = 0;
    virtual void onPointerLock(WindowId window, bool isLocked) = 0;
    // The size the client settled on, once it has acked the configure carrying the window's size:
    // another one when it keeps its own (a minimum size, a terminal's character grid, an app or an
    // X11 window resizing itself). The Android window follows it, so no black band shows around the
    // content. Both in Android pixels, equal when the client fills the window; sent when either changes.
    virtual void onWindowSized(WindowId, Size /*clientPx*/, Size /*framePx*/) {}
    // A tray icon of a container's app (pc_tray_item_v1) was committed, or went away.
    virtual void onTrayItemChanged(TrayItemId, const TrayItemState&) {}
    virtual void onTrayItemRemoved(TrayItemId) {}
    // A Linux app copied something: Android's clipboard should hold it.
    virtual void onClipboard(ClipKind, const std::vector<uint8_t>&) {}
    // A Linux app started a drag in [window]: Android's drag and drop carries it (a global drag, so other
    // Linux windows and Android apps are targets). Answered by Server::onDragStartFailed when it cannot start.
    virtual void onDragStart(WindowId /*window*/, const DragStart&) {}
    // A key went to a container's screen reader instead of the app (Server::setKeyGrabs).
    virtual void onKeyMonitor(const std::string& /*container*/, const KeyReport&) {}
    // The window's text field changed: enabled, its kind, its text or where its cursor is.
    virtual void onTextInput(WindowId, const TextInputReport&) {}
    // zwp_text_input_v3.show_input_panel and hide_input_panel: the on-screen keyboard.
    virtual void onInputPanel(WindowId, bool /*isShown*/) {}
};

}  // namespace pcwl
