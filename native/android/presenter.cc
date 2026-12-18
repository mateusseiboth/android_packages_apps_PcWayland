#include "android/presenter.h"

#include <android/sync.h>
#include <log/log.h>
#include <unistd.h>
#include <wayland-server-core.h>

#include <algorithm>
#include <cmath>
#include <ctime>

#include "android/importer.h"
#include "core/formats.h"
#include "core/scale.h"
#include "wl/buffer.h"
#include "wl/server.h"

namespace pcwl {
namespace {

constexpr int32_t kRootZ = 1;  // above the SurfaceView's own (empty) buffer layer
constexpr uint32_t kPresentedFlags = 0x7;  // vsync, hardware clock, hardware completion

uint32_t nowMs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return uint32_t(uint64_t(now.tv_sec) * 1000 + uint64_t(now.tv_nsec) / 1000000);
}

// The time a signaled sync_file fence signaled at.
uint64_t signalTimeOf(int fence) {
    struct sync_file_info* info = sync_file_info(fence);
    if (!info) return 0;
    uint64_t latest = 0;
    const sync_fence_info* fences = sync_get_fence_info(info);
    for (uint32_t i = 0; i < info->num_fences; i++) latest = std::max<uint64_t>(latest, fences[i].timestamp_ns);
    sync_file_info_free(info);
    return latest;
}

struct FenceWait {
    std::function<void()> then;
    wl_event_source* source = nullptr;
    int fd = -1;
};

int onFenceReady(int, uint32_t, void* data) {
    auto* wait = static_cast<FenceWait*>(data);
    wl_event_source_remove(wait->source);
    close(wait->fd);
    wait->then();
    delete wait;
    return 0;
}

// Contexts SurfaceFlinger's callbacks carry to a binder thread; they only post to the queue.
struct FrameContext {
    std::shared_ptr<TaskQueue> queue;
    std::function<void(ASurfaceTransactionStats*)> onStats;
};

void onFrameStats(void* data, ASurfaceTransactionStats* stats) {
    auto* context = static_cast<FrameContext*>(data);
    context->onStats(stats);
    delete context;
}

struct ReleaseContext {
    std::shared_ptr<TaskQueue> queue;
    std::function<void(int fence)> onRelease;
};

void onBufferReleased(void* data, int fence) {
    auto* context = static_cast<ReleaseContext*>(data);
    context->onRelease(fence);
    delete context;
}

ARect rectOf(const Rect& r) { return {r.x, r.y, r.x + r.w, r.y + r.h}; }

void setDamage(ASurfaceTransaction* t, ASurfaceControl* control, const Region& damage) {
    std::vector<ARect> rects;
    for (const Rect& r : damage.rects()) rects.push_back(rectOf(r));
    ASurfaceTransaction_setDamageRegion(t, control, rects.empty() ? nullptr : rects.data(), uint32_t(rects.size()));
}

}  // namespace

Presenter::Slot::~Slot() {
    if (buffer) AHardwareBuffer_release(buffer);
    if (releaseFence >= 0) close(releaseFence);
}

Presenter::Presenter(JavaBridge& bridge, std::shared_ptr<TaskQueue> queue, uint32_t androidUser)
    : bridge_(bridge), queue_(std::move(queue)), bufferIds_(androidUser) {}

Presenter::~Presenter() {
    for (auto& [id, window] : windows_) {
        for (auto& [nodeId, node] : window.nodes) {
            ASurfaceControl_release(node.content);
            ASurfaceControl_release(node.control);
        }
        if (window.root) ASurfaceControl_release(window.root);
    }
}

void Presenter::afterFence(int fence, std::function<void()> then) {
    if (fence < 0 || !server_) {
        if (fence >= 0) close(fence);
        then();
        return;
    }
    auto* wait = new FenceWait{std::move(then), nullptr, fence};
    wait->source = wl_event_loop_add_fd(server_->loop(), fence, WL_EVENT_READABLE, onFenceReady, wait);
}

void Presenter::attachWindow(WindowId id, ASurfaceControl* root) {
    WindowLayers& window = windows_[id];
    ASurfaceControl* old = window.root;
    window.root = root;
    ASurfaceTransaction* t = ASurfaceTransaction_create();
    for (auto& [nodeId, node] : window.nodes) {
        if (node.parent == 0) ASurfaceTransaction_reparent(t, node.control, root);
    }
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    if (old) ASurfaceControl_release(old);
}

void Presenter::detachWindow(WindowId id) {
    auto found = windows_.find(id);
    if (found == windows_.end() || !found->second.root) return;
    // The Activity's layer goes away with its surface; ours stay off screen until the next attach.
    ASurfaceControl_release(found->second.root);
    found->second.root = nullptr;
}

void Presenter::onWindowMapped(WindowId window, const WindowInfo& info) { bridge_.onWindowMapped(window, info); }

void Presenter::onWindowChanged(WindowId window, const WindowInfo& info) { bridge_.onWindowChanged(window, info); }

void Presenter::onWindowUnmapped(WindowId id) {
    auto found = windows_.find(id);
    if (found != windows_.end()) {
        ASurfaceTransaction* t = ASurfaceTransaction_create();
        std::vector<ASurfaceControl*> released;
        while (!found->second.nodes.empty()) removeNode(t, found->second, found->second.nodes.begin()->first, released);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
        for (ASurfaceControl* control : released) ASurfaceControl_release(control);
        if (found->second.root) ASurfaceControl_release(found->second.root);
        windows_.erase(found);
    }
    bridge_.onWindowUnmapped(id);
}

void Presenter::onWindowRequest(WindowId window, WindowRequest request) { bridge_.onWindowRequest(window, request); }

void Presenter::onWindowDisplayRequest(WindowId window, DisplayId display) {
    bridge_.onWindowDisplayRequest(window, display);
}

void Presenter::onWindowDrag(WindowId window, uint32_t edges) { bridge_.onWindowDrag(window, edges); }

void Presenter::onWindowSized(WindowId window, Size clientPx, Size framePx) {
    bridge_.onWindowSized(window, clientPx, framePx);
}

void Presenter::onCursor(WindowId window, const std::optional<CursorImage>& image) { bridge_.onCursor(window, image); }

void Presenter::onTrayItemChanged(TrayItemId item, const TrayItemState& state) {
    bridge_.onTrayItemChanged(item, state);
}

void Presenter::onTrayItemRemoved(TrayItemId item) { bridge_.onTrayItemRemoved(item); }

void Presenter::onClipboard(ClipKind kind, const std::vector<uint8_t>& bytes) { bridge_.onClipboard(kind, bytes); }

void Presenter::onDragStart(WindowId window, const DragStart& start) { bridge_.onDragStart(window, start); }

void Presenter::onKeyMonitor(const std::string& container, const KeyReport& report) {
    bridge_.onKeyMonitor(container, report);
}

void Presenter::onTextInput(WindowId window, const TextInputReport& report) { bridge_.onTextInput(window, report); }

void Presenter::onInputPanel(WindowId window, bool isShown) { bridge_.onInputPanel(window, isShown); }

void Presenter::onPointerLock(WindowId window, bool isLocked) { bridge_.onPointerLock(window, isLocked); }

Presenter::Node& Presenter::nodeFor(WindowLayers& window, const NodeState& state) {
    auto found = window.nodes.find(state.id);
    if (found != window.nodes.end()) return found->second;
    ASurfaceControl* parent = state.parent ? window.nodes.at(state.parent).control : window.root;
    Node& node = window.nodes[state.id];
    node.control = ASurfaceControl_create(parent, "pc-wayland surface");
    node.content = ASurfaceControl_create(node.control, "pc-wayland buffer");
    node.parent = state.parent;
    return node;
}

void Presenter::removeNode(ASurfaceTransaction* t, WindowLayers& window, NodeId id,
                           std::vector<ASurfaceControl*>& released) {
    auto found = window.nodes.find(id);
    if (found == window.nodes.end()) return;
    ASurfaceTransaction_reparent(t, found->second.control, nullptr);
    released.push_back(found->second.content);
    released.push_back(found->second.control);
    window.nodes.erase(found);
}

std::shared_ptr<Presenter::Slot> Presenter::freeSlot(Node& node, size_t& index) {
    for (size_t step = 0; step < kSlots; step++) {
        size_t candidate = node.damage->next();
        if (!node.slots[candidate]->isBusy) {
            index = candidate;
            return node.slots[candidate];
        }
    }
    // SurfaceFlinger holds every copy: write the oldest one anyway (a torn frame beats a stall).
    index = node.damage->next();
    return node.slots[index];
}

void Presenter::setShmBuffer(ASurfaceTransaction* t, Node& node, const NodeState& state) {
    Buffer& buffer = *state.buffer;
    bool isNewShape = node.slotWidth != buffer.width() || node.slotHeight != buffer.height() ||
                      node.slotFormat != buffer.drmFormat();
    if (isNewShape) {
        node.slots.clear();
        for (size_t i = 0; i < kSlots; i++) {
            auto slot = std::make_shared<Slot>();
            slot->buffer = allocateShmTarget(buffer.width(), buffer.height(), buffer.drmFormat());
            if (!slot->buffer) {
                node.slots.clear();
                node.slotWidth = 0;
                return;
            }
            node.slots.push_back(slot);
        }
        node.damage = std::make_unique<SlotDamage>(kSlots, Rect{0, 0, buffer.width(), buffer.height()});
        node.slotWidth = buffer.width();
        node.slotHeight = buffer.height();
        node.slotFormat = buffer.drmFormat();
    }
    size_t index = 0;
    std::shared_ptr<Slot> slot = freeSlot(node, index);
    Region damage = node.damage->takeForWrite(index, state.damage);
    int fence = slot->releaseFence;
    slot->releaseFence = -1;
    int acquire = -1;
    if (!copyShm(buffer, slot->buffer, damage, fence, &acquire)) return;
    slot->isBusy = true;
    auto* context = new ReleaseContext{queue_, nullptr};
    context->onRelease = [queue = queue_, slot](int releaseFence) {
        queue->post([slot, releaseFence] {
            if (slot->releaseFence >= 0) close(slot->releaseFence);
            slot->releaseFence = releaseFence;
            slot->isBusy = false;
        });
    };
    ASurfaceTransaction_setBufferWithRelease(t, node.content, slot->buffer, acquire, context, onBufferReleased);
}

void Presenter::setDmabuf(ASurfaceTransaction* t, Node& node, const NodeState& state) {
    Buffer* buffer = state.buffer;
    if (!buffer->sceneData) {
        AHardwareBuffer* imported = importDmabuf(*buffer, bufferIds_);
        if (!imported) return;
        buffer->sceneData = std::shared_ptr<void>(imported, [](void* b) {
            AHardwareBuffer_release(static_cast<AHardwareBuffer*>(b));
        });
    }
    auto* hardwareBuffer = static_cast<AHardwareBuffer*>(buffer->sceneData.get());
    buffer->lock();
    auto* context = new ReleaseContext{queue_, nullptr};
    context->onRelease = [queue = queue_, this, buffer](int releaseFence) {
        queue->post([this, buffer, releaseFence] { afterFence(releaseFence, [buffer] { buffer->unlock(); }); });
    };
    ASurfaceTransaction_setBufferWithRelease(t, node.content, hardwareBuffer, exportReadFence(*buffer), context,
                                             onBufferReleased);
}

void Presenter::placeNode(ASurfaceTransaction* t, Node& node, const NodeState& state, double density) {
    ASurfaceTransaction_setPosition(t, node.control, pixelsOf(state.x, density), pixelsOf(state.y, density));
    ASurfaceTransaction_setZOrder(t, node.control, state.parent ? state.z : kRootZ);
    ASurfaceTransaction_setVisibility(t, node.control,
                                      state.isVisible ? ASURFACE_TRANSACTION_VISIBILITY_SHOW
                                                      : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    // The buffer sits between the children below the surface (z < 0) and those above it.
    ASurfaceTransaction_setZOrder(t, node.content, 0);
    if (!state.buffer) return;
    Placement placement = placementOf(state.content, density);
    ARect crop = rectOf(placement.crop);
    ASurfaceTransaction_setCrop(t, node.content, crop);
    ASurfaceTransaction_setScale(t, node.content, float(placement.scaleX), float(placement.scaleY));
    auto info = findFormat(state.buffer->drmFormat());
    bool isOpaque = info && info->isOpaque;
    ASurfaceTransaction_setBufferTransparency(
        t, node.content, isOpaque ? ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE : ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
    // Set on every buffer: a surface that goes from video (YUV) back to RGB returns to unknown (sRGB).
    int32_t dataSpace = dataSpaceOf(state.buffer->drmFormat(), state.buffer->width(), state.buffer->height());
    ASurfaceTransaction_setBufferDataSpace(t, node.content, static_cast<ADataSpace>(dataSpace));
}

void Presenter::watchFrame(ASurfaceTransaction* t, uint64_t frameId) {
    auto* committed = new FrameContext{queue_, nullptr};
    committed->onStats = [queue = queue_, this, frameId](ASurfaceTransactionStats*) {
        uint32_t time = nowMs();
        queue->post([this, frameId, time] { server_->onFrameLatched(frameId, time); });
    };
    ASurfaceTransaction_setOnCommit(t, committed, onFrameStats);
    auto* completed = new FrameContext{queue_, nullptr};
    completed->onStats = [queue = queue_, this, frameId](ASurfaceTransactionStats* stats) {
        int fence = ASurfaceTransactionStats_getPresentFenceFd(stats);
        queue->post([this, frameId, fence] {
            if (fence < 0) {
                server_->onFrameDiscarded(frameId);
                return;
            }
            int watched = dup(fence);
            afterFence(watched, [this, frameId, fence] {
                uint64_t when = signalTimeOf(fence);
                close(fence);
                uint32_t refreshNs = uint32_t(1e12 / std::max(1, server_->config().refreshMilliHz));
                server_->onFramePresented(frameId, when, refreshNs, 0, kPresentedFlags);
            });
        });
    };
    ASurfaceTransaction_setOnComplete(t, completed, onFrameStats);
}

void Presenter::present(const WindowFrame& frame) {
    auto found = windows_.find(frame.window);
    if (found == windows_.end() || !found->second.root || !server_) return;
    WindowLayers& window = found->second;
    ASurfaceTransaction* t = ASurfaceTransaction_create();
    std::vector<ASurfaceControl*> released;
    // The window's own display sets the scale: its pixels per logical unit.
    double density = server_->densityOf(frame.window);
    for (NodeId id : frame.removed) removeNode(t, window, id, released);
    for (const NodeState& state : frame.nodes) {
        Node& node = nodeFor(window, state);
        if (state.hasNewBuffer && state.buffer) {
            if (state.buffer->kind() == Buffer::Kind::Shm) setShmBuffer(t, node, state);
            if (state.buffer->kind() == Buffer::Kind::Dmabuf) setDmabuf(t, node, state);
            setDamage(t, node.content, state.damage);
        }
        placeNode(t, node, state, density);
    }
    watchFrame(t, frame.frameId);
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    for (ASurfaceControl* control : released) ASurfaceControl_release(control);
}

}  // namespace pcwl
