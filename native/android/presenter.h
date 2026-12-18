// The Scene on Android: one ASurfaceControl per surface, children of the Activity's SurfaceView
// layer, and buffers handed straight to SurfaceFlinger in one ASurfaceTransaction per frame. No
// composition happens here; shm pixels are the only thing copied.
#pragma once

#include <android/hardware_buffer.h>
#include <android/surface_control.h>

#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "android/bridge.h"
#include "core/gralloc_handle.h"
#include "core/slot_damage.h"
#include "core/task_queue.h"
#include "wl/scene.h"

namespace pcwl {

class Server;

class Presenter : public Scene {
public:
    Presenter(JavaBridge& bridge, std::shared_ptr<TaskQueue> queue, uint32_t androidUser);
    ~Presenter() override;

    void setServer(Server* server) { server_ = server; }
    // The Activity's layer for a window; takes over the reference.
    void attachWindow(WindowId window, ASurfaceControl* root);
    void detachWindow(WindowId window);

    void onWindowMapped(WindowId window, const WindowInfo& info) override;
    void onWindowChanged(WindowId window, const WindowInfo& info) override;
    void onWindowUnmapped(WindowId window) override;
    void onWindowRequest(WindowId window, WindowRequest request) override;
    void onWindowDisplayRequest(WindowId window, DisplayId display) override;
    void onWindowDrag(WindowId window, uint32_t edges) override;
    void onWindowSized(WindowId window, Size clientPx, Size framePx) override;
    void present(const WindowFrame& frame) override;
    void onCursor(WindowId window, const std::optional<CursorImage>& image) override;
    void onPointerLock(WindowId window, bool isLocked) override;
    void onTrayItemChanged(TrayItemId item, const TrayItemState& state) override;
    void onTrayItemRemoved(TrayItemId item) override;
    void onClipboard(ClipKind kind, const std::vector<uint8_t>& bytes) override;
    void onDragStart(WindowId window, const DragStart& start) override;
    void onKeyMonitor(const std::string& container, const KeyReport& report) override;
    void onTextInput(WindowId window, const TextInputReport& report) override;
    void onInputPanel(WindowId window, bool isShown) override;

    // Runs `then` on the compositor thread once the sync_file `fence` signals (at once for -1).
    void afterFence(int fence, std::function<void()> then);

private:
    static constexpr size_t kSlots = 4;

    // One shm copy target; shared with SurfaceFlinger's release callback.
    struct Slot {
        AHardwareBuffer* buffer = nullptr;
        int releaseFence = -1;
        bool isBusy = false;
        ~Slot();
    };

    // One Wayland surface: an unscaled container placed at the surface's origin (its children, the
    // subsurfaces and popups, are placed in it), and the buffer layer inside it, which alone gets the
    // crop and the buffer's scale. A scale on the container would scale every child again.
    struct Node {
        ASurfaceControl* control = nullptr;
        ASurfaceControl* content = nullptr;
        NodeId parent = 0;
        std::vector<std::shared_ptr<Slot>> slots;
        std::unique_ptr<SlotDamage> damage;
        int32_t slotWidth = 0;
        int32_t slotHeight = 0;
        uint32_t slotFormat = 0;
    };

    struct WindowLayers {
        ASurfaceControl* root = nullptr;
        std::map<NodeId, Node> nodes;
    };

    Node& nodeFor(WindowLayers& window, const NodeState& state);
    void setShmBuffer(ASurfaceTransaction* t, Node& node, const NodeState& state);
    void setDmabuf(ASurfaceTransaction* t, Node& node, const NodeState& state);
    void placeNode(ASurfaceTransaction* t, Node& node, const NodeState& state, double density);
    void removeNode(ASurfaceTransaction* t, WindowLayers& window, NodeId id,
                    std::vector<ASurfaceControl*>& released);
    void watchFrame(ASurfaceTransaction* t, uint64_t frameId);
    std::shared_ptr<Slot> freeSlot(Node& node, size_t& index);

    JavaBridge& bridge_;
    std::shared_ptr<TaskQueue> queue_;
    Server* server_ = nullptr;
    BufferIds bufferIds_;
    std::map<WindowId, WindowLayers> windows_;
};

}  // namespace pcwl
