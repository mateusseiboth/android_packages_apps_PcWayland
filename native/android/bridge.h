// Calls from the compositor thread into the app's Kotlin side (NativeCompositor's callbacks).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "wl/scene.h"

namespace pcwl {

class JavaBridge {
public:
    virtual ~JavaBridge() = default;
    virtual void onWindowMapped(WindowId window, const WindowInfo& info) = 0;
    virtual void onWindowChanged(WindowId window, const WindowInfo& info) = 0;
    virtual void onWindowUnmapped(WindowId window) = 0;
    virtual void onWindowRequest(WindowId window, WindowRequest request) = 0;
    virtual void onWindowDisplayRequest(WindowId /*window*/, DisplayId /*display*/) {}
    virtual void onWindowDrag(WindowId window, uint32_t edges) = 0;
    virtual void onWindowSized(WindowId window, Size clientPx, Size framePx) = 0;
    virtual void onCursor(WindowId window, const std::optional<CursorImage>& image) = 0;
    virtual void onPointerLock(WindowId window, bool isLocked) = 0;
    virtual void onTrayItemChanged(TrayItemId item, const TrayItemState& state) = 0;
    virtual void onTrayItemRemoved(TrayItemId item) = 0;
    virtual void onClipboard(ClipKind kind, const std::vector<uint8_t>& bytes) = 0;
    virtual void onDragStart(WindowId window, const DragStart& start) = 0;
    virtual void onKeyMonitor(const std::string& container, const KeyReport& report) = 0;
    virtual void onTextInput(WindowId window, const TextInputReport& report) = 0;
    virtual void onInputPanel(WindowId window, bool isShown) = 0;
    // The compositor thread is about to end (detach it from the VM).
    virtual void onThreadExit() {}
};

}  // namespace pcwl
