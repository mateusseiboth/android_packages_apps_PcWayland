#include "wl/xdg.h"

#include <wayland-server-protocol.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <utility>

#include "wl/idle_inhibit.h"
#include "wl/input_method.h"
#include "wl/outputs.h"
#include "wl/seat.h"
#include "wl/server.h"
#include "wl/text_input.h"
#include "xdg-decoration-unstable-v1-server-protocol.h"
#include "xdg-shell-server-protocol.h"

namespace pcwl {

// Android builds C++ without RTTI: the role name tells which role object a surface holds.
static XdgSurface* asXdgSurface(Surface* s) {
    const std::string& name = s->roleName();
    if (!s->role() || (name != "xdg_toplevel" && name != "xdg_popup")) return nullptr;
    return static_cast<XdgSurface*>(s->role());
}

namespace {

constexpr uint32_t kWmBaseVersion = 6;
constexpr uint32_t kDecorationVersion = 1;
constexpr int32_t kPopupZ = 1000;
constexpr int32_t kInputPopupZ = 1100;  // above every xdg popup

// ---- xdg_positioner ----

Positioner* positionerOf(wl_resource* r) { return static_cast<Positioner*>(wl_resource_get_user_data(r)); }

void positionerDestroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void positionerSize(wl_client*, wl_resource* r, int32_t w, int32_t h) {
    if (w <= 0 || h <= 0) {
        wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "size must be positive");
        return;
    }
    positionerOf(r)->width = w;
    positionerOf(r)->height = h;
}

void positionerAnchorRect(wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (w < 0 || h < 0) {
        wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "negative anchor rect");
        return;
    }
    positionerOf(r)->anchorRect = {x, y, std::max(w, 1), std::max(h, 1)};
}

void positionerAnchor(wl_client*, wl_resource* r, uint32_t anchor) {
    positionerOf(r)->anchor = Edge(anchor);
}

void positionerGravity(wl_client*, wl_resource* r, uint32_t gravity) {
    positionerOf(r)->gravity = Edge(gravity);
}

void positionerAdjustment(wl_client*, wl_resource* r, uint32_t adjustment) {
    positionerOf(r)->adjustment = adjustment;
}

void positionerOffset(wl_client*, wl_resource* r, int32_t x, int32_t y) {
    positionerOf(r)->offsetX = x;
    positionerOf(r)->offsetY = y;
}

void positionerReactive(wl_client*, wl_resource* r) { positionerOf(r)->reactive = true; }

void positionerParentSize(wl_client*, wl_resource*, int32_t, int32_t) {}

void positionerParentConfigure(wl_client*, wl_resource*, uint32_t) {}

const struct xdg_positioner_interface kPositionerImpl = {
    positionerDestroy, positionerSize,     positionerAnchorRect, positionerAnchor,
    positionerGravity, positionerAdjustment, positionerOffset,   positionerReactive,
    positionerParentSize, positionerParentConfigure,
};

void deletePositioner(wl_resource* r) { delete positionerOf(r); }

// ---- xdg_wm_base ----

Server& serverOf(wl_resource* r) { return *static_cast<Server*>(wl_resource_get_user_data(r)); }

void wmDestroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void wmCreatePositioner(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &xdg_positioner_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kPositionerImpl, new Positioner(), deletePositioner);
}

void wmGetXdgSurface(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surfaceResource) {
    Surface* surface = Surface::from(surfaceResource);
    if (surface->role() || surface->hasContent()) {
        wl_resource_post_error(r, XDG_WM_BASE_ERROR_INVALID_SURFACE_STATE,
                               "the surface has a role or a buffer");
        return;
    }
    XdgSurface::create(serverOf(r), surface, client, uint32_t(wl_resource_get_version(r)), id, r);
}

void wmPong(wl_client* client, wl_resource* r, uint32_t serial) { serverOf(r).seat().textInput().onPong(client, serial); }

const struct xdg_wm_base_interface kWmBaseImpl = {wmDestroy, wmCreatePositioner, wmGetXdgSurface, wmPong};

void bindWmBase(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &xdg_wm_base_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kWmBaseImpl, data, nullptr);
}

}  // namespace

// ---- Window ----

Window::Window(Server& server, XdgToplevel& toplevel)
    : server_(server), toplevel_(toplevel), id_(server.nextWindowId()) {
    server_.addWindow(this);
}

Window::~Window() {
    if (hasAnnounced) server_.scene().onWindowUnmapped(id_);
    server_.removeWindow(this);
}

Surface* Window::surface() const { return toplevel_.xdg() ? toplevel_.xdg()->surface() : nullptr; }

bool Window::isMapped() const { return toplevel_.xdg() && toplevel_.xdg()->isMapped(); }

WindowInfo Window::info() const {
    WindowInfo info;
    info.title = toplevel_.title();
    info.appId = toplevel_.appId();
    XdgToplevel* parent = toplevel_.parent();
    info.parent = parent && parent->window() ? parent->window()->id() : 0;
    Rect geometry = toplevel_.xdg() ? toplevel_.xdg()->geometry() : Rect{};
    info.size = {geometry.w, geometry.h};
    info.minSize = toplevel_.minSize();
    info.maxSize = toplevel_.maxSize();
    info.isSelfDecorated = isSelfDecorated;
    return info;
}

Size Window::logicalSize() const {
    if (isAttached) return logicalSizeOf(widthPx, heightPx, server_.densityOf(*this));
    Rect geometry = toplevel_.xdg() ? toplevel_.xdg()->geometry() : Rect{};
    return {geometry.w, geometry.h};
}

namespace {

struct TreeBuilder {
    std::vector<TreeEntry>& entries;
    const InputMethod& inputMethod;
    Size windowSize;

    void add(Surface* s, NodeId parent, int32_t x, int32_t y, int32_t windowX, int32_t windowY,
             int32_t z, bool isVisible, XdgPopup* popup) {
        entries.push_back({s, parent, x, y, windowX, windowY, z, isVisible && s->hasAttachedBuffer(), popup});
        bool childrenVisible = entries.back().isVisible;
        const auto& stack = s->stack();
        auto self = std::find(stack.begin(), stack.end(), nullptr);
        int32_t selfIndex = int32_t(self - stack.begin());
        for (int32_t i = 0; i < int32_t(stack.size()); i++) {
            Subsurface* child = stack[size_t(i)];
            if (!child || !child->surface()) continue;
            add(child->surface(), s->id(), child->x(), child->y(), windowX + child->x(),
                windowY + child->y(), i - selfIndex, childrenVisible, nullptr);
        }
        addPopups(s, windowX, windowY, childrenVisible);
        addInputPopups(*s, windowX, windowY, childrenVisible);
    }

    // The candidate window of an input method: above the xdg popups, next to the text cursor of [s].
    void addInputPopups(Surface& s, int32_t windowX, int32_t windowY, bool isVisible) {
        int32_t z = kInputPopupZ;
        for (const InputPopupPlacement& placed : inputMethod.placePopups(s, windowSize, windowX, windowY)) {
            add(placed.surface, s.id(), placed.x, placed.y, windowX + placed.x, windowY + placed.y, z++,
                isVisible && placed.isVisible, nullptr);
        }
    }

    void addPopups(Surface* s, int32_t windowX, int32_t windowY, bool isVisible) {
        XdgSurface* xdg = asXdgSurface(s);
        if (!xdg) return;
        Rect geometry = xdg->geometry();
        int32_t z = kPopupZ;
        for (XdgPopup* popup : xdg->popups()) {
            Surface* child = popup->xdg() ? popup->xdg()->surface() : nullptr;
            if (!child) continue;
            Rect childGeometry = popup->xdg()->geometry();
            int32_t x = geometry.x + popup->placement().x - childGeometry.x;
            int32_t y = geometry.y + popup->placement().y - childGeometry.y;
            add(child, s->id(), x, y, windowX + x, windowY + y, z++, isVisible && popup->isMapped(),
                popup);
        }
    }
};

}  // namespace

std::vector<TreeEntry> Window::tree() const {
    std::vector<TreeEntry> entries;
    Surface* root = surface();
    if (!root) return entries;
    Rect geometry = toplevel_.xdg()->geometry();
    TreeBuilder{entries, server_.seat().inputMethod(), logicalSize()}.add(root, 0, -geometry.x, -geometry.y, -geometry.x, -geometry.y, 0,
                             isMapped(), nullptr);
    return entries;
}

void offsetOfGeometry(const XdgSurface* xdg, int32_t& x, int32_t& y) {
    x = 0;
    y = 0;
    for (const XdgSurface* s = xdg; s && s->popup(); s = s->popup()->parent()) {
        x += s->popup()->placement().x;
        y += s->popup()->placement().y;
    }
}

// ---- xdg_surface ----

struct XdgSurfaceRequests {
    static XdgSurface* self(wl_resource* r) { return XdgSurface::from(r); }

    static void destroy(wl_client*, wl_resource* r) {
        XdgSurface* xdg = self(r);
        if (xdg && (xdg->toplevel_ || xdg->popup_)) {
            wl_resource_post_error(r, XDG_SURFACE_ERROR_DEFUNCT_ROLE_OBJECT,
                                   "destroy the role object first");
            return;
        }
        wl_resource_destroy(r);
    }

    static bool canTakeRole(XdgSurface* xdg, wl_resource* r) {
        if (!xdg || !xdg->surface_) return false;
        if (xdg->toplevel_ || xdg->popup_) {
            wl_resource_post_error(r, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "role already set");
            return false;
        }
        return true;
    }

    static void getToplevel(wl_client* client, wl_resource* r, uint32_t id) {
        XdgSurface* xdg = self(r);
        if (!canTakeRole(xdg, r)) return;
        if (!xdg->surface_->assignRole("xdg_toplevel", xdg, r, XDG_WM_BASE_ERROR_ROLE)) return;
        XdgToplevel::create(xdg, client, uint32_t(wl_resource_get_version(r)), id);
    }

    static void getPopup(wl_client* client, wl_resource* r, uint32_t id, wl_resource* parentResource,
                         wl_resource* positionerResource) {
        XdgSurface* xdg = self(r);
        if (!canTakeRole(xdg, r)) return;
        Positioner* positioner = positionerOf(positionerResource);
        if (!positioner->isComplete()) {
            wl_resource_post_error(r, XDG_WM_BASE_ERROR_INVALID_POSITIONER, "incomplete positioner");
            return;
        }
        XdgSurface* parent = parentResource ? XdgSurface::from(parentResource) : nullptr;
        if (!xdg->surface_->assignRole("xdg_popup", xdg, r, XDG_WM_BASE_ERROR_ROLE)) return;
        XdgPopup::create(xdg, parent, *positioner, client, uint32_t(wl_resource_get_version(r)), id);
    }

    static void setWindowGeometry(wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t w,
                                  int32_t h) {
        if (w <= 0 || h <= 0) {
            wl_resource_post_error(r, XDG_SURFACE_ERROR_INVALID_SIZE, "geometry must be positive");
            return;
        }
        if (self(r)) self(r)->pendingGeometry_ = Rect{x, y, w, h};
    }

    static void ackConfigure(wl_client*, wl_resource* r, uint32_t serial) {
        XdgSurface* xdg = self(r);
        if (!xdg) return;
        if (xdg->life_.onAck(serial) != XdgError::None) {
            wl_resource_post_error(r, XDG_SURFACE_ERROR_INVALID_SERIAL, "unknown serial %u", serial);
        }
    }
};

namespace {

const struct xdg_surface_interface kXdgSurfaceImpl = {
    XdgSurfaceRequests::destroy,           XdgSurfaceRequests::getToplevel,
    XdgSurfaceRequests::getPopup,          XdgSurfaceRequests::setWindowGeometry,
    XdgSurfaceRequests::ackConfigure,
};

}  // namespace

XdgSurface::XdgSurface(Server& server, Surface* surface, wl_resource* resource)
    : server_(server), surface_(surface), resource_(resource) {}

void XdgSurface::create(Server& server, Surface* surface, wl_client* client, uint32_t version,
                        uint32_t id, wl_resource*) {
    wl_resource* resource = wl_resource_create(client, &xdg_surface_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* xdg = new XdgSurface(server, surface, resource);
    wl_resource_set_implementation(resource, &kXdgSurfaceImpl, xdg, &XdgSurface::onResourceDestroyed);
}

XdgSurface* XdgSurface::from(wl_resource* resource) {
    if (!resource || !wl_resource_instance_of(resource, &xdg_surface_interface, &kXdgSurfaceImpl)) {
        return nullptr;
    }
    return static_cast<XdgSurface*>(wl_resource_get_user_data(resource));
}

void XdgSurface::onResourceDestroyed(wl_resource* resource) {
    XdgSurface* xdg = from(resource);
    if (xdg->configureSource_) wl_event_source_remove(xdg->configureSource_);
    for (XdgPopup* popup : std::vector<XdgPopup*>(xdg->popups_)) popup->onParentGone();
    if (xdg->toplevel_) xdg->toplevel_->onXdgSurfaceDestroyed();
    if (xdg->popup_) xdg->popup_->onXdgSurfaceDestroyed();
    if (xdg->surface_) xdg->surface_->clearRole(xdg);
    delete xdg;
}

void XdgSurface::onSurfaceDestroyed() { surface_ = nullptr; }

Rect XdgSurface::geometry() const {
    if (geometry_) return *geometry_;
    Size size = surface_ ? surface_->size() : Size{};
    return {0, 0, size.width, size.height};
}

Window* XdgSurface::windowOf() {
    if (toplevel_) return toplevel_->window();
    if (popup_ && popup_->parent()) return popup_->parent()->windowOf();
    return nullptr;
}

void XdgSurface::onCommit(Surface& surface) {
    if (pendingGeometry_) geometry_ = pendingGeometry_;
    pendingGeometry_.reset();
    // Attached, not alive: xwayland-satellite destroys committed buffers when an X11 window resizes.
    CommitResult result = life_.onCommit(surface.hasAttachedBuffer());
    if (result.error == XdgError::UnconfiguredBuffer) {
        wl_resource_post_error(resource_, XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER,
                               "a buffer before the first configure was acknowledged");
        return;
    }
    using Handler = void (*)(XdgSurface&);
    static const std::map<CommitAction, Handler> kHandlers = {
        {CommitAction::None, [](XdgSurface&) {}},
        {CommitAction::SendConfigure,
         [](XdgSurface& s) {
             if (s.popup_) s.popup_->place();
             s.scheduleConfigure();
         }},
        {CommitAction::Map,
         [](XdgSurface& s) {
             if (s.toplevel_) s.toplevel_->onMapped();
             if (s.surface_) s.server_.outputs().enterSurface(*s.surface_);
         }},
        {CommitAction::Unmap,
         [](XdgSurface& s) {
             if (s.toplevel_) s.toplevel_->onUnmapped();
             if (s.popup_) s.server_.seat().onPopupUnmapped(*s.popup_);
         }},
    };
    if (toplevel_) toplevel_->applyIcon();
    kHandlers.at(result.action)(*this);
    if (toplevel_) toplevel_->reportSize();
}

void XdgSurface::scheduleConfigure() {
    if (configureSource_ || !life_.isInitialCommitDone()) return;
    configureSource_ = wl_event_loop_add_idle(server_.loop(), &XdgSurface::configureIdle, this);
}

void XdgSurface::configureIdle(void* data) {
    auto* xdg = static_cast<XdgSurface*>(data);
    xdg->configureSource_ = nullptr;
    xdg->sendConfigure();
}

void XdgSurface::sendConfigure() {
    Configure configure;
    if (toplevel_) {
        configure = toplevel_->desiredConfigure();
        toplevel_->sendConfigureEvent(configure);
    }
    if (popup_) popup_->sendConfigureEvent();
    uint32_t serial = server_.nextSerial();
    xdg_surface_send_configure(resource_, serial);
    life_.onConfigureSent(serial, configure);
}

// ---- xdg_toplevel ----

// One side, or two that meet in a corner.
static bool isResizeEdge(uint32_t edges) {
    constexpr uint32_t kEdges[] = {
        XDG_TOPLEVEL_RESIZE_EDGE_TOP,       XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM,
        XDG_TOPLEVEL_RESIZE_EDGE_LEFT,      XDG_TOPLEVEL_RESIZE_EDGE_RIGHT,
        XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT,  XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT,
        XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT, XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT,
    };
    return std::find(std::begin(kEdges), std::end(kEdges), edges) != std::end(kEdges);
}

struct ToplevelRequests {
    static XdgToplevel* self(wl_resource* r) { return XdgToplevel::from(r); }
    static void destroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

    static void setParent(wl_client*, wl_resource* r, wl_resource* parentResource) {
        XdgToplevel* t = self(r);
        if (!t) return;
        XdgToplevel* parent = parentResource ? XdgToplevel::from(parentResource) : nullptr;
        if (!t->setParentToplevel(parent)) {
            wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_PARENT, "the parent is the toplevel or its child");
        }
    }

    static void setTitle(wl_client*, wl_resource* r, const char* title) {
        if (!self(r)) return;
        self(r)->title_ = title;
        self(r)->notifyChanged();
    }

    static void setAppId(wl_client*, wl_resource* r, const char* appId) {
        if (!self(r)) return;
        self(r)->appId_ = appId;
        self(r)->notifyChanged();
    }

    static void showWindowMenu(wl_client*, wl_resource*, wl_resource*, uint32_t, int32_t, int32_t) {}
    static void drag(wl_resource* r, uint32_t edges) {
        XdgToplevel* t = self(r);
        if (!t || !t->window_ || !t->window_->hasAnnounced) return;
        t->xdg_->server().scene().onWindowDrag(t->window_->id(), edges);
    }

    static void move(wl_client*, wl_resource* r, wl_resource*, uint32_t) { drag(r, XDG_TOPLEVEL_RESIZE_EDGE_NONE); }
    static void resize(wl_client*, wl_resource* r, wl_resource*, uint32_t, uint32_t edges) {
        if (!isResizeEdge(edges)) {
            wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_RESIZE_EDGE, "invalid resize edge %u", edges);
            return;
        }
        drag(r, edges);
    }

    static void setMaxSize(wl_client*, wl_resource* r, int32_t w, int32_t h) {
        if (self(r)) self(r)->maxSize_ = {w, h};
    }

    static void setMinSize(wl_client*, wl_resource* r, int32_t w, int32_t h) {
        if (self(r)) self(r)->minSize_ = {w, h};
    }

    static void request(wl_resource* r, WindowRequest request) {
        XdgToplevel* t = self(r);
        if (!t || !t->window_ || !t->window_->hasAnnounced) return;
        t->xdg_->server().scene().onWindowRequest(t->window_->id(), request);
    }

    static void setMaximized(wl_client*, wl_resource* r) { request(r, WindowRequest::Maximize); }
    static void unsetMaximized(wl_client*, wl_resource* r) { request(r, WindowRequest::ExitMaximize); }
    static void setFullscreen(wl_client*, wl_resource* r, wl_resource* output) {
        remember(r, true, output);
        requestDisplay(r);
        request(r, WindowRequest::Fullscreen);
    }
    static void unsetFullscreen(wl_client*, wl_resource* r) {
        remember(r, false, nullptr);
        request(r, WindowRequest::ExitFullscreen);
    }

    // Kept for a window the scene does not know yet: onMapped replays it.
    static void remember(wl_resource* r, bool wantsFullscreen, wl_resource* output) {
        XdgToplevel* t = self(r);
        if (!t || !t->window_) return;
        t->window_->wantsFullscreen = wantsFullscreen;
        t->window_->fullscreenDisplay =
            output ? t->xdg_->server().outputs().findDisplayOfOutput(output) : std::nullopt;
    }

    // The output set_fullscreen named, when it is not the display the window is on: the window goes there first.
    static void requestDisplay(wl_resource* r) {
        XdgToplevel* t = self(r);
        if (!t || !t->window_ || !t->window_->hasAnnounced) return;
        const std::optional<DisplayId>& display = t->window_->fullscreenDisplay;
        if (display) t->xdg_->server().scene().onWindowDisplayRequest(t->window_->id(), *display);
    }
    static void setMinimized(wl_client*, wl_resource* r) { request(r, WindowRequest::Minimize); }
};

namespace {

const struct xdg_toplevel_interface kToplevelImpl = {
    ToplevelRequests::destroy,        ToplevelRequests::setParent,
    ToplevelRequests::setTitle,       ToplevelRequests::setAppId,
    ToplevelRequests::showWindowMenu, ToplevelRequests::move,
    ToplevelRequests::resize,         ToplevelRequests::setMaxSize,
    ToplevelRequests::setMinSize,     ToplevelRequests::setMaximized,
    ToplevelRequests::unsetMaximized, ToplevelRequests::setFullscreen,
    ToplevelRequests::unsetFullscreen, ToplevelRequests::setMinimized,
};

// xdg_toplevel.wm_capabilities: fullscreen, maximize and minimize reach Android.
constexpr uint32_t kCapabilities[] = {XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN,
                                      XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE,
                                      XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE};

}  // namespace

void XdgToplevel::create(XdgSurface* xdg, wl_client* client, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &xdg_toplevel_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* toplevel = new XdgToplevel();
    toplevel->xdg_ = xdg;
    toplevel->resource_ = resource;
    wl_resource_set_implementation(resource, &kToplevelImpl, toplevel, &XdgToplevel::onResourceDestroyed);
    xdg->setToplevel(toplevel);
    toplevel->window_ = std::make_unique<Window>(xdg->server(), *toplevel);
    if (version >= XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION) {
        wl_array caps;
        wl_array_init(&caps);
        for (uint32_t cap : kCapabilities) {
            *static_cast<uint32_t*>(wl_array_add(&caps, sizeof cap)) = cap;
        }
        xdg_toplevel_send_wm_capabilities(resource, &caps);
        wl_array_release(&caps);
    }
}

XdgToplevel* XdgToplevel::from(wl_resource* resource) {
    if (!resource || !wl_resource_instance_of(resource, &xdg_toplevel_interface, &kToplevelImpl)) {
        return nullptr;
    }
    return static_cast<XdgToplevel*>(wl_resource_get_user_data(resource));
}

void XdgToplevel::onResourceDestroyed(wl_resource* resource) {
    XdgToplevel* toplevel = from(resource);
    if (toplevel->parent_) wl_list_remove(&toplevel->parentDestroyed_.link);
    if (toplevel->dialog_) wl_resource_set_user_data(toplevel->dialog_, nullptr);
    if (toplevel->decoration_) wl_resource_set_user_data(toplevel->decoration_, nullptr);
    if (toplevel->xdg_) {
        Surface* surface = toplevel->xdg_->surface();
        if (surface) toplevel->xdg_->server().seat().onSurfaceGone(*surface);
        toplevel->xdg_->setToplevel(nullptr);
    }
    delete toplevel;
}

void XdgToplevel::onXdgSurfaceDestroyed() {
    xdg_ = nullptr;
    window_.reset();
}

Configure XdgToplevel::desiredConfigure() const {
    Configure c;
    const Window& w = *window_;
    // Detached (no Activity yet, or stopped): keep the size the client last agreed to.
    const Configure& acked = xdg_->life().acked();
    Size size = w.isAttached ? w.logicalSize() : Size{acked.width, acked.height};
    c.width = size.width;
    c.height = size.height;
    const std::pair<bool, ToplevelState> flags[] = {
        {w.isFocused, ToplevelState::Activated},
        {w.isMaximized, ToplevelState::Maximized},
        {w.isFullscreen, ToplevelState::Fullscreen},
        {w.isSuspended && wl_resource_get_version(resource_) >= XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION,
         ToplevelState::Suspended},
    };
    for (const auto& [isOn, state] : flags) {
        if (isOn) c.states.push_back(state);
    }
    return c;
}

void XdgToplevel::sendConfigureEvent(const Configure& configure) {
    if (wl_resource_get_version(resource_) >= XDG_TOPLEVEL_CONFIGURE_BOUNDS_SINCE_VERSION) {
        // The work area of the display the window is on (the primary one before it has a window): a client
        // that picks its own size (Chromium, GTK) keeps every edge off the status bar and the taskbar.
        Server& server = xdg_->server();
        const DisplayInfo& display = window() ? server.displayOf(*window()) : server.outputs().displayOf(kPrimaryDisplay);
        int32_t workWidth = display.workWidthPx > 0 ? display.workWidthPx : display.widthPx;
        int32_t workHeight = display.workHeightPx > 0 ? display.workHeightPx : display.heightPx;
        Size bounds = logicalSizeOf(workWidth, workHeight, display.density);
        xdg_toplevel_send_configure_bounds(resource_, bounds.width, bounds.height);
    }
    wl_array states;
    wl_array_init(&states);
    for (ToplevelState state : configure.states) {
        *static_cast<uint32_t*>(wl_array_add(&states, sizeof(uint32_t))) = uint32_t(state);
    }
    xdg_toplevel_send_configure(resource_, configure.width, configure.height, &states);
    wl_array_release(&states);
}

bool XdgToplevel::isSelfDecorated() const {
    if (window_ && window_->hasAnnounced) return window_->isSelfDecorated;
    if (xdg_ && xdg_->server().isAlwaysServerSide()) return false;
    return !decoration_ || wantsClientSide_;
}

void XdgToplevel::onMapped() {
    if (!window_ || window_->hasAnnounced) return;
    window_->isSelfDecorated = isSelfDecorated();
    window_->hasAnnounced = true;
    xdg_->server().scene().onWindowMapped(window_->id(), window_->info());
    if (!icon_.isEmpty()) xdg_->server().scene().onWindowIcon(window_->id(), icon_);
    if (!window_->wantsFullscreen) return;
    if (window_->fullscreenDisplay) xdg_->server().scene().onWindowDisplayRequest(window_->id(), *window_->fullscreenDisplay);
    xdg_->server().scene().onWindowRequest(window_->id(), WindowRequest::Fullscreen);
}

void XdgToplevel::onUnmapped() {
    if (!window_) return;
    if (Surface* s = xdg_->surface()) xdg_->server().seat().onSurfaceGone(*s);
    if (!window_->hasAnnounced) return;
    window_->hasAnnounced = false;
    window_->isAttached = false;
    xdg_->server().scene().onWindowUnmapped(window_->id());
    xdg_->server().idleInhibit().onWindowGone(window_->id());
}

// Only once the client has acked the newest configure and that one carried the window's current size:
// before that, a smaller buffer is a client still catching up (an Android resize in progress), not its
// choice. Detached windows are left alone (no Activity to resize).
void XdgToplevel::reportSize() {
    Window* w = window_.get();
    if (!w || !w->hasAnnounced || !w->isAttached || !xdg_->isMapped()) return;
    const XdgLifecycle& life = xdg_->life();
    const Configure& acked = life.acked();
    Size frame = w->logicalSize();
    bool isSettled = life.hasAcked() && acked == life.lastSent() && Size{acked.width, acked.height} == frame;
    if (!isSettled) return;
    Rect geometry = xdg_->geometry();
    double density = xdg_->server().densityOf(*w);
    Size framePx{w->widthPx, w->heightPx};
    bool isFilling = Size{geometry.w, geometry.h} == frame;
    Size clientPx = isFilling ? framePx : Size{pixelsOf(geometry.w, density), pixelsOf(geometry.h, density)};
    if (clientPx == w->sizedClientPx && framePx == w->sizedFramePx) return;
    w->sizedClientPx = clientPx;
    w->sizedFramePx = framePx;
    xdg_->server().scene().onWindowSized(w->id(), clientPx, framePx);
}

void XdgToplevel::setIcon(WindowIcon icon) { pendingIcon_ = std::move(icon); }

// Before the window is announced the icon waits for onMapped, which hands it to the scene with the window.
void XdgToplevel::applyIcon() {
    if (!pendingIcon_) return;
    icon_ = std::move(*pendingIcon_);
    pendingIcon_.reset();
    if (!window_ || !window_->hasAnnounced) return;
    xdg_->server().scene().onWindowIcon(window_->id(), icon_);
}

bool XdgToplevel::setParentToplevel(XdgToplevel* parent) {
    for (const XdgToplevel* ancestor = parent; ancestor; ancestor = ancestor->parent_) {
        if (ancestor == this) return false;
    }
    if (parent_) wl_list_remove(&parentDestroyed_.link);
    parent_ = parent;
    if (parent_) {
        parentDestroyed_.notify = [](wl_listener* l, void*) {
            XdgToplevel* child = wl_container_of(l, child, parentDestroyed_);
            wl_list_remove(&child->parentDestroyed_.link);
            child->parent_ = nullptr;
        };
        wl_resource_add_destroy_listener(parent_->resource_, &parentDestroyed_);
    }
    notifyChanged();
    return true;
}

void XdgToplevel::notifyChanged() {
    if (!window_ || !window_->hasAnnounced) return;
    xdg_->server().scene().onWindowChanged(window_->id(), window_->info());
}

void XdgToplevel::sendClose() { xdg_toplevel_send_close(resource_); }

// ---- xdg_popup ----

struct PopupRequests {
    static XdgPopup* self(wl_resource* r) { return static_cast<XdgPopup*>(wl_resource_get_user_data(r)); }
    static void destroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

    static void grab(wl_client*, wl_resource* r, wl_resource*, uint32_t) {
        XdgPopup* popup = self(r);
        if (!popup || !popup->xdg_) return;
        if (popup->xdg_->isMapped()) {
            wl_resource_post_error(r, XDG_POPUP_ERROR_INVALID_GRAB, "grab after the popup was mapped");
            return;
        }
        popup->hasGrab_ = true;
        popup->xdg_->server().seat().addPopupGrab(*popup);
    }

    static void reposition(wl_client*, wl_resource* r, wl_resource* positioner, uint32_t token) {
        XdgPopup* popup = self(r);
        if (!popup || !popup->xdg_) return;
        popup->positioner_ = *positionerOf(positioner);
        popup->repositionToken_ = token;
        popup->hasRepositionToken_ = true;
        popup->place();
        popup->xdg_->scheduleConfigure();
    }
};

namespace {

const struct xdg_popup_interface kPopupImpl = {PopupRequests::destroy, PopupRequests::grab,
                                               PopupRequests::reposition};

}  // namespace

void XdgPopup::create(XdgSurface* xdg, XdgSurface* parent, const Positioner& positioner,
                      wl_client* client, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &xdg_popup_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* popup = new XdgPopup();
    popup->xdg_ = xdg;
    popup->parent_ = parent;
    popup->resource_ = resource;
    popup->positioner_ = positioner;
    wl_resource_set_implementation(resource, &kPopupImpl, popup, &XdgPopup::onResourceDestroyed);
    xdg->setPopup(popup);
    if (parent) parent->popups().push_back(popup);
}

void XdgPopup::onResourceDestroyed(wl_resource* resource) {
    auto* popup = static_cast<XdgPopup*>(wl_resource_get_user_data(resource));
    popup->detach();
    delete popup;
}

void XdgPopup::detach() {
    if (xdg_) {
        xdg_->server().seat().onPopupUnmapped(*this);
        Window* window = xdg_->windowOf();
        xdg_->setPopup(nullptr);
        if (window) xdg_->server().schedulePresent(*window);
    }
    if (parent_) std::erase(parent_->popups(), this);
    parent_ = nullptr;
    xdg_ = nullptr;
}

void XdgPopup::onXdgSurfaceDestroyed() {
    if (parent_) std::erase(parent_->popups(), this);
    if (xdg_) xdg_->server().seat().onPopupUnmapped(*this);
    parent_ = nullptr;
    xdg_ = nullptr;
}

void XdgPopup::onParentGone() {
    dismiss();
    if (parent_) std::erase(parent_->popups(), this);
    parent_ = nullptr;
}

// The window's content area, or the work area of its display when the scene can show popups outside the window
// (Scene::popupBounds), moved into the parent's coordinates.
Rect XdgPopup::boundsInParent() const {
    Window* window = parent_ ? parent_->windowOf() : nullptr;
    int32_t x = 0, y = 0;
    offsetOfGeometry(parent_, x, y);
    std::optional<Rect> area = window ? parent_->server().scene().popupBounds(window->id()) : std::nullopt;
    if (area) return {area->x - x, area->y - y, area->w, area->h};
    Size size = window ? window->logicalSize() : Size{1 << 15, 1 << 15};
    return {-x, -y, size.width, size.height};
}

void XdgPopup::place() { placement_ = placePopup(positioner_, boundsInParent()); }

void XdgPopup::sendConfigureEvent() {
    if (hasRepositionToken_) {
        xdg_popup_send_repositioned(resource_, repositionToken_);
        hasRepositionToken_ = false;
    }
    xdg_popup_send_configure(resource_, placement_.x, placement_.y, placement_.w, placement_.h);
}

void XdgPopup::dismiss() {
    if (resource_) xdg_popup_send_popup_done(resource_);
    if (!xdg_) return;
    xdg_->server().seat().onPopupUnmapped(*this);
    // The grab is over: the next frame says so, and a popup shown over the display stops taking clicks.
    if (Window* window = xdg_->windowOf()) xdg_->server().schedulePresent(*window);
}

// ---- xdg-decoration ----

namespace {

// The client's preference wins until the window is shown: Android's caption is drawn for server_side
// (and for no preference), none for client_side, unless Server::isAlwaysServerSide. Once shown, the
// Activity is chosen and the mode stays.
const std::map<uint32_t, bool> kWantsClientSide = {
    {ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE, true},
    {ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE, false},
};

// Indexed by XdgToplevel::isSelfDecorated().
constexpr uint32_t kModeOf[] = {ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE,
                                ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE};

XdgToplevel* toplevelOfDecoration(wl_resource* r) {
    return static_cast<XdgToplevel*>(wl_resource_get_user_data(r));
}

void decorationDestroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void decorationConfigure(wl_resource* r) {
    XdgToplevel* toplevel = toplevelOfDecoration(r);
    bool isSelfDecorated = toplevel && toplevel->isSelfDecorated();
    zxdg_toplevel_decoration_v1_send_configure(r, kModeOf[isSelfDecorated]);
    if (toplevel && toplevel->xdg()) toplevel->xdg()->scheduleConfigure();
}

void requestDecoration(wl_resource* r, bool wantsClientSide) {
    if (XdgToplevel* toplevel = toplevelOfDecoration(r)) toplevel->setWantsClientSide(wantsClientSide);
    decorationConfigure(r);
}

void decorationSetMode(wl_client*, wl_resource* r, uint32_t mode) {
    auto wanted = kWantsClientSide.find(mode);
    if (wanted == kWantsClientSide.end()) {
        wl_resource_post_error(r, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_INVALID_MODE, "unknown decoration mode");
        return;
    }
    requestDecoration(r, wanted->second);
}

void decorationUnsetMode(wl_client*, wl_resource* r) { requestDecoration(r, false); }

const struct zxdg_toplevel_decoration_v1_interface kDecorationImpl = {
    decorationDestroy, decorationSetMode, decorationUnsetMode};

void decorationDestroyed(wl_resource* r) {
    if (XdgToplevel* toplevel = toplevelOfDecoration(r)) toplevel->setDecoration(nullptr);
}

void managerDestroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void managerGetDecoration(wl_client* client, wl_resource* r, uint32_t id, wl_resource* toplevelResource) {
    XdgToplevel* toplevel = XdgToplevel::from(toplevelResource);
    if (!toplevel) return;
    if (toplevel->decoration()) {
        wl_resource_post_error(r, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ALREADY_CONSTRUCTED,
                               "the toplevel has a decoration object");
        return;
    }
    wl_resource* resource = wl_resource_create(client, &zxdg_toplevel_decoration_v1_interface,
                                               wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kDecorationImpl, toplevel, decorationDestroyed);
    toplevel->setDecoration(resource);
    decorationConfigure(resource);
}

const struct zxdg_decoration_manager_v1_interface kDecorationManagerImpl = {managerDestroy,
                                                                             managerGetDecoration};

void bindDecorationManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &zxdg_decoration_manager_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kDecorationManagerImpl, data, nullptr);
}

}  // namespace

bool pingClient(wl_client* client, uint32_t serial) {
    wl_resource* base = nullptr;
    wl_client_for_each_resource(
            client,
            [](wl_resource* r, void* found) {
                if (!wl_resource_instance_of(r, &xdg_wm_base_interface, &kWmBaseImpl)) return WL_ITERATOR_CONTINUE;
                *static_cast<wl_resource**>(found) = r;
                return WL_ITERATOR_STOP;
            },
            &base);
    if (base) xdg_wm_base_send_ping(base, serial);
    return base != nullptr;
}

void registerXdgShell(Server& server) {
    wl_global_create(server.display(), &xdg_wm_base_interface, kWmBaseVersion, &server, bindWmBase);
}

void registerDecorations(Server& server) {
    wl_global_create(server.display(), &zxdg_decoration_manager_v1_interface, kDecorationVersion,
                     &server, bindDecorationManager);
}

}  // namespace pcwl
