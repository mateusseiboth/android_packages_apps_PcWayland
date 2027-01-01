#include "wl/seat.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-server-protocol.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#include "cursor-shape-v1-server-protocol.h"
#include "pointer-constraints-unstable-v1-server-protocol.h"
#include "relative-pointer-unstable-v1-server-protocol.h"
#include "wl/gestures.h"
#include "wl/selection.h"
#include "wl/shortcuts_inhibit.h"
#include "wl/dnd.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/tablet.h"
#include "wl/input_method.h"
#include "wl/text_input.h"
#include "wl/virtual_keyboard.h"
#include "wl/xdg.h"

namespace pcwl {

// ---- cursor surfaces ----

class CursorRole : public SurfaceRole {
public:
    CursorRole(Seat& seat, Surface& surface) : seat_(seat), surface_(&surface) {}
    void onCommit(Surface&) override {
        hotspotX_ -= surface_->lastOffsetX();
        hotspotY_ -= surface_->lastOffsetY();
        seat_.onCursorCommitted(*this);
    }
    void onSurfaceDestroyed() override {
        std::erase(seat_.cursors(), this);
        delete this;
    }
    Surface* surface() const { return surface_; }
    void setHotspot(int32_t x, int32_t y) {
        hotspotX_ = x;
        hotspotY_ = y;
    }
    std::optional<CursorImage> image() const { return surface_->readImage(hotspotX_, hotspotY_); }

private:
    Seat& seat_;
    Surface* surface_;
    int32_t hotspotX_ = 0;
    int32_t hotspotY_ = 0;
};

// ---- pointer constraints ----

class PointerConstraint {
public:
    wl_resource* resource = nullptr;
    Surface* surface = nullptr;
    bool isLock = true;
    bool isPersistent = false;
    bool isActive = false;
    bool isUsedUp = false;
    std::optional<Region> region;
    wl_listener surfaceDestroyed{};
};

namespace {

constexpr uint32_t kSeatVersion = 9;
constexpr uint32_t kEvdevBackspace = 14;  // KEY_BACKSPACE
constexpr uint32_t kEvdevDelete = 111;    // KEY_DELETE
constexpr uint32_t kRelativePointerVersion = 1;
constexpr uint32_t kConstraintsVersion = 1;
constexpr uint32_t kCursorShapeVersion = 2;
// wp_cursor_shape_device_v1.shape: default (1) to all_resize (36, since version 2).
constexpr uint32_t kCursorShapeMax = 36;
constexpr uint32_t kCursorShapeInvalid = 1;  // wp_cursor_shape_device_v1.error.invalid_shape
constexpr uint32_t kButtonLeft = 0x110;      // BTN_LEFT, what an emulated finger holds

Seat& seatOf(wl_resource* r) { return *static_cast<Seat*>(wl_resource_get_user_data(r)); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void removeFromSeat(wl_resource* r) {
    auto* seat = static_cast<Seat*>(wl_resource_get_user_data(r));
    if (seat) seat->removeResource(r);
}

// wl_pointer
void pointerSetCursor(wl_client* client, wl_resource* r, uint32_t, wl_resource* surfaceResource,
                      int32_t x, int32_t y) {
    Seat& seat = seatOf(r);
    Surface* focus = seat.pointerFocus();
    if (!focus || focus->client() != client) return;
    seat.setCursorSurface(client, seat.pointerWindow(), r, WL_POINTER_ERROR_ROLE, surfaceResource, x, y);
}

const struct wl_pointer_interface kPointerImpl = {pointerSetCursor, destroyRequest};
const struct wl_keyboard_interface kKeyboardImpl = {destroyRequest};
const struct wl_touch_interface kTouchImpl = {destroyRequest};

// wl_seat
void seatGetPointer(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_pointer_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kPointerImpl, &seatOf(r), removeFromSeat);
    seatOf(r).addPointer(resource);
}

void seatGetKeyboard(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_keyboard_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kKeyboardImpl, &seatOf(r), removeFromSeat);
    seatOf(r).addKeyboard(resource);
}

// Granted even while no touch screen is plugged in: the capability may have just gone away.
void seatGetTouch(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_touch_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kTouchImpl, &seatOf(r), removeFromSeat);
    seatOf(r).addTouch(resource);
}

const struct wl_seat_interface kSeatImpl = {seatGetPointer, seatGetKeyboard, seatGetTouch, destroyRequest};

void bindSeat(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wl_seat_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kSeatImpl, data, removeFromSeat);
    Seat* seat = static_cast<Seat*>(data);
    seat->addSeat(resource);
    wl_seat_send_capabilities(resource, seat->capabilities());
    if (version >= WL_SEAT_NAME_SINCE_VERSION) wl_seat_send_name(resource, "seat0");
}

// zwp_relative_pointer_manager_v1
const struct zwp_relative_pointer_v1_interface kRelativePointerImpl = {destroyRequest};

void relativeGetPointer(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    wl_resource* resource = wl_resource_create(client, &zwp_relative_pointer_v1_interface, 1, id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kRelativePointerImpl, &seatOf(r), removeFromSeat);
    seatOf(r).addRelativePointer(resource);
}

const struct zwp_relative_pointer_manager_v1_interface kRelativeManagerImpl = {destroyRequest,
                                                                               relativeGetPointer};

void bindRelativeManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &zwp_relative_pointer_manager_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kRelativeManagerImpl, data, nullptr);
}

// zwp_pointer_constraints_v1
PointerConstraint* constraintOfResource(wl_resource* r) {
    return static_cast<PointerConstraint*>(wl_resource_get_user_data(r));
}

void constraintSetRegion(wl_client*, wl_resource* r, wl_resource* region) {
    PointerConstraint* c = constraintOfResource(r);
    if (!c) return;
    const Region* value = regionOf(region);
    c->region = value ? std::optional<Region>(*value) : std::nullopt;
}

void lockedSetHint(wl_client*, wl_resource*, wl_fixed_t, wl_fixed_t) {}

const struct zwp_locked_pointer_v1_interface kLockedImpl = {destroyRequest, lockedSetHint,
                                                            constraintSetRegion};
const struct zwp_confined_pointer_v1_interface kConfinedImpl = {destroyRequest, constraintSetRegion};

void createConstraint(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surfaceResource,
                      wl_resource* region, uint32_t lifetime, bool isLock) {
    Seat& seat = seatOf(r);
    Surface* surface = Surface::from(surfaceResource);
    if (seat.constraintOf(surface)) {
        wl_resource_post_error(r, ZWP_POINTER_CONSTRAINTS_V1_ERROR_ALREADY_CONSTRAINED,
                               "the surface already has a constraint");
        return;
    }
    const wl_interface* interface = isLock ? &zwp_locked_pointer_v1_interface : &zwp_confined_pointer_v1_interface;
    wl_resource* resource = wl_resource_create(client, interface, 1, id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* c = new PointerConstraint();
    c->resource = resource;
    c->surface = surface;
    c->isLock = isLock;
    c->isPersistent = lifetime == ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT;
    const Region* value = regionOf(region);
    if (value) c->region = *value;
    const void* impl = isLock ? static_cast<const void*>(&kLockedImpl) : static_cast<const void*>(&kConfinedImpl);
    wl_resource_set_implementation(resource, impl, c, [](wl_resource* res) {
        PointerConstraint* gone = constraintOfResource(res);
        Seat* owner = gone->surface ? &gone->surface->server().seat() : nullptr;
        if (owner) owner->removeConstraint(gone);
        if (gone->surface) wl_list_remove(&gone->surfaceDestroyed.link);
        delete gone;
    });
    c->surfaceDestroyed.notify = [](wl_listener* l, void*) {
        PointerConstraint* owner = wl_container_of(l, owner, surfaceDestroyed);
        wl_list_remove(&owner->surfaceDestroyed.link);
        owner->surface->server().seat().removeConstraint(owner);
        owner->surface = nullptr;
    };
    wl_resource_add_destroy_listener(surfaceResource, &c->surfaceDestroyed);
    seat.addConstraint(c);
}

void constraintsLock(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surface, wl_resource*,
                     wl_resource* region, uint32_t lifetime) {
    createConstraint(client, r, id, surface, region, lifetime, true);
}

void constraintsConfine(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surface, wl_resource*,
                        wl_resource* region, uint32_t lifetime) {
    createConstraint(client, r, id, surface, region, lifetime, false);
}

const struct zwp_pointer_constraints_v1_interface kConstraintsImpl = {destroyRequest, constraintsLock,
                                                                      constraintsConfine};

void bindConstraints(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_pointer_constraints_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kConstraintsImpl, data, nullptr);
}

// wp_cursor_shape_manager_v1: the client names the cursor and the compositor shows Android's own
// pointer for it, so a Linux window's pointer looks like the system's and follows its style.
void cursorShapeSetShape(wl_client* client, wl_resource* r, uint32_t, uint32_t shape) {
    if (shape < 1 || shape > kCursorShapeMax) {
        wl_resource_post_error(r, kCursorShapeInvalid, "invalid cursor shape %u", shape);
        return;
    }
    seatOf(r).onCursorShape(client, shape);
}

const struct wp_cursor_shape_device_v1_interface kCursorShapeDeviceImpl = {destroyRequest,
                                                                            cursorShapeSetShape};

void cursorShapeCreateDevice(wl_client* client, wl_resource* manager, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &wp_cursor_shape_device_v1_interface, wl_resource_get_version(manager), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kCursorShapeDeviceImpl, wl_resource_get_user_data(manager),
                                   nullptr);
}

void cursorShapeGetPointer(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    cursorShapeCreateDevice(client, r, id);
}

void cursorShapeGetTabletTool(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    cursorShapeCreateDevice(client, r, id);
}

const struct wp_cursor_shape_manager_v1_interface kCursorShapeManagerImpl = {
    destroyRequest, cursorShapeGetPointer, cursorShapeGetTabletTool};

void bindCursorShape(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &wp_cursor_shape_manager_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kCursorShapeManagerImpl, data, nullptr);
}

void appendKey(wl_array* keys, uint32_t key) {
    *static_cast<uint32_t*>(wl_array_add(keys, sizeof key)) = key;
}

}  // namespace

// ---- Seat ----

Seat::Seat(Server& server) : server_(server) {
    global_ = wl_global_create(server.display(), &wl_seat_interface, kSeatVersion, this, bindSeat);
    wl_global_create(server.display(), &zwp_relative_pointer_manager_v1_interface, kRelativePointerVersion,
                     this, bindRelativeManager);
    wl_global_create(server.display(), &zwp_pointer_constraints_v1_interface, kConstraintsVersion, this,
                     bindConstraints);
    wl_global_create(server.display(), &wp_cursor_shape_manager_v1_interface, kCursorShapeVersion, this,
                     bindCursorShape);
    xkbContext_ = xkb_context_new(XKB_CONTEXT_NO_DEFAULT_INCLUDES);
    setKeymap(buildKeymapText({}));
    gestures_ = std::make_unique<Gestures>(*this);
    tablet_ = std::make_unique<Tablet>(*this);
    textInput_ = std::make_unique<TextInput>(*this);
    inputMethod_ = std::make_unique<InputMethod>(*this);
    registerVirtualKeyboard(*this);
}

Seat::~Seat() {
    for (CursorRole* cursor : cursors_) cursor->surface()->clearRole(cursor);
    for (CursorRole* cursor : cursors_) delete cursor;
    if (xkbState_) xkb_state_unref(xkbState_);
    if (xkbKeymap_) xkb_keymap_unref(xkbKeymap_);
    if (xkbContext_) xkb_context_unref(xkbContext_);
    if (keymapFd_ >= 0) close(keymapFd_);
}

template <typename F>
void Seat::forPointers(wl_client* client, F send) {
    for (wl_resource* r : pointers_) {
        if (wl_resource_get_client(r) == client) send(r);
    }
}

template <typename F>
void Seat::forKeyboards(wl_client* client, F send) {
    for (wl_resource* r : keyboards_) {
        if (wl_resource_get_client(r) == client) send(r);
    }
}

template <typename F>
void Seat::forTouches(wl_client* client, F send) {
    for (wl_resource* r : touches_) {
        if (wl_resource_get_client(r) == client) send(r);
    }
}

void Seat::addPointer(wl_resource* r) {
    pointers_.push_back(r);
    if (pointerFocus_ && pointerFocus_->client() == wl_resource_get_client(r)) {
        wl_pointer_send_enter(r, server_.nextSerial(), pointerFocus_->resource(),
                              wl_fixed_from_double(pointerX_), wl_fixed_from_double(pointerY_));
        if (wl_resource_get_version(r) >= WL_POINTER_FRAME_SINCE_VERSION) wl_pointer_send_frame(r);
    }
}

void Seat::addKeyboard(wl_resource* r) {
    keyboards_.push_back(r);
    wl_keyboard_send_keymap(r, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, keymapFd_, keymapSize_);
    if (wl_resource_get_version(r) >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) {
        wl_keyboard_send_repeat_info(r, server_.config().repeatRate, server_.config().repeatDelayMs);
    }
    if (keyboardFocus_ && keyboardFocus_->client() == wl_resource_get_client(r)) {
        wl_array keys;
        wl_array_init(&keys);
        for (uint32_t key : pressedKeys_) appendKey(&keys, key);
        wl_keyboard_send_enter(r, server_.nextSerial(), keyboardFocus_->resource(), &keys);
        wl_array_release(&keys);
        wl_keyboard_send_modifiers(r, server_.nextSerial(), mods_[0], mods_[1], mods_[2], mods_[3]);
    }
}

void Seat::sendRepeatInfo() {
    for (wl_resource* r : keyboards_) {
        if (wl_resource_get_version(r) < WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) continue;
        wl_keyboard_send_repeat_info(r, server_.config().repeatRate, server_.config().repeatDelayMs);
    }
}

void Seat::addRelativePointer(wl_resource* r) { relativePointers_.push_back(r); }
void Seat::addTouch(wl_resource* r) { touches_.push_back(r); }
void Seat::addSeat(wl_resource* r) { seats_.push_back(r); }

void Seat::removeResource(wl_resource* r) {
    std::erase(pointers_, r);
    std::erase(keyboards_, r);
    std::erase(relativePointers_, r);
    std::erase(touches_, r);
    std::erase(seats_, r);
}

uint32_t Seat::capabilities() const {
    uint32_t touch = hasTouchScreen_ ? WL_SEAT_CAPABILITY_TOUCH : 0;
    return WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD | touch;
}

void Seat::setInputDevices(bool hasTouchScreen, bool hasStylus) {
    tablet_->setPresent(hasStylus);
    if (hasTouchScreen == hasTouchScreen_) return;
    hasTouchScreen_ = hasTouchScreen;
    for (wl_resource* r : seats_) wl_seat_send_capabilities(r, capabilities());
}

void Seat::addConstraint(PointerConstraint* c) {
    constraints_.push_back(c);
    updateConstraint();
}

void Seat::removeConstraint(PointerConstraint* c) {
    if (activeConstraint_ == c) {
        activeConstraint_ = nullptr;
        unlockWindow();
    }
    std::erase(constraints_, c);
}

PointerConstraint* Seat::constraintOf(const Surface* surface) const {
    auto found = std::find_if(constraints_.begin(), constraints_.end(),
                              [surface](PointerConstraint* c) { return c->surface == surface; });
    return found == constraints_.end() ? nullptr : *found;
}

bool Seat::setKeymap(const std::string& text) {
    xkb_keymap* keymap = xkb_keymap_new_from_string(xkbContext_, text.c_str(), XKB_KEYMAP_FORMAT_TEXT_V1,
                                                    XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!keymap) return false;
    char* serialized = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    uint32_t size = uint32_t(std::strlen(serialized) + 1);
    int fd = memfd_create("pc-wayland-keymap", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    bool written = fd >= 0 && write(fd, serialized, size) == ssize_t(size);
    free(serialized);
    if (!written) {
        if (fd >= 0) close(fd);
        xkb_keymap_unref(keymap);
        return false;
    }
    fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    if (xkbState_) xkb_state_unref(xkbState_);
    if (xkbKeymap_) xkb_keymap_unref(xkbKeymap_);
    if (keymapFd_ >= 0) close(keymapFd_);
    xkbKeymap_ = keymap;
    xkbState_ = xkb_state_new(keymap);
    keymapFd_ = fd;
    keymapSize_ = size;
    keymapOwner_ = nullptr;
    std::fill(std::begin(mods_), std::end(mods_), 0);
    for (wl_resource* r : keyboards_) {
        wl_keyboard_send_keymap(r, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, keymapFd_, keymapSize_);
    }
    if (inputMethod_) inputMethod_->onKeymapChanged();
    return true;
}

Seat::Hit Seat::hitTest(Window& window, double x, double y) const {
    std::vector<TreeEntry> tree = window.tree();
    for (auto it = tree.rbegin(); it != tree.rend(); ++it) {
        if (!it->isVisible) continue;
        double localX = x - it->windowX;
        double localY = y - it->windowY;
        if (it->surface->acceptsInput(localX, localY)) return {it->surface, localX, localY};
    }
    return {};
}

std::optional<Seat::Hit> Seat::localTo(Window& window, Surface* surface, double xPx, double yPx) const {
    std::vector<TreeEntry> tree = window.tree();
    auto found = std::find_if(tree.begin(), tree.end(), [surface](const TreeEntry& e) { return e.surface == surface; });
    if (found == tree.end()) return std::nullopt;
    double density = server_.densityOf(window);
    return Hit{surface, xPx / density - found->windowX, yPx / density - found->windowY};
}

void Seat::setPointerFocus(Window* window, const Hit& hit) {
    if (hit.surface == pointerFocus_) return;
    if (pointerFocus_) {
        wl_client* old = pointerFocus_->client();
        uint32_t serial = server_.nextSerial();
        forPointers(old, [&](wl_resource* r) { wl_pointer_send_leave(r, serial, pointerFocus_->resource()); });
        sendPointerFrame(old);
    }
    pointerFocus_ = hit.surface;
    pointerWindow_ = window ? window->id() : 0;
    if (pointerFocus_) {
        uint32_t serial = server_.nextSerial();
        forPointers(pointerFocus_->client(), [&](wl_resource* r) {
            wl_pointer_send_enter(r, serial, pointerFocus_->resource(), wl_fixed_from_double(hit.x),
                                  wl_fixed_from_double(hit.y));
        });
    }
    updateConstraint();
}

void Seat::sendPointerFrame(wl_client* client) {
    forPointers(client, [](wl_resource* r) {
        if (wl_resource_get_version(r) >= WL_POINTER_FRAME_SINCE_VERSION) wl_pointer_send_frame(r);
    });
}

void Seat::pointerMotion(WindowId id, double xPx, double yPx, uint32_t timeMs) {
    Window* window = server_.findWindow(id);
    if (!window) return;
    // A window under a modal dialog gets no pointer.
    if (server_.isBlockedByModal(id)) return setPointerFocus(nullptr, {});
    double density = server_.densityOf(*window);
    Hit hit = hitTest(*window, xPx / density, yPx / density);
    setPointerFocus(window, hit);
    if (!pointerFocus_) return;
    // A locked pointer stays where it was: the client gets only relative motion.
    if (activeConstraint_ && activeConstraint_->isLock) return;
    pointerX_ = hit.x;
    pointerY_ = hit.y;
    forPointers(pointerFocus_->client(), [&](wl_resource* r) {
        wl_pointer_send_motion(r, timeMs, wl_fixed_from_double(hit.x), wl_fixed_from_double(hit.y));
    });
    sendPointerFrame(pointerFocus_->client());
    updateConstraint();
}

bool Seat::isInsideGrab(Surface* surface) const {
    return std::any_of(grabs_.begin(), grabs_.end(), [surface](XdgPopup* popup) {
        return popup->xdg() && popup->xdg()->surface() && surface &&
               popup->xdg()->surface()->isAncestorOf(surface);
    });
}

bool Seat::hasGrabIn(const Window& window) const {
    return std::any_of(grabs_.begin(), grabs_.end(), [&window](XdgPopup* popup) {
        return popup->xdg() && popup->xdg()->windowOf() == &window;
    });
}

void Seat::dismissGrabs() {
    std::vector<XdgPopup*> grabs = grabs_;
    for (auto it = grabs.rbegin(); it != grabs.rend(); ++it) (*it)->dismiss();
    grabs_.clear();
    updateKeyboardFocus();
}

void Seat::pointerButton(WindowId id, uint32_t button, bool isPressed, uint32_t timeMs) {
    auto swallowed = std::find(swallowedButtons_.begin(), swallowedButtons_.end(), button);
    if (!isPressed && swallowed != swallowedButtons_.end()) {
        swallowedButtons_.erase(swallowed);
        return;
    }
    if (isPressed && server_.raiseModalOf(id)) return;
    if (isPressed && !grabs_.empty() && !isInsideGrab(pointerFocus_)) {
        dismissGrabs();
        swallowedButtons_.push_back(button);
        return;
    }
    if (!pointerFocus_ || pointerWindow_ != id) return;
    uint32_t serial = server_.nextSerial();
    uint32_t state = isPressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
    forPointers(pointerFocus_->client(), [&](wl_resource* r) { wl_pointer_send_button(r, serial, timeMs, button, state); });
    sendPointerFrame(pointerFocus_->client());
}

void Seat::pointerAxis(WindowId id, uint32_t axis, double value, int32_t value120, uint32_t source,
                       uint32_t timeMs) {
    if (!pointerFocus_ || pointerWindow_ != id || server_.isBlockedByModal(id)) return;
    forPointers(pointerFocus_->client(), [&](wl_resource* r) {
        int version = wl_resource_get_version(r);
        if (version >= WL_POINTER_AXIS_SOURCE_SINCE_VERSION) wl_pointer_send_axis_source(r, source);
        if (value120 && version >= WL_POINTER_AXIS_VALUE120_SINCE_VERSION) {
            wl_pointer_send_axis_value120(r, axis, value120);
        } else if (value120 && version >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION) {
            wl_pointer_send_axis_discrete(r, axis, value120 / 120);
        }
        wl_pointer_send_axis(r, timeMs, axis, wl_fixed_from_double(value));
    });
    sendPointerFrame(pointerFocus_->client());
}

// Both axes in one frame: Chromium 156 starts a fling at every frame with a stop, so a second frame,
// with no motion left to measure, replaces the fling with one of no speed.
void Seat::pointerScrollStop(WindowId id, uint32_t source, uint32_t timeMs) {
    if (!pointerFocus_ || pointerWindow_ != id) return;
    forPointers(pointerFocus_->client(), [&](wl_resource* r) {
        int version = wl_resource_get_version(r);
        if (version < WL_POINTER_AXIS_STOP_SINCE_VERSION) return;
        wl_pointer_send_axis_source(r, source);
        wl_pointer_send_axis_stop(r, timeMs, WL_POINTER_AXIS_VERTICAL_SCROLL);
        wl_pointer_send_axis_stop(r, timeMs, WL_POINTER_AXIS_HORIZONTAL_SCROLL);
    });
    sendPointerFrame(pointerFocus_->client());
}

void Seat::pointerLeave(WindowId id) {
    if (pointerWindow_ != id) return;
    setPointerFocus(nullptr, {});
}

void Seat::relativeMotion(WindowId id, double dx, double dy, double dxRaw, double dyRaw, uint64_t timeUs) {
    if (!pointerFocus_ || pointerWindow_ != id) return;
    wl_client* client = pointerFocus_->client();
    double density = server_.densityOf(id);
    for (wl_resource* r : relativePointers_) {
        if (wl_resource_get_client(r) != client) continue;
        zwp_relative_pointer_v1_send_relative_motion(
            r, uint32_t(timeUs >> 32), uint32_t(timeUs), wl_fixed_from_double(dx / density),
            wl_fixed_from_double(dy / density), wl_fixed_from_double(dxRaw / density),
            wl_fixed_from_double(dyRaw / density));
    }
    sendPointerFrame(client);
}

void Seat::sendModifiers(wl_client* client) {
    uint32_t serial = server_.nextSerial();
    forKeyboards(client, [&](wl_resource* r) {
        wl_keyboard_send_modifiers(r, serial, mods_[0], mods_[1], mods_[2], mods_[3]);
    });
}

// The keysym the key makes now and the modifier bits (X11's) the screen reader sees with it.
bool Seat::isKeyTakenByMonitor(WindowId id, uint32_t evdevCode, bool isPressed) {
    auto taken = std::find(takenKeys_.begin(), takenKeys_.end(), evdevCode);
    Window* window = server_.findWindow(id);
    if (!window || window->container.empty() || !xkbState_) return false;
    if (isPressed && taken != takenKeys_.end()) return true;  // a repeat of a key it has
    const KeyGrabs* grabs = server_.keyGrabsOf(window->container);
    bool isTaken = taken != takenKeys_.end();
    xkb_keysym_t keysym = xkb_state_key_get_one_sym(xkbState_, evdevCode + 8);
    uint32_t state = xkb_state_serialize_mods(xkbState_, XKB_STATE_MODS_EFFECTIVE);
    if (isPressed && grabs) isTaken = grabs->takesPress(keysym, state, !heldMonitorKeys_.empty());
    bool isWatched = grabs && grabs->isWatching;
    if (!isTaken && !isWatched) return false;
    if (isTaken && isPressed) takenKeys_.push_back(evdevCode);
    if (isTaken && isPressed && grabs->isModifier(keysym)) heldMonitorKeys_.push_back(evdevCode);
    if (isTaken && !isPressed) {
        takenKeys_.erase(taken);
        std::erase(heldMonitorKeys_, evdevCode);
    }
    KeyReport report;
    report.isReleased = !isPressed;
    report.state = state;
    report.keysym = keysym;
    report.unichar = xkb_keysym_to_utf32(keysym);
    report.keycode = uint16_t(evdevCode + 8);
    server_.scene().onKeyMonitor(window->container, report);
    // A watcher only hears the key: the app gets it unless a grab took it.
    return isTaken;
}

void Seat::key(WindowId id, uint32_t evdevCode, bool isPressed, uint32_t timeMs) {
    // Before the key changes any state: what a screen reader takes never reaches the app or the modifiers.
    if (isKeyTakenByMonitor(id, evdevCode, isPressed)) return;
    auto known = std::find(pressedKeys_.begin(), pressedKeys_.end(), evdevCode);
    if (isPressed == (known != pressedKeys_.end())) return;
    if (isPressed) pressedKeys_.push_back(evdevCode);
    if (!isPressed) pressedKeys_.erase(known);
    xkb_state_update_key(xkbState_, evdevCode + 8, isPressed ? XKB_KEY_DOWN : XKB_KEY_UP);
    uint32_t mods[4] = {
        xkb_state_serialize_mods(xkbState_, XKB_STATE_MODS_DEPRESSED),
        xkb_state_serialize_mods(xkbState_, XKB_STATE_MODS_LATCHED),
        xkb_state_serialize_mods(xkbState_, XKB_STATE_MODS_LOCKED),
        xkb_state_serialize_layout(xkbState_, XKB_STATE_LAYOUT_EFFECTIVE),
    };
    bool modsChanged = std::memcmp(mods, mods_, sizeof mods) != 0;
    std::memcpy(mods_, mods, sizeof mods);
    if (!keyboardFocus_ || keyboardWindow_ != id || server_.isBlockedByModal(id)) return;
    uint32_t state = isPressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
    // An input method that grabbed the keyboard gets the keys instead of the app.
    if (inputMethod_->sendGrabKey(timeMs, evdevCode, state, modsChanged)) return;
    restoreKeymap();
    uint32_t serial = server_.nextSerial();
    forKeyboards(keyboardFocus_->client(), [&](wl_resource* r) { wl_keyboard_send_key(r, serial, timeMs, evdevCode, state); });
    if (modsChanged) sendModifiers(keyboardFocus_->client());
}

void Seat::sendImeKeys(uint32_t backspaces, uint32_t deletes) {
    if (!keyboardFocus_) return;
    restoreKeymap();
    wl_client* client = keyboardFocus_->client();
    auto tap = [&](uint32_t code) {
        if (std::find(pressedKeys_.begin(), pressedKeys_.end(), code) != pressedKeys_.end()) return;
        uint32_t now = server_.nowMs();
        for (uint32_t state : {WL_KEYBOARD_KEY_STATE_PRESSED, WL_KEYBOARD_KEY_STATE_RELEASED}) {
            uint32_t serial = server_.nextSerial();
            forKeyboards(client, [&](wl_resource* r) { wl_keyboard_send_key(r, serial, now, code, state); });
        }
    };
    for (uint32_t i = 0; i < backspaces; i++) tap(kEvdevBackspace);
    for (uint32_t i = 0; i < deletes; i++) tap(kEvdevDelete);
}

// ---- virtual keyboards ----

// The focused client holds [owner]'s keymap from now on.
void Seat::useVirtualKeymap(const void* owner, int fd, uint32_t size) {
    if (keymapOwner_ == owner) return;
    keymapOwner_ = owner;
    for (wl_resource* r : keyboards_) wl_keyboard_send_keymap(r, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
}

void Seat::virtualKeymapChanged(const void* owner, int fd, uint32_t size) {
    if (keymapOwner_ != owner) return;
    for (wl_resource* r : keyboards_) wl_keyboard_send_keymap(r, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
}

void Seat::virtualKey(const void* owner, int fd, uint32_t size, uint32_t timeMs, uint32_t evdevCode, uint32_t state) {
    if (!keyboardFocus_) return;
    useVirtualKeymap(owner, fd, size);
    uint32_t serial = server_.nextSerial();
    forKeyboards(keyboardFocus_->client(), [&](wl_resource* r) { wl_keyboard_send_key(r, serial, timeMs, evdevCode, state); });
}

void Seat::virtualModifiers(const void* owner, int fd, uint32_t size, uint32_t depressed, uint32_t latched,
                            uint32_t locked, uint32_t group) {
    if (!keyboardFocus_) return;
    useVirtualKeymap(owner, fd, size);
    uint32_t serial = server_.nextSerial();
    forKeyboards(keyboardFocus_->client(), [&](wl_resource* r) {
        wl_keyboard_send_modifiers(r, serial, depressed, latched, locked, group);
    });
}

void Seat::releaseVirtualKeyboard(const void* owner) {
    if (keymapOwner_ == owner) restoreKeymap();
}

// The clients get the seat's keymap and modifiers back after a virtual keyboard's.
void Seat::restoreKeymap() {
    if (!keymapOwner_) return;
    keymapOwner_ = nullptr;
    for (wl_resource* r : keyboards_) wl_keyboard_send_keymap(r, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, keymapFd_, keymapSize_);
    if (keyboardFocus_) sendModifiers(keyboardFocus_->client());
}

namespace {

constexpr uint32_t kKeyLeftShift = 42;
constexpr uint32_t kKeyRightAlt = 100;  // AltGr (ISO_Level3_Shift) in a layout with a third level
constexpr uint32_t kMaxLevels = 4;
// What each level needs held: none, Shift, AltGr, both (core/keymap.cc's FOUR_LEVEL types).
const std::vector<uint32_t> kLevelModifiers[kMaxLevels] = {
    {}, {kKeyLeftShift}, {kKeyRightAlt}, {kKeyLeftShift, kKeyRightAlt},
};

}  // namespace

bool Seat::isInjectionTarget(const std::string& container) const {
    Window* window = server_.findWindow(keyboardWindow_);
    return keyboardFocus_ && window && !container.empty() && window->container == container;
}

// Presses only reach a window of the session's own container; a release always goes, so nothing stays down.
void Seat::injectKey(const std::string& container, uint64_t source, uint32_t evdevCode, bool isPressed) {
    auto entry = injectedKeys_.find(source);
    bool isHeld = entry != injectedKeys_.end() &&
                  std::find(entry->second.begin(), entry->second.end(), evdevCode) != entry->second.end();
    if (isPressed == isHeld) return;
    if (isPressed && !isInjectionTarget(container)) return;
    std::vector<uint32_t>& held = injectedKeys_[source];
    if (isPressed) held.push_back(evdevCode);
    if (!isPressed) std::erase(held, evdevCode);
    if (held.empty()) injectedKeys_.erase(source);
    key(keyboardWindow_, evdevCode, isPressed, server_.nowMs());
}

bool Seat::findKeysym(uint32_t keysym, uint32_t& evdevCode, uint32_t& level) const {
    if (!xkbKeymap_ || !xkbState_) return false;
    xkb_keycode_t last = xkb_keymap_max_keycode(xkbKeymap_);
    for (xkb_keycode_t keycode = xkb_keymap_min_keycode(xkbKeymap_); keycode <= last; keycode++) {
        if (keycode < 8) continue;
        xkb_layout_index_t layout = xkb_state_key_get_layout(xkbState_, keycode);
        if (layout == XKB_LAYOUT_INVALID) continue;
        xkb_level_index_t levels = std::min<xkb_level_index_t>(xkb_keymap_num_levels_for_key(xkbKeymap_, keycode, layout), kMaxLevels);
        for (xkb_level_index_t at = 0; at < levels; at++) {
            const xkb_keysym_t* syms = nullptr;
            int count = xkb_keymap_key_get_syms_by_level(xkbKeymap_, keycode, layout, at, &syms);
            if (count < 1 || syms[0] != keysym) continue;
            evdevCode = keycode - 8;
            level = at;
            return true;
        }
    }
    return false;
}

void Seat::injectKeysym(const std::string& container, uint64_t source, uint32_t keysym, bool isPressed) {
    auto id = std::make_pair(source, keysym);
    auto typed = injectedKeysyms_.find(id);
    if (!isPressed && typed != injectedKeysyms_.end()) {
        InjectedKeysym done = std::move(typed->second);
        injectedKeysyms_.erase(typed);
        injectKey(container, source, done.evdevCode, false);
        for (auto it = done.modifiers.rbegin(); it != done.modifiers.rend(); ++it) injectKey(container, source, *it, false);
        return;
    }
    if (!isPressed || typed != injectedKeysyms_.end() || !isInjectionTarget(container)) return;
    InjectedKeysym next;
    uint32_t level = 0;
    if (!findKeysym(keysym, next.evdevCode, level)) return;
    for (uint32_t modifier : kLevelModifiers[level]) {
        if (std::find(pressedKeys_.begin(), pressedKeys_.end(), modifier) != pressedKeys_.end()) continue;
        injectKey(container, source, modifier, true);
        next.modifiers.push_back(modifier);
    }
    injectKey(container, source, next.evdevCode, true);
    injectedKeysyms_[id] = std::move(next);
}

void Seat::releaseInjected(uint64_t source) {
    for (auto it = injectedKeysyms_.begin(); it != injectedKeysyms_.end();) {
        it = it->first.first == source ? injectedKeysyms_.erase(it) : std::next(it);
    }
    auto held = injectedKeys_.find(source);
    if (held == injectedKeys_.end()) return;
    std::vector<uint32_t> keys = held->second;
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) injectKey({}, source, *it, false);
}

void Seat::setKeyboardFocus(WindowId id, bool isFocused) {
    if (isFocused) keyboardWindow_ = id;
    if (!isFocused && keyboardWindow_ == id) keyboardWindow_ = 0;
    updateKeyboardFocus();
    updateConstraint();
    server_.shortcutsInhibit().refresh();
}

void Seat::updateKeyboardFocus() {
    Window* window = server_.findWindow(keyboardWindow_);
    Surface* target = window && window->isMapped() ? window->surface() : nullptr;
    for (XdgPopup* popup : grabs_) {
        if (popup->xdg() && popup->xdg()->windowOf() == window && popup->xdg()->surface()) {
            target = popup->xdg()->surface();
        }
    }
    setKeyboardSurface(target);
}

void Seat::setKeyboardSurface(Surface* surface) {
    if (surface == keyboardFocus_) return;
    if (keyboardFocus_) {
        uint32_t serial = server_.nextSerial();
        forKeyboards(keyboardFocus_->client(), [&](wl_resource* r) {
            wl_keyboard_send_leave(r, serial, keyboardFocus_->resource());
        });
    }
    keyboardFocus_ = surface;
    if (!keyboardFocus_) textInput_->setFocus(nullptr, 0);
    if (!keyboardFocus_) return server_.selection().onKeyboardFocus(nullptr);
    wl_array keys;
    wl_array_init(&keys);
    for (uint32_t key : pressedKeys_) appendKey(&keys, key);
    uint32_t serial = server_.nextSerial();
    forKeyboards(keyboardFocus_->client(), [&](wl_resource* r) {
        wl_keyboard_send_enter(r, serial, keyboardFocus_->resource(), &keys);
    });
    wl_array_release(&keys);
    sendModifiers(keyboardFocus_->client());
    // After wl_keyboard.enter, as the protocol wants.
    server_.selection().onKeyboardFocus(keyboardFocus_->client());
    textInput_->setFocus(keyboardFocus_, keyboardWindow_);
}

void Seat::addPopupGrab(XdgPopup& popup) {
    grabs_.push_back(&popup);
    updateKeyboardFocus();
}

void Seat::onPopupUnmapped(XdgPopup& popup) {
    auto found = std::find(grabs_.begin(), grabs_.end(), &popup);
    if (found == grabs_.end()) return;
    grabs_.erase(found);
    updateKeyboardFocus();
}

void Seat::onSurfaceGone(Surface& surface) {
    gestures_->onSurfaceGone(surface);
    tablet_->onSurfaceGone(surface);
    textInput_->onSurfaceGone(surface);
    server_.dnd().onSurfaceGone(surface);
    for (TouchPoint& point : touchPoints_) {
        if (!point.surface || !surface.isAncestorOf(point.surface)) continue;
        point.surface = nullptr;
        point.isSwallowed = true;
    }
    if (pointerFocus_ && surface.isAncestorOf(pointerFocus_)) {
        pointerFocus_ = nullptr;
        pointerWindow_ = 0;
        updateConstraint();
    }
    if (keyboardFocus_ && surface.isAncestorOf(keyboardFocus_)) {
        keyboardFocus_ = nullptr;
        server_.selection().onKeyboardFocus(nullptr);
        server_.shortcutsInhibit().refresh();
    }
}

void Seat::setCursorSurface(wl_client* client, WindowId window, wl_resource* errorTarget, uint32_t roleError,
                            wl_resource* surfaceResource, int32_t hotspotX, int32_t hotspotY) {
    if (!surfaceResource) {
        server_.scene().onCursor(window, std::nullopt);
        return;
    }
    Surface* surface = Surface::from(surfaceResource);
    // No RTTI on Android: the role name tells whether the surface already is this cursor.
    auto* cursor = surface->roleName() == "wl_pointer-cursor"
                           ? static_cast<CursorRole*>(surface->role())
                           : nullptr;
    if (!cursor) {
        cursor = new CursorRole(*this, *surface);
        if (!surface->assignRole("wl_pointer-cursor", cursor, errorTarget, roleError)) {
            delete cursor;
            return;
        }
        cursors_.push_back(cursor);
    }
    cursor->setHotspot(hotspotX, hotspotY);
    onCursorCommitted(*cursor);
    // A tablet tool's cursor: the window under the pen, which the pointer may not be over.
    bool isPointerCursor = pointerFocus_ && pointerFocus_->client() == client && pointerWindow_ == window;
    if (!isPointerCursor) server_.scene().onCursor(window, cursor->image());
}

void Seat::onCursorCommitted(CursorRole& cursor) {
    ResourceList callbacks;
    cursor.surface()->moveFrameCallbacksTo(callbacks);
    uint32_t now = server_.nowMs();
    callbacks.consume([now](wl_resource* r) { wl_callback_send_done(r, now); });
    cursor.surface()->markBufferCopied();
    if (!pointerFocus_ || pointerFocus_->client() != cursor.surface()->client()) return;
    server_.scene().onCursor(pointerWindow_, cursor.image());
}

void Seat::onCursorShape(wl_client* client, uint32_t shape) {
    if (!pointerFocus_ || pointerFocus_->client() != client) return;
    CursorImage image;
    image.shape = shape;
    server_.scene().onCursor(pointerWindow_, image);
}

void Seat::onConstraintChanged() { updateConstraint(); }

void Seat::updateConstraint() {
    PointerConstraint* wanted = pointerFocus_ ? constraintOf(pointerFocus_) : nullptr;
    bool isEligible = wanted && wanted->isLock && !wanted->isUsedUp && pointerWindow_ == keyboardWindow_ &&
                      (!wanted->region || wanted->region->contains(pointerX_, pointerY_));
    PointerConstraint* next = isEligible ? wanted : nullptr;
    if (next == activeConstraint_) return;
    if (activeConstraint_) {
        activeConstraint_->isActive = false;
        activeConstraint_->isUsedUp = !activeConstraint_->isPersistent;
        zwp_locked_pointer_v1_send_unlocked(activeConstraint_->resource);
        unlockWindow();
    }
    activeConstraint_ = next;
    if (!next) return;
    next->isActive = true;
    zwp_locked_pointer_v1_send_locked(next->resource);
    lockedWindow_ = pointerWindow_;
    server_.scene().onPointerLock(lockedWindow_, true);
}

// The window that took the lock, even when the pointer has already left it (pointerWindow_ is 0 then).
void Seat::unlockWindow() {
    if (!lockedWindow_) return;
    server_.scene().onPointerLock(lockedWindow_, false);
    lockedWindow_ = 0;
}

// ---- touch ----

bool Seat::hasTouch(wl_client* client) const {
    return std::any_of(touches_.begin(), touches_.end(),
                       [client](wl_resource* r) { return wl_resource_get_client(r) == client; });
}

Seat::TouchPoint* Seat::findTouch(WindowId window, int32_t id) {
    auto found = std::find_if(touchPoints_.begin(), touchPoints_.end(),
                              [&](const TouchPoint& p) { return p.window == window && p.id == id; });
    return found == touchPoints_.end() ? nullptr : &*found;
}

void Seat::markTouchFrame(wl_client* client) {
    if (std::find(touchFrameClients_.begin(), touchFrameClients_.end(), client) != touchFrameClients_.end()) return;
    touchFrameClients_.push_back(client);
}

void Seat::sendTouchDown(const TouchPoint& point, const Hit& hit, uint32_t timeMs) {
    wl_client* client = hit.surface->client();
    uint32_t serial = server_.nextSerial();
    forTouches(client, [&](wl_resource* r) {
        wl_touch_send_down(r, serial, timeMs, hit.surface->resource(), point.id, wl_fixed_from_double(hit.x),
                           wl_fixed_from_double(hit.y));
    });
    markTouchFrame(client);
}

void Seat::touchDown(WindowId id, int32_t touchId, double xPx, double yPx, uint32_t timeMs) {
    Window* window = server_.findWindow(id);
    if (!window || findTouch(id, touchId) || server_.raiseModalOf(id)) return;
    double density = server_.densityOf(*window);
    Hit hit = hitTest(*window, xPx / density, yPx / density);
    if (!hit.surface) return;
    bool isEmulating = std::any_of(touchPoints_.begin(), touchPoints_.end(),
                                   [](const TouchPoint& p) { return p.isEmulated && !p.isSwallowed; });
    TouchPoint point{touchId, id, hit.surface, !hasTouch(hit.surface->client())};
    // A second finger on a client without wl_touch has no pointer to drive.
    point.isSwallowed = point.isEmulated && isEmulating;
    touchPoints_.push_back(point);
    TouchPoint& added = touchPoints_.back();
    if (added.isSwallowed) return;
    if (added.isEmulated) {
        pointerMotion(id, xPx, yPx, timeMs);
        pointerButton(id, kButtonLeft, true, timeMs);
        return;
    }
    if (!grabs_.empty() && !isInsideGrab(hit.surface)) {
        dismissGrabs();
        added.isSwallowed = true;
        return;
    }
    sendTouchDown(added, hit, timeMs);
}

void Seat::touchMotion(WindowId id, int32_t touchId, double xPx, double yPx, uint32_t timeMs) {
    TouchPoint* point = findTouch(id, touchId);
    if (!point || point->isSwallowed) return;
    if (point->isEmulated) return pointerMotion(id, xPx, yPx, timeMs);
    Window* window = server_.findWindow(id);
    std::optional<Hit> local = window ? localTo(*window, point->surface, xPx, yPx) : std::nullopt;
    if (!local) return;
    forTouches(point->surface->client(), [&](wl_resource* r) {
        wl_touch_send_motion(r, timeMs, touchId, wl_fixed_from_double(local->x), wl_fixed_from_double(local->y));
    });
    markTouchFrame(point->surface->client());
}

void Seat::touchUp(WindowId id, int32_t touchId, uint32_t timeMs) {
    TouchPoint* point = findTouch(id, touchId);
    if (!point) return;
    TouchPoint ended = *point;
    std::erase_if(touchPoints_, [&](const TouchPoint& p) { return p.window == id && p.id == touchId; });
    if (ended.isSwallowed) return;
    if (ended.isEmulated) return pointerButton(id, kButtonLeft, false, timeMs);
    uint32_t serial = server_.nextSerial();
    forTouches(ended.surface->client(), [&](wl_resource* r) { wl_touch_send_up(r, serial, timeMs, touchId); });
    markTouchFrame(ended.surface->client());
}

void Seat::touchFrame() {
    for (wl_client* client : touchFrameClients_) forTouches(client, wl_touch_send_frame);
    touchFrameClients_.clear();
}

// wl_touch.cancel ends every finger of the client, so its fingers on other windows go too.
void Seat::touchCancel(WindowId id) {
    std::vector<wl_client*> cancelled;
    for (const TouchPoint& point : touchPoints_) {
        if (point.window != id || point.isSwallowed) continue;
        if (point.isEmulated) {
            pointerButton(id, kButtonLeft, false, server_.nowMs());
            continue;
        }
        if (std::find(cancelled.begin(), cancelled.end(), point.surface->client()) == cancelled.end())
            cancelled.push_back(point.surface->client());
    }
    std::erase_if(touchPoints_, [&](const TouchPoint& p) {
        bool isCancelled = p.surface && std::find(cancelled.begin(), cancelled.end(), p.surface->client()) != cancelled.end();
        return p.window == id || (isCancelled && !p.isEmulated);
    });
    for (wl_client* client : cancelled) forTouches(client, wl_touch_send_cancel);
    std::erase_if(touchFrameClients_, [&](wl_client* c) { return std::find(cancelled.begin(), cancelled.end(), c) != cancelled.end(); });
}

}  // namespace pcwl
