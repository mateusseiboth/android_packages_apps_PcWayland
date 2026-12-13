#include "wl/server.h"

#include <wayland-server-protocol.h>
#include <wayland-server.h>

#include <signal.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <ctime>

#include "wl/activation.h"
#include "wl/dmabuf.h"
#include "wl/dnd.h"
#include "wl/outputs.h"
#include "wl/primary_selection.h"
#include "wl/seat.h"
#include "wl/selection.h"
#include "wl/surface.h"
#include "wl/tray.h"
#include "wl/xdg.h"

namespace pcwl {
namespace {

constexpr uint32_t kCompositorVersion = 6;
constexpr uint32_t kSubcompositorVersion = 1;
constexpr int kThrottleMs = 1000;

Server& serverOf(wl_resource* r) { return *static_cast<Server*>(wl_resource_get_user_data(r)); }

void compositorCreateSurface(wl_client* client, wl_resource* r, uint32_t id) {
    Surface::create(serverOf(r), client, uint32_t(wl_resource_get_version(r)), id);
}

void compositorCreateRegion(wl_client* client, wl_resource* r, uint32_t id) {
    createRegion(client, uint32_t(wl_resource_get_version(r)), id);
}

const struct wl_compositor_interface kCompositorImpl = {compositorCreateSurface, compositorCreateRegion};

void bindCompositor(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_compositor_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kCompositorImpl, data, nullptr);
}

void subcompositorDestroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void subcompositorGet(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surfaceResource,
                      wl_resource* parentResource) {
    Surface* surface = Surface::from(surfaceResource);
    Surface* parent = Surface::from(parentResource);
    if (surface == parent || surface->isAncestorOf(parent)) {
        wl_resource_post_error(r, WL_SUBCOMPOSITOR_ERROR_BAD_PARENT, "the parent is the surface or its child");
        return;
    }
    Subsurface::create(surface, parent, client, uint32_t(wl_resource_get_version(r)), id);
}

const struct wl_subcompositor_interface kSubcompositorImpl = {subcompositorDestroy, subcompositorGet};

void bindSubcompositor(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_subcompositor_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kSubcompositorImpl, data, nullptr);
}

}  // namespace

Server::Server(Scene& scene, ServerConfig config)
    : scene_(scene), config_(std::move(config)), display_(wl_display_create()),
      loop_(wl_display_get_event_loop(display_)) {
    wl_global_create(display_, &wl_compositor_interface, kCompositorVersion, this, bindCompositor);
    wl_global_create(display_, &wl_subcompositor_interface, kSubcompositorVersion, this, bindSubcompositor);
    wl_display_init_shm(display_);
    wl_display_add_shm_format(display_, WL_SHM_FORMAT_ABGR8888);
    wl_display_add_shm_format(display_, WL_SHM_FORMAT_XBGR8888);
    registerXdgShell(*this);
    registerDecorations(*this);
    outputs_ = std::make_unique<Outputs>(*this);
    seat_ = std::make_unique<Seat>(*this);
    dmabuf_ = std::make_unique<Dmabuf>(*this);
    activation_ = std::make_unique<Activation>(*this);
    tray_ = std::make_unique<Tray>(*this);
    primarySelection_ = std::make_unique<PrimarySelection>(*this);
    dnd_ = std::make_unique<Dnd>(*this);
    selection_ = std::make_unique<Selection>(*this);
    throttleTimer_ = wl_event_loop_add_timer(loop_, &Server::onThrottleTimer, this);
    wl_event_source_timer_update(throttleTimer_, kThrottleMs);
}

Server::~Server() {
    wl_display_destroy_clients(display_);
    if (throttleTimer_) wl_event_source_remove(throttleTimer_);
    frames_.clear();
    selection_.reset();
    dnd_.reset();
    primarySelection_.reset();
    tray_.reset();
    activation_.reset();
    dmabuf_.reset();
    seat_.reset();
    outputs_.reset();
    wl_display_destroy(display_);
}

int Server::addSocketFd(int listeningFd) { return wl_display_add_socket_fd(display_, listeningFd); }

void Server::dispatch(int timeoutMs) {
    wl_display_flush_clients(display_);
    wl_event_loop_dispatch(loop_, timeoutMs);
    wl_display_flush_clients(display_);
}

uint32_t Server::nowMs() const {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return uint32_t(uint64_t(now.tv_sec) * 1000 + uint64_t(now.tv_nsec) / 1000000);
}

// ---- windows ----

void Server::addWindow(Window* window) { windows_[window->id()] = window; }

void Server::removeWindow(Window* window) {
    windows_.erase(window->id());
    std::erase(presentQueue_, window->id());
}

Window* Server::findWindow(WindowId id) const {
    auto found = windows_.find(id);
    return found == windows_.end() ? nullptr : found->second;
}

void Server::onSurfaceCreated(Surface& surface) { surfaces_.push_back(&surface); }

void Server::onSurfaceCommitted(Surface& surface) {
    Window* window = surface.window();
    if (window && window->isPresentable()) schedulePresent(*window);
}

void Server::onSurfaceDestroyed(Surface& surface) {
    std::erase(surfaces_, &surface);
    outputs_->onSurfaceGone(surface);
    seat_->onSurfaceGone(surface);
    Window* window = surface.window();
    if (window && window->isPresentable()) schedulePresent(*window);
}

void Server::schedulePresent(Window& window) {
    if (std::find(presentQueue_.begin(), presentQueue_.end(), window.id()) != presentQueue_.end()) return;
    if (presentQueue_.empty()) wl_event_loop_add_idle(loop_, &Server::presentIdle, this);
    presentQueue_.push_back(window.id());
}

void Server::presentIdle(void* data) {
    auto* server = static_cast<Server*>(data);
    std::vector<WindowId> queue;
    queue.swap(server->presentQueue_);
    for (WindowId id : queue) {
        Window* window = server->findWindow(id);
        if (window && window->isPresentable()) server->presentNow(*window);
    }
}

void Server::presentNow(Window& window) {
    WindowFrame frame;
    frame.window = window.id();
    frame.frameId = ++lastFrameId_;
    std::vector<NodeId> shown;
    std::vector<Surface*> copiedShm;
    for (const TreeEntry& e : window.tree()) {
        NodeState node;
        node.id = e.surface->id();
        node.parent = e.parent;
        node.x = e.x;
        node.y = e.y;
        node.z = e.z;
        node.isVisible = e.isVisible;
        node.buffer = e.surface->hasContent() ? e.surface->buffer() : nullptr;
        node.hasNewBuffer = e.surface->takeNewBuffer() && node.buffer;
        node.content = e.surface->content();
        Region damage = e.surface->takeDamage();
        if (node.hasNewBuffer) node.damage = damage;
        node.opaque = e.surface->opaqueRegion();
        if (node.hasNewBuffer && node.buffer->kind() == Buffer::Kind::Shm) copiedShm.push_back(e.surface);
        shown.push_back(node.id);
        frame.nodes.push_back(std::move(node));
    }
    for (NodeId old : window.shownNodes) {
        if (std::find(shown.begin(), shown.end(), old) == shown.end()) frame.removed.push_back(old);
    }
    window.shownNodes = shown;
    auto pending = std::make_unique<PendingFrame>();
    pending->window = window.id();
    collectFrameResources(window, *pending);
    scene_.present(frame);
    // The presenter copies shm pixels during present(): the client may reuse those buffers now.
    for (Surface* surface : copiedShm) surface->markBufferCopied();
    if (!pending->callbacks.isEmpty() || !pending->feedbacks.isEmpty()) frames_[frame.frameId] = std::move(pending);
}

void Server::collectFrameResources(Window& window, PendingFrame& frame) {
    for (const TreeEntry& e : window.tree()) {
        e.surface->moveFrameCallbacksTo(frame.callbacks);
        e.surface->moveFeedbacksTo(frame.feedbacks);
    }
}

void Server::onFrameLatched(uint64_t frameId, uint32_t timeMs) {
    auto found = frames_.find(frameId);
    if (found == frames_.end()) return;
    found->second->callbacks.consume([timeMs](wl_resource* r) { wl_callback_send_done(r, timeMs); });
    found->second->isLatched = true;
    releaseFinishedFrame(frameId);
}

void Server::onFramePresented(uint64_t frameId, uint64_t presentNs, uint32_t refreshNs, uint64_t sequence,
                              uint32_t flags) {
    auto found = frames_.find(frameId);
    if (found == frames_.end()) return;
    // The window's own display sets the refresh period (the presenter only knows the primary one).
    Window* window = findWindow(found->second->window);
    DisplayId display = window ? window->displayId : kPrimaryDisplay;
    uint32_t period = uint32_t(1e12 / std::max(1, outputs_->displayOf(display).refreshMilliHz));
    outputs_->sendPresented(found->second->feedbacks, display, presentNs, period ? period : refreshNs, sequence, flags);
    releaseFinishedFrame(frameId);
}

void Server::onFrameDiscarded(uint64_t frameId) {
    auto found = frames_.find(frameId);
    if (found == frames_.end()) return;
    outputs_->sendDiscarded(found->second->feedbacks);
    uint32_t now = nowMs();
    found->second->callbacks.consume([now](wl_resource* r) { wl_callback_send_done(r, now); });
    releaseFinishedFrame(frameId);
}

void Server::releaseFinishedFrame(uint64_t frameId) {
    auto found = frames_.find(frameId);
    if (found->second->callbacks.isEmpty() && found->second->feedbacks.isEmpty()) frames_.erase(found);
}

int Server::onThrottleTimer(void* data) {
    auto* server = static_cast<Server*>(data);
    server->fireThrottledCallbacks();
    wl_event_source_timer_update(server->throttleTimer_, kThrottleMs);
    return 0;
}

// Surfaces nobody sees (a window not on screen, a surface without a role) still get their frame
// callbacks, once a second, so clients keep running without drawing at full speed.
void Server::fireThrottledCallbacks() {
    uint32_t now = nowMs();
    for (Surface* surface : surfaces_) {
        Window* window = surface->window();
        if (window && window->isPresentable()) continue;
        if (!surface->hasFrameCallbacks()) continue;
        ResourceList callbacks;
        surface->moveFrameCallbacksTo(callbacks);
        callbacks.consume([now](wl_resource* r) { wl_callback_send_done(r, now); });
    }
}

// ---- from Android ----

void Server::attachWindow(WindowId id, int32_t widthPx, int32_t heightPx) {
    Window* window = findWindow(id);
    if (!window) return;
    window->isAttached = true;
    window->widthPx = widthPx;
    window->heightPx = heightPx;
    window->shownNodes.clear();
    window->sizedClientPx = {};
    window->sizedFramePx = {};
    if (Surface* surface = window->surface()) outputs_->enterSurface(*surface);
    window->toplevel().xdg()->scheduleConfigure();
    if (window->isPresentable()) schedulePresent(*window);
}

void Server::resizeWindow(WindowId id, int32_t widthPx, int32_t heightPx) {
    Window* window = findWindow(id);
    if (!window) return;
    window->widthPx = widthPx;
    window->heightPx = heightPx;
    window->toplevel().xdg()->scheduleConfigure();
}

void Server::detachWindow(WindowId id) {
    Window* window = findWindow(id);
    if (!window) return;
    window->isAttached = false;
    seat_->pointerLeave(id);
}

void Server::setWindowFocus(WindowId id, bool isFocused) {
    Window* window = findWindow(id);
    if (!window) return;
    window->isFocused = isFocused;
    seat_->setKeyboardFocus(id, isFocused);
    window->toplevel().xdg()->scheduleConfigure();
}

void Server::setWindowStates(WindowId id, bool isMaximized, bool isFullscreen, bool isSuspended) {
    Window* window = findWindow(id);
    if (!window) return;
    window->isMaximized = isMaximized;
    window->isFullscreen = isFullscreen;
    window->isSuspended = isSuspended;
    window->toplevel().xdg()->scheduleConfigure();
}

void Server::closeWindow(WindowId id) {
    Window* window = findWindow(id);
    if (window) window->toplevel().sendClose();
}

namespace {

// /proc/<pid>/comm of xwayland-satellite (the kernel keeps 15 characters). A process whose name cannot be
// read (a container's /proc is hidden from this uid) counts as the X11 bridge: not killing is the safe side.
bool isX11Bridge(pid_t pid) {
    std::ifstream comm("/proc/" + std::to_string(pid) + "/comm");
    std::string name;
    if (!std::getline(comm, name)) return true;
    return name.rfind("xwayland-satell", 0) == 0;
}

}  // namespace

void Server::forceCloseWindow(WindowId id) {
    Window* window = findWindow(id);
    if (!window) return;
    wl_client* client = wl_resource_get_client(window->toplevel().resource());
    pid_t pid = 0;
    uid_t uid = 0;
    gid_t gid = 0;
    wl_client_get_credentials(client, &pid, &uid, &gid);
    if (pid <= 0 || isX11Bridge(pid)) {
        window->toplevel().onUnmapped();
        return;
    }
    kill(pid, SIGKILL);
    wl_client_destroy(client);
}

void Server::setDensity(double density) {
    config_.density = density;
    DisplayInfo primary = outputs_->displayOf(kPrimaryDisplay);
    primary.density = density;
    setDisplay(primary);
}

// Windows on the display hear its new scale and get a size in the new logical coordinates.
void Server::setDisplay(const DisplayInfo& info) {
    if (info.id == kPrimaryDisplay) {
        config_.density = info.density;
        config_.displayWidthPx = info.widthPx;
        config_.displayHeightPx = info.heightPx;
        config_.refreshMilliHz = info.refreshMilliHz;
    }
    outputs_->setDisplay(info);
    for (auto& [id, window] : windows_) {
        if (window->displayId == info.id) window->toplevel().xdg()->scheduleConfigure();
    }
}

void Server::removeDisplay(DisplayId id) { outputs_->removeDisplay(id); }

void Server::moveWindowsToPrimary(DisplayId from) {
    for (auto& [id, window] : windows_) {
        if (window->displayId != from) continue;
        window->displayId = kPrimaryDisplay;
        window->toplevel().xdg()->scheduleConfigure();
    }
}

// The window moved to another display: its surface enters that display's outputs, with its scale, and the
// client gets a size in the logical coordinates of the new one.
void Server::setWindowDisplay(WindowId id, DisplayId display) {
    Window* window = findWindow(id);
    if (!window || window->displayId == display) return;
    window->displayId = display;
    if (Surface* surface = window->surface()) outputs_->enterSurface(*surface);
    window->toplevel().xdg()->scheduleConfigure();
}

void Server::setWindowContainer(WindowId id, std::string container) {
    if (Window* window = findWindow(id)) window->container = std::move(container);
}

void Server::setKeyGrabs(const std::string& container, KeyGrabs grabs) {
    if (grabs.isEmpty()) return (void)keyGrabs_.erase(container);
    keyGrabs_[container] = std::move(grabs);
}

const KeyGrabs* Server::keyGrabsOf(const std::string& container) const {
    auto found = keyGrabs_.find(container);
    return found != keyGrabs_.end() ? &found->second : nullptr;
}

const DisplayInfo& Server::displayOf(const Window& window) const { return outputs_->displayOf(window.displayId); }

double Server::densityOf(WindowId id) const {
    auto found = windows_.find(id);
    return found != windows_.end() ? displayOf(*found->second).density : outputs_->displayOf(kPrimaryDisplay).density;
}

void Server::setKeymap(const std::vector<KeyLevels>& keys) { seat_->setKeymap(buildKeymapText(keys)); }

}  // namespace pcwl
