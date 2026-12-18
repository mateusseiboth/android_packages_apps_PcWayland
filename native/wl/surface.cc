#include "wl/surface.h"

#include <wayland-server-protocol.h>

#include <algorithm>

#include "core/cursor.h"
#include "wl/server.h"

namespace pcwl {

void SurfaceState::absorb(SurfaceState& newer) {
    uint32_t c = newer.changed;
    if (c & kBuffer) buffer = newer.buffer;
    if (c & kOffset) {
        dx += newer.dx;
        dy += newer.dy;
    }
    if (c & kDamage) {
        for (const Rect& r : newer.damage.rects()) damage.add(r);
        for (const Rect& r : newer.bufferDamage.rects()) bufferDamage.add(r);
    }
    if (c & kOpaque) opaque = newer.opaque;
    if (c & kInput) input = newer.input;
    if (c & kScale) scale = newer.scale;
    if (c & kTransform) transform = newer.transform;
    if (c & kSource) source = newer.source;
    if (c & kDestination) destination = newer.destination;
    frameCallbacks.takeAll(newer.frameCallbacks);
    feedbacks.takeAll(newer.feedbacks);
    changed |= c;
    newer.changed = 0;
    newer.buffer = BufferRef();
    newer.dx = newer.dy = 0;
    newer.damage.clear();
    newer.bufferDamage.clear();
}

// ---- wl_region ----

namespace {

void regionDestroy(wl_client*, wl_resource* resource) { wl_resource_destroy(resource); }

void regionAdd(wl_client*, wl_resource* resource, int32_t x, int32_t y, int32_t w, int32_t h) {
    static_cast<Region*>(wl_resource_get_user_data(resource))->add({x, y, w, h});
}

void regionSubtract(wl_client*, wl_resource* resource, int32_t x, int32_t y, int32_t w, int32_t h) {
    static_cast<Region*>(wl_resource_get_user_data(resource))->subtract({x, y, w, h});
}

const struct wl_region_interface kRegionImpl = {regionDestroy, regionAdd, regionSubtract};

void deleteRegion(wl_resource* resource) {
    delete static_cast<Region*>(wl_resource_get_user_data(resource));
}

}  // namespace

void createRegion(wl_client* client, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_region_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kRegionImpl, new Region(), deleteRegion);
}

const Region* regionOf(wl_resource* resource) {
    return resource ? static_cast<Region*>(wl_resource_get_user_data(resource)) : nullptr;
}

// ---- wl_surface ----

struct SurfaceRequests {
    static Surface* self(wl_resource* r) { return Surface::from(r); }

    static void destroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

    static void attach(wl_client*, wl_resource* r, wl_resource* buffer, int32_t x, int32_t y) {
        Surface* s = self(r);
        if (wl_resource_get_version(r) >= 5 && (x || y)) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_OFFSET, "attach offset since v5");
            return;
        }
        s->pending_.buffer = BufferRef(Buffer::fromResource(buffer));
        s->pending_.changed |= SurfaceState::kBuffer;
        // Since v5 the offset comes only from wl_surface.offset, often sent before this attach (GTK
        // moves its cursor's hotspot that way): an attach must not reset it.
        if (wl_resource_get_version(r) >= 5) return;
        s->pending_.dx = x;
        s->pending_.dy = y;
        s->pending_.changed |= SurfaceState::kOffset;
    }

    static void damage(wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) {
        self(r)->pending_.damage.add({x, y, w, h});
        self(r)->pending_.changed |= SurfaceState::kDamage;
    }

    static void frame(wl_client* client, wl_resource* r, uint32_t id) {
        wl_resource* callback = wl_resource_create(client, &wl_callback_interface, 1, id);
        if (!callback) {
            wl_client_post_no_memory(client);
            return;
        }
        wl_resource_set_implementation(callback, nullptr, nullptr, ResourceList::unlinkOnDestroy);
        self(r)->pending_.frameCallbacks.add(callback);
    }

    static void opaque(wl_client*, wl_resource* r, wl_resource* region) {
        const Region* value = regionOf(region);
        self(r)->pending_.opaque = value ? *value : Region();
        self(r)->pending_.changed |= SurfaceState::kOpaque;
    }

    static void input(wl_client*, wl_resource* r, wl_resource* region) {
        const Region* value = regionOf(region);
        self(r)->pending_.input = value ? *value : Region::infinite();
        self(r)->pending_.changed |= SurfaceState::kInput;
    }

    static void commit(wl_client*, wl_resource* r) { self(r)->commit(); }

    static void transform(wl_client*, wl_resource* r, int32_t value) {
        if (value < 0 || value > 7) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_TRANSFORM, "bad transform %d", value);
            return;
        }
        self(r)->pending_.transform = value;
        self(r)->pending_.changed |= SurfaceState::kTransform;
    }

    static void scale(wl_client*, wl_resource* r, int32_t value) {
        if (value < 1) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SCALE, "bad scale %d", value);
            return;
        }
        self(r)->pending_.scale = value;
        self(r)->pending_.changed |= SurfaceState::kScale;
    }

    static void damageBuffer(wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) {
        self(r)->pending_.bufferDamage.add({x, y, w, h});
        self(r)->pending_.changed |= SurfaceState::kDamage;
    }

    static void offset(wl_client*, wl_resource* r, int32_t x, int32_t y) {
        self(r)->pending_.dx = x;
        self(r)->pending_.dy = y;
        self(r)->pending_.changed |= SurfaceState::kOffset;
    }
};

namespace {

const struct wl_surface_interface kSurfaceImpl = {
    SurfaceRequests::destroy, SurfaceRequests::attach,       SurfaceRequests::damage,
    SurfaceRequests::frame,   SurfaceRequests::opaque,       SurfaceRequests::input,
    SurfaceRequests::commit,  SurfaceRequests::transform,    SurfaceRequests::scale,
    SurfaceRequests::damageBuffer, SurfaceRequests::offset,
};

}  // namespace

Surface::Surface(Server& server, wl_resource* resource, NodeId id)
    : server_(server), resource_(resource), id_(id) {}

Surface* Surface::create(Server& server, wl_client* client, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_surface_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return nullptr;
    }
    auto* surface = new Surface(server, resource, server.nextNodeId());
    wl_resource_set_implementation(resource, &kSurfaceImpl, surface, &Surface::onResourceDestroyed);
    server.onSurfaceCreated(*surface);
    return surface;
}

Surface* Surface::from(wl_resource* resource) {
    if (!resource || !wl_resource_instance_of(resource, &wl_surface_interface, &kSurfaceImpl)) {
        return nullptr;
    }
    return static_cast<Surface*>(wl_resource_get_user_data(resource));
}

void Surface::onResourceDestroyed(wl_resource* resource) {
    Surface* surface = from(resource);
    surface->server_.onSurfaceDestroyed(*surface);
    if (surface->role_) surface->role_->onSurfaceDestroyed();
    if (surface->viewport_) wl_resource_set_user_data(surface->viewport_, nullptr);
    for (Subsurface* child : surface->stack_) {
        if (child) child->onParentDestroyed();
    }
    if (surface->lockedBuffer_) surface->lockedBuffer_->unlock();
    delete surface;
}

bool Surface::assignRole(const std::string& roleName, SurfaceRole* role, wl_resource* errorTarget,
                         uint32_t errorCode) {
    if ((!roleName_.empty() && roleName_ != roleName) || role_) {
        wl_resource_post_error(errorTarget, errorCode, "surface already has the role %s",
                               roleName_.c_str());
        return false;
    }
    roleName_ = roleName;
    role_ = role;
    return true;
}

void Surface::clearRole(SurfaceRole* role) {
    if (role_ == role) role_ = nullptr;
}

Window* Surface::window() const { return role_ ? role_->windowOf() : nullptr; }

Size Surface::size() const {
    // The attached buffer's size, even after its client destroyed it: the window keeps its input area.
    if (!hasAttachedBuffer()) return {};
    SizeResult result = surfaceSizeOf(content());
    return {result.width, result.height};
}

std::optional<CursorImage> Surface::readImage(int32_t hotspotX, int32_t hotspotY) const {
    Buffer* attached = hasContent() ? buffer() : nullptr;
    Size logical = size();
    if (!attached || logical.width <= 0 || logical.height <= 0) return std::nullopt;
    CursorImage image;
    image.width = attached->width();
    image.height = attached->height();
    image.surfaceWidth = logical.width;
    image.surfaceHeight = logical.height;
    image.hotspotX = hotspotX;
    image.hotspotY = hotspotY;
    attached->readShm([&](const uint8_t* data, int32_t stride) {
        image.pixels = cursorPixelsOf(data, stride, image.width, image.height, attached->drmFormat());
    });
    if (image.pixels.empty()) return std::nullopt;
    return image;
}

SurfaceContent Surface::content() const {
    SurfaceContent c;
    if (current_.buffer) {
        c.bufferWidth = current_.buffer.get()->width();
        c.bufferHeight = current_.buffer.get()->height();
    }
    c.bufferScale = current_.scale;
    c.source = current_.source;
    c.destination = current_.destination;
    return c;
}

bool Surface::acceptsInput(double x, double y) const {
    Size s = size();
    if (x < 0 || y < 0 || x >= s.width || y >= s.height) return false;
    return current_.input.contains(x, y);
}

bool Surface::takeNewBuffer() {
    bool value = hasNewBuffer_;
    hasNewBuffer_ = false;
    return value;
}

Region Surface::takeDamage() {
    Region value = damage_;
    damage_.clear();
    return value;
}

void Surface::moveFrameCallbacksTo(ResourceList& list) { list.takeAll(current_.frameCallbacks); }

void Surface::moveFeedbacksTo(ResourceList& list) { list.takeAll(current_.feedbacks); }

void Surface::markBufferCopied() {
    if (!lockedBuffer_) return;
    Buffer* buffer = lockedBuffer_;
    lockedBuffer_ = nullptr;
    buffer->unlock();
}

void Surface::addChild(Subsurface* child) {
    stack_.push_back(child);
    pendingStack_.push_back(child);
}

void Surface::removeChild(Subsurface* child) {
    std::erase(stack_, child);
    std::erase(pendingStack_, child);
}

bool Surface::isAncestorOf(const Surface* other) const {
    for (const Surface* s = other; s; s = s->subsurface_ ? s->subsurface_->parent() : nullptr) {
        if (s == this) return true;
    }
    return false;
}

void Surface::setPendingSource(std::optional<SourceRect> source) {
    pending_.source = source;
    pending_.changed |= SurfaceState::kSource;
}

void Surface::setPendingDestination(std::optional<Size> destination) {
    pending_.destination = destination;
    pending_.changed |= SurfaceState::kDestination;
}

void Surface::commit() {
    if (subsurface_ && subsurface_->isSynchronized()) {
        cached_.absorb(pending_);
        hasCached_ = true;
        return;
    }
    apply(pending_);
}

void Surface::applyCachedState() {
    if (!hasCached_) return;
    hasCached_ = false;
    apply(cached_);
}

void Surface::lockBuffer(const BufferRef& next) {
    Buffer* previous = lockedBuffer_;
    lockedBuffer_ = next.get() && next.get()->isAlive() ? next.get() : nullptr;
    if (lockedBuffer_) lockedBuffer_->lock();
    if (previous) previous->unlock();
}

void Surface::apply(SurfaceState& state) {
    uint32_t changed = state.changed;
    if (hasCached_ && &state != &cached_) {
        cached_.absorb(state);
        hasCached_ = false;
        apply(cached_);
        return;
    }
    if (changed & SurfaceState::kBuffer) {
        lockBuffer(state.buffer);
        hasNewBuffer_ = bool(state.buffer);
    }
    // The offset belongs to this commit only: a later commit without one does not move the surface again.
    bool hasOffset = changed & SurfaceState::kOffset;
    offsetX_ = hasOffset ? state.dx : 0;
    offsetY_ = hasOffset ? state.dy : 0;
    bool wholeBuffer = (changed & (SurfaceState::kBuffer | SurfaceState::kScale)) ||
                       current_.source || current_.destination || current_.transform;
    current_.absorb(state);
    current_.dx = current_.dy = 0;
    if (current_.buffer && wholeBuffer) {
        damage_.add({0, 0, current_.buffer.get()->width(), current_.buffer.get()->height()});
    }
    Region scaledDamage = current_.damage.scaled(current_.scale);
    for (const Rect& r : scaledDamage.rects()) damage_.add(r);
    for (const Rect& r : current_.bufferDamage.rects()) damage_.add(r);
    current_.damage.clear();
    current_.bufferDamage.clear();
    current_.changed = 0;
    if (viewport_ && current_.buffer && surfaceSizeOf(content()).error == SizeError::SourceOutside) {
        wl_resource_post_error(viewport_, 2 /* wp_viewport.error.out_of_buffer */,
                               "the source rectangle leaves the buffer");
        return;
    }
    applyChildren();
    if (role_) role_->onCommit(*this);
    server_.onSurfaceCommitted(*this);
}

void Surface::applyChildren() {
    stack_ = pendingStack_;
    for (Subsurface* child : stack_) {
        if (!child) continue;
        child->applyPendingPosition();
        if (child->isSynchronized()) child->surface()->applyCachedState();
    }
}

void Surface::sendEnterOnce(wl_resource* output) {
    if (std::find(enteredOutputs_.begin(), enteredOutputs_.end(), output) != enteredOutputs_.end()) {
        return;
    }
    if (wl_resource_get_client(output) != client()) return;
    enteredOutputs_.push_back(output);
    wl_surface_send_enter(resource_, output);
}

void Surface::sendLeave(wl_resource* output) {
    auto found = std::find(enteredOutputs_.begin(), enteredOutputs_.end(), output);
    if (found == enteredOutputs_.end()) return;
    enteredOutputs_.erase(found);
    wl_surface_send_leave(resource_, output);
}

void Surface::sendPreferredScale(int32_t scale) {
    if (wl_resource_get_version(resource_) >= 6) wl_surface_send_preferred_buffer_scale(resource_, scale);
}

// ---- wl_subsurface ----

struct SubsurfaceRequests {
    static Subsurface* self(wl_resource* r) {
        return static_cast<Subsurface*>(wl_resource_get_user_data(r));
    }
    static void destroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }
    static void setPosition(wl_client*, wl_resource* r, int32_t x, int32_t y) {
        Subsurface* s = self(r);
        if (!s) return;
        s->pendingX_ = x;
        s->pendingY_ = y;
    }
    static void place(wl_resource* r, wl_resource* siblingResource, bool isAbove) {
        Subsurface* s = self(r);
        if (!s || !s->parent_) return;
        Surface* sibling = Surface::from(siblingResource);
        bool isParent = sibling == s->parent_;
        bool isSibling = sibling && sibling->subsurface() && sibling->subsurface()->parent() == s->parent_;
        if (!isParent && (!isSibling || sibling == s->surface_)) {
            wl_resource_post_error(r, WL_SUBSURFACE_ERROR_BAD_SURFACE, "not a sibling or the parent");
            return;
        }
        auto& stack = s->parent_->pendingStack();
        std::erase(stack, s);
        Subsurface* anchor = isParent ? nullptr : sibling->subsurface();
        auto at = std::find(stack.begin(), stack.end(), anchor);
        stack.insert(isAbove ? at + 1 : at, s);
    }
    static void placeAbove(wl_client*, wl_resource* r, wl_resource* sibling) { place(r, sibling, true); }
    static void placeBelow(wl_client*, wl_resource* r, wl_resource* sibling) { place(r, sibling, false); }
    static void setSync(wl_client*, wl_resource* r) {
        if (self(r)) self(r)->isSync_ = true;
    }
    static void setDesync(wl_client*, wl_resource* r) {
        Subsurface* s = self(r);
        if (!s) return;
        s->isSync_ = false;
        if (!s->isSynchronized()) s->surface_->applyCachedState();
    }
};

namespace {

const struct wl_subsurface_interface kSubsurfaceImpl = {
    SubsurfaceRequests::destroy,    SubsurfaceRequests::setPosition, SubsurfaceRequests::placeAbove,
    SubsurfaceRequests::placeBelow, SubsurfaceRequests::setSync,     SubsurfaceRequests::setDesync,
};

}  // namespace

void Subsurface::create(Surface* surface, Surface* parent, wl_client* client, uint32_t version,
                        uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_subsurface_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* sub = new Subsurface();
    sub->resource_ = resource;
    sub->surface_ = surface;
    sub->parent_ = parent;
    wl_resource_set_implementation(resource, &kSubsurfaceImpl, sub, &Subsurface::onResourceDestroyed);
    if (!surface->assignRole("wl_subsurface", sub, resource, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE)) return;
    surface->setSubsurface(sub);
    parent->addChild(sub);
}

void Subsurface::onResourceDestroyed(wl_resource* resource) {
    auto* sub = static_cast<Subsurface*>(wl_resource_get_user_data(resource));
    sub->detach();
    delete sub;
}

void Subsurface::detach() {
    if (parent_) parent_->removeChild(this);
    if (surface_) {
        surface_->setSubsurface(nullptr);
        surface_->clearRole(this);
        Window* w = parent_ ? parent_->window() : nullptr;
        if (w) surface_->server().schedulePresent(*w);
    }
    parent_ = nullptr;
    surface_ = nullptr;
}

void Subsurface::onSurfaceDestroyed() {
    Surface* parent = parent_;
    if (parent) parent->removeChild(this);
    Window* w = parent ? parent->window() : nullptr;
    if (w) parent->server().schedulePresent(*w);
    parent_ = nullptr;
    surface_ = nullptr;
}

void Subsurface::onParentDestroyed() {
    if (surface_) {
        surface_->setSubsurface(nullptr);
        surface_->clearRole(this);
    }
    parent_ = nullptr;
    surface_ = nullptr;
    wl_resource_set_user_data(resource_, nullptr);
    wl_resource_set_destructor(resource_, [](wl_resource*) {});
    delete this;
}

bool Subsurface::isSynchronized() const {
    if (isSync_) return true;
    return parent_ && parent_->subsurface() && parent_->subsurface()->isSynchronized();
}

void Subsurface::applyPendingPosition() {
    x_ = pendingX_;
    y_ = pendingY_;
}

void Subsurface::onCommit(Surface&) {}

Window* Subsurface::windowOf() { return parent_ ? parent_->window() : nullptr; }

}  // namespace pcwl
