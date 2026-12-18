// wl_surface, wl_region, wl_subsurface: double-buffered surface state, commits (with synchronized
// subsurfaces caching their state until the parent commits) and the surface tree of a window.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/region.h"
#include "core/scale.h"
#include "wl/buffer.h"
#include "wl/resource_list.h"
#include "wl/scene.h"

namespace pcwl {

class Server;
class Surface;
class Subsurface;

// What a role (xdg_toplevel, xdg_popup, subsurface, cursor) does with a surface.
class SurfaceRole {
public:
    virtual ~SurfaceRole() = default;
    // The surface's new state is current; the role checks its rules and reacts.
    virtual void onCommit(Surface& surface) = 0;
    // The window this surface shows in, if any.
    virtual class Window* windowOf() { return nullptr; }
    // The wl_surface is going away; the role object may outlive it (defunct).
    virtual void onSurfaceDestroyed() {}
};

struct SurfaceState {
    enum : uint32_t {
        kBuffer = 1 << 0,
        kDamage = 1 << 1,
        kOpaque = 1 << 2,
        kInput = 1 << 3,
        kScale = 1 << 4,
        kTransform = 1 << 5,
        kOffset = 1 << 6,
        kSource = 1 << 7,
        kDestination = 1 << 8,
    };
    uint32_t changed = 0;
    BufferRef buffer;
    int32_t dx = 0;
    int32_t dy = 0;
    Region damage;        // surface coordinates
    Region bufferDamage;  // buffer coordinates
    Region opaque;
    Region input = Region::infinite();
    int32_t scale = 1;
    int32_t transform = 0;
    std::optional<SourceRect> source;
    std::optional<Size> destination;
    ResourceList frameCallbacks;
    ResourceList feedbacks;

    // Moves what `newer` changed into this state (a cached subsurface state, or the current one).
    void absorb(SurfaceState& newer);
};

class Surface {
public:
    static Surface* create(Server& server, wl_client* client, uint32_t version, uint32_t id);
    static Surface* from(wl_resource* resource);

    Server& server() const { return server_; }
    wl_resource* resource() const { return resource_; }
    wl_client* client() const { return wl_resource_get_client(resource_); }
    NodeId id() const { return id_; }

    // A surface takes one kind of role for its whole life; the role object may come and go.
    bool assignRole(const std::string& roleName, SurfaceRole* role, wl_resource* errorTarget,
                    uint32_t errorCode);
    void clearRole(SurfaceRole* role);
    SurfaceRole* role() const { return role_; }
    const std::string& roleName() const { return roleName_; }
    class Window* window() const;

    // Current state.
    Buffer* buffer() const { return current_.buffer.get(); }
    bool hasContent() const { return current_.buffer && current_.buffer.get()->isAlive(); }
    // A buffer is attached, even one its client has destroyed since: only attaching NULL unmaps.
    bool hasAttachedBuffer() const { return bool(current_.buffer); }
    Size size() const;
    SurfaceContent content() const;
    // The attached buffer as an image (a cursor, a drag icon) with the hotspot given; none when it has no shm
    // content to read or no size.
    std::optional<CursorImage> readImage(int32_t hotspotX, int32_t hotspotY) const;
    const Region& opaqueRegion() const { return current_.opaque; }
    bool acceptsInput(double x, double y) const;
    int32_t bufferScale() const { return current_.scale; }
    int32_t lastOffsetX() const { return offsetX_; }
    int32_t lastOffsetY() const { return offsetY_; }

    // Presentation bookkeeping, used by Server when it shows a window.
    bool takeNewBuffer();  // true once per committed buffer
    Region takeDamage();
    void moveFrameCallbacksTo(ResourceList& list);
    void moveFeedbacksTo(ResourceList& list);
    bool hasFrameCallbacks() const { return !current_.frameCallbacks.isEmpty(); }
    void markBufferCopied();

    // Tree: subsurfaces bottom to top; nullptr stands for this surface itself.
    const std::vector<Subsurface*>& stack() const { return stack_; }
    std::vector<Subsurface*>& pendingStack() { return pendingStack_; }
    Subsurface* subsurface() const { return subsurface_; }
    void setSubsurface(Subsurface* subsurface) { subsurface_ = subsurface; }
    void addChild(Subsurface* child);
    void removeChild(Subsurface* child);
    bool isAncestorOf(const Surface* other) const;

    // Requests other protocols make on this surface (viewporter, presentation-time).
    void setPendingSource(std::optional<SourceRect> source);
    void setPendingDestination(std::optional<Size> destination);
    void addPendingFeedback(wl_resource* feedback) { pending_.feedbacks.add(feedback); }
    void setViewport(wl_resource* viewport) { viewport_ = viewport; }
    wl_resource* viewport() const { return viewport_; }

    void commit();
    void applyCachedState();
    void sendEnterOnce(wl_resource* output);
    // wl_surface.leave for an output the surface entered.
    void sendLeave(wl_resource* output);
    void sendPreferredScale(int32_t scale);

private:
    Surface(Server& server, wl_resource* resource, NodeId id);
    static void onResourceDestroyed(wl_resource* resource);
    void apply(SurfaceState& state);
    void applyChildren();
    void lockBuffer(const BufferRef& next);

    friend struct SurfaceRequests;

    Server& server_;
    wl_resource* resource_;
    NodeId id_;
    SurfaceState pending_;
    SurfaceState cached_;
    bool hasCached_ = false;
    SurfaceState current_;
    Buffer* lockedBuffer_ = nullptr;
    bool hasNewBuffer_ = false;
    Region damage_;
    int32_t offsetX_ = 0;
    int32_t offsetY_ = 0;
    SurfaceRole* role_ = nullptr;
    std::string roleName_;
    Subsurface* subsurface_ = nullptr;
    std::vector<Subsurface*> stack_{nullptr};
    std::vector<Subsurface*> pendingStack_{nullptr};
    std::vector<wl_resource*> enteredOutputs_;
    wl_resource* viewport_ = nullptr;
};

class Subsurface : public SurfaceRole {
public:
    static void create(Surface* surface, Surface* parent, wl_client* client, uint32_t version,
                       uint32_t id);

    Surface* surface() const { return surface_; }
    Surface* parent() const { return parent_; }
    int32_t x() const { return x_; }
    int32_t y() const { return y_; }
    bool isSynchronized() const;
    void applyPendingPosition();
    void onParentDestroyed();

    void onCommit(Surface& surface) override;
    class Window* windowOf() override;
    void onSurfaceDestroyed() override;

private:
    friend struct SubsurfaceRequests;
    static void onResourceDestroyed(wl_resource* resource);
    void detach();

    wl_resource* resource_ = nullptr;
    Surface* surface_ = nullptr;
    Surface* parent_ = nullptr;
    int32_t x_ = 0;
    int32_t y_ = 0;
    int32_t pendingX_ = 0;
    int32_t pendingY_ = 0;
    bool isSync_ = true;
};

void createRegion(wl_client* client, uint32_t version, uint32_t id);
const Region* regionOf(wl_resource* resource);

}  // namespace pcwl
