// xdg-shell (xdg_wm_base 6) and xdg-decoration: toplevels become windows, popups become child
// layers of their parent's window. Window is the bridge to one Android Activity.
#pragma once

#include <wayland-server-core.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/positioner.h"
#include "core/xdg_state.h"
#include "wl/scene.h"
#include "wl/surface.h"

namespace pcwl {

class Server;
class XdgSurface;
class XdgToplevel;
class XdgPopup;

// One surface of a window's tree in paint order, with its place in the window.
struct TreeEntry {
    Surface* surface = nullptr;
    NodeId parent = 0;
    int32_t x = 0;  // relative to the parent node
    int32_t y = 0;
    int32_t windowX = 0;  // relative to the window's content origin
    int32_t windowY = 0;
    int32_t z = 0;
    bool isVisible = false;
    XdgPopup* popup = nullptr;  // set on the root surface of a popup
};

class Window {
public:
    Window(Server& server, XdgToplevel& toplevel);
    ~Window();

    WindowId id() const { return id_; }
    XdgToplevel& toplevel() const { return toplevel_; }
    Surface* surface() const;
    WindowInfo info() const;
    bool isMapped() const;
    bool isPresentable() const { return isAttached && isMapped(); }
    Size logicalSize() const;  // the Android window's size, or the client's geometry when detached
    std::vector<TreeEntry> tree() const;

    // Android's side of the window.
    bool isAttached = false;
    DisplayId displayId = kPrimaryDisplay;  // the Android display the window is on
    std::string container;  // the container its app runs in, when Android knows (empty: unknown)
    int32_t widthPx = 0;
    int32_t heightPx = 0;
    bool isFocused = false;
    bool isMaximized = false;
    bool isFullscreen = false;
    bool isSuspended = false;
    bool isSelfDecorated = false;  // decided when the scene learns of it
    bool hasAnnounced = false;  // the scene knows it (onWindowMapped sent)
    // set_fullscreen came (SDL, Wine and xwayland-satellite send it before the first commit, when the scene does not
    // know the window yet): onMapped passes it on.
    bool wantsFullscreen = false;
    // The display of the output set_fullscreen named (none: the one the window is on).
    std::optional<DisplayId> fullscreenDisplay;
    std::vector<NodeId> shownNodes;  // nodes the last frame carried
    // The last Scene::onWindowSized (cleared on attach, so a new Activity hears it again).
    Size sizedClientPx;
    Size sizedFramePx;

private:
    Server& server_;
    XdgToplevel& toplevel_;
    WindowId id_;
};

class XdgSurface : public SurfaceRole {
public:
    static void create(Server& server, Surface* surface, wl_client* client, uint32_t version,
                       uint32_t id, wl_resource* wmBase);
    static XdgSurface* from(wl_resource* resource);

    Server& server() const { return server_; }
    Surface* surface() const { return surface_; }
    wl_resource* resource() const { return resource_; }
    XdgToplevel* toplevel() const { return toplevel_; }
    XdgPopup* popup() const { return popup_; }
    const XdgLifecycle& life() const { return life_; }
    bool isMapped() const { return life_.isMapped(); }
    Rect geometry() const;  // the window geometry in surface coordinates
    std::vector<XdgPopup*>& popups() { return popups_; }

    void scheduleConfigure();
    void setToplevel(XdgToplevel* toplevel) { toplevel_ = toplevel; }
    void setPopup(XdgPopup* popup) { popup_ = popup; }

    void onCommit(Surface& surface) override;
    Window* windowOf() override;
    void onSurfaceDestroyed() override;

private:
    friend struct XdgSurfaceRequests;
    XdgSurface(Server& server, Surface* surface, wl_resource* resource);
    static void onResourceDestroyed(wl_resource* resource);
    static void configureIdle(void* data);
    void sendConfigure();

    Server& server_;
    Surface* surface_;
    wl_resource* resource_;
    XdgLifecycle life_;
    XdgToplevel* toplevel_ = nullptr;
    XdgPopup* popup_ = nullptr;
    std::optional<Rect> pendingGeometry_;
    std::optional<Rect> geometry_;
    std::vector<XdgPopup*> popups_;
    wl_event_source* configureSource_ = nullptr;
};

class XdgToplevel {
public:
    static void create(XdgSurface* xdg, wl_client* client, uint32_t version, uint32_t id);
    static XdgToplevel* from(wl_resource* resource);

    XdgSurface* xdg() const { return xdg_; }
    Window* window() const { return window_.get(); }
    wl_resource* resource() const { return resource_; }
    const std::string& title() const { return title_; }
    const std::string& appId() const { return appId_; }
    XdgToplevel* parent() const { return parent_; }
    // xdg_toplevel.set_parent and zxdg_imported_v2.set_parent_of: one path. False (and nothing changes) when
    // [parent] would make the toplevel its own ancestor.
    bool setParentToplevel(XdgToplevel* parent);
    // xdg_dialog_v1: the dialog object tied to this toplevel (null: none) and its set_modal hint.
    wl_resource* dialog() const { return dialog_; }
    void setDialog(wl_resource* dialog) { dialog_ = dialog; }
    bool isModal() const { return isModal_; }
    void setModal(bool isModal) { isModal_ = isModal; }
    Size minSize() const { return minSize_; }
    Size maxSize() const { return maxSize_; }

    // Sends xdg_toplevel.configure when it differs from the last one; returns it.
    Configure desiredConfigure() const;
    void sendConfigureEvent(const Configure& configure);
    void onMapped();
    void onUnmapped();
    // xdg_toplevel_icon_v1.set_icon: double-buffered, so it waits for the next commit (applyIcon).
    void setIcon(WindowIcon icon);
    void applyIcon();
    // After each commit: tells the scene the size the client settled on (Scene::onWindowSized).
    void reportSize();
    void sendClose();
    void setDecoration(wl_resource* decoration) {
        decoration_ = decoration;
        wantsClientSide_ = false;
    }
    wl_resource* decoration() const { return decoration_; }
    // zxdg_toplevel_decoration_v1.set_mode/unset_mode: what the client prefers.
    void setWantsClientSide(bool wantsClientSide) { wantsClientSide_ = wantsClientSide; }
    // Draws its own title bar: no decoration object (GTK4 and libadwaita bind none), or it asked for
    // client_side (Electron and Chromium without a system frame). Never with Server::isAlwaysServerSide.
    // Fixed once mapped.
    bool isSelfDecorated() const;
    void onXdgSurfaceDestroyed();

private:
    friend struct ToplevelRequests;
    static void onResourceDestroyed(wl_resource* resource);
    void notifyChanged();

    XdgSurface* xdg_ = nullptr;
    wl_resource* resource_ = nullptr;
    std::unique_ptr<Window> window_;
    std::string title_;
    std::string appId_;
    XdgToplevel* parent_ = nullptr;
    Size minSize_;
    Size maxSize_;
    wl_resource* decoration_ = nullptr;
    bool wantsClientSide_ = false;
    WindowIcon icon_;
    std::optional<WindowIcon> pendingIcon_;
    wl_listener parentDestroyed_{};
    wl_resource* dialog_ = nullptr;
    bool isModal_ = false;
};

class XdgPopup {
public:
    static void create(XdgSurface* xdg, XdgSurface* parent, const Positioner& positioner,
                       wl_client* client, uint32_t version, uint32_t id);

    XdgSurface* xdg() const { return xdg_; }
    XdgSurface* parent() const { return parent_; }
    wl_resource* resource() const { return resource_; }
    const Rect& placement() const { return placement_; }  // relative to the parent's geometry
    bool isMapped() const { return xdg_ && xdg_->isMapped(); }
    bool hasGrab() const { return hasGrab_; }

    void place();
    void sendConfigureEvent();
    void dismiss();  // xdg_popup.popup_done
    void onXdgSurfaceDestroyed();
    void onParentGone();

private:
    friend struct PopupRequests;
    static void onResourceDestroyed(wl_resource* resource);
    void detach();
    Rect boundsInParent() const;

    XdgSurface* xdg_ = nullptr;
    XdgSurface* parent_ = nullptr;
    wl_resource* resource_ = nullptr;
    Positioner positioner_;
    Rect placement_;
    bool hasGrab_ = false;
    uint32_t repositionToken_ = 0;
    bool hasRepositionToken_ = false;
};

// The window-relative origin of a popup's window geometry (popups nest).
void offsetOfGeometry(const XdgSurface* xdg, int32_t& x, int32_t& y);

void registerXdgShell(Server& server);
// xdg_wm_base.ping to [client]'s wm_base; false when it has none. The pong goes to TextInput::onPong.
bool pingClient(wl_client* client, uint32_t serial);
void registerDecorations(Server& server);

}  // namespace pcwl
