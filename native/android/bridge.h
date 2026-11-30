// Calls from the compositor thread into the app's Kotlin side (NativeCompositor's callbacks).
#pragma once

#include <optional>

#include "wl/scene.h"

namespace pcwl {

class JavaBridge {
public:
    virtual ~JavaBridge() = default;
    virtual void onWindowMapped(WindowId window, const WindowInfo& info) = 0;
    virtual void onWindowChanged(WindowId window, const WindowInfo& info) = 0;
    virtual void onWindowUnmapped(WindowId window) = 0;
    virtual void onWindowRequest(WindowId window, WindowRequest request) = 0;
    virtual void onWindowDrag(WindowId window, uint32_t edges) = 0;
    virtual void onCursor(WindowId window, const std::optional<CursorImage>& image) = 0;
    virtual void onPointerLock(WindowId window, bool isLocked) = 0;
    virtual void onTrayItemChanged(TrayItemId item, const TrayItemState& state) = 0;
    virtual void onTrayItemRemoved(TrayItemId item) = 0;
    // The compositor thread is about to end (detach it from the VM).
    virtual void onThreadExit() {}
};

}  // namespace pcwl
