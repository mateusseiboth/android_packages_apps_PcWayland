#include "wl/gestures.h"

#include <algorithm>

#include "pointer-gestures-unstable-v1-server-protocol.h"
#include "wl/seat.h"
#include "wl/server.h"
#include "wl/surface.h"

namespace pcwl {
namespace {

constexpr uint32_t kGesturesVersion = 3;

using BeginSend = void (*)(wl_resource*, uint32_t serial, uint32_t time, wl_resource* surface, uint32_t fingers);
using EndSend = void (*)(wl_resource*, uint32_t serial, uint32_t time, int32_t cancelled);

// Indexed by GestureKind.
const BeginSend kBegins[] = {zwp_pointer_gesture_swipe_v1_send_begin, zwp_pointer_gesture_pinch_v1_send_begin,
                             zwp_pointer_gesture_hold_v1_send_begin};
const EndSend kEnds[] = {zwp_pointer_gesture_swipe_v1_send_end, zwp_pointer_gesture_pinch_v1_send_end,
                         zwp_pointer_gesture_hold_v1_send_end};
const wl_interface* const kInterfaces[] = {&zwp_pointer_gesture_swipe_v1_interface,
                                           &zwp_pointer_gesture_pinch_v1_interface,
                                           &zwp_pointer_gesture_hold_v1_interface};

size_t indexOf(GestureKind kind) { return static_cast<size_t>(kind); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

// The three gesture objects have only a destroy request: one table serves them all.
const struct zwp_pointer_gesture_swipe_v1_interface kGestureImpl = {destroyRequest};

void removeGesture(wl_resource* r) {
    auto* gestures = static_cast<Gestures*>(wl_resource_get_user_data(r));
    if (gestures) gestures->remove(r);
}

void createGesture(wl_client* client, wl_resource* manager, uint32_t id, GestureKind kind) {
    wl_resource* resource =
        wl_resource_create(client, kInterfaces[indexOf(kind)], wl_resource_get_version(manager), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* gestures = static_cast<Gestures*>(wl_resource_get_user_data(manager));
    wl_resource_set_implementation(resource, &kGestureImpl, gestures, removeGesture);
    gestures->add(kind, resource);
}

void getSwipe(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    createGesture(client, r, id, GestureKind::Swipe);
}

void getPinch(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    createGesture(client, r, id, GestureKind::Pinch);
}

void getHold(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    createGesture(client, r, id, GestureKind::Hold);
}

const struct zwp_pointer_gestures_v1_interface kManagerImpl = {getSwipe, getPinch, destroyRequest, getHold};

void bindManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_pointer_gestures_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kManagerImpl, data, nullptr);
}

}  // namespace

Gestures::Gestures(Seat& seat) : seat_(seat) {
    wl_global_create(seat.server().display(), &zwp_pointer_gestures_v1_interface, kGesturesVersion, this,
                     bindManager);
}

void Gestures::add(GestureKind kind, wl_resource* r) { resources_[indexOf(kind)].push_back(r); }

void Gestures::remove(wl_resource* r) {
    for (auto& resources : resources_) std::erase(resources, r);
}

template <typename F>
void Gestures::forActive(WindowId window, GestureKind kind, F send) {
    const Active& active = active_[indexOf(kind)];
    if (!active.surface || active.window != window) return;
    wl_client* client = active.surface->client();
    for (wl_resource* r : resources_[indexOf(kind)]) {
        if (wl_resource_get_client(r) == client) send(r, *active.surface);
    }
}

void Gestures::begin(WindowId window, GestureKind kind, uint32_t fingers, uint32_t timeMs) {
    if (active_[indexOf(kind)].surface) end(active_[indexOf(kind)].window, kind, true, timeMs);
    Surface* focus = seat_.pointerFocus();
    if (!focus || seat_.pointerWindow() != window) return;
    active_[indexOf(kind)] = {window, focus};
    uint32_t serial = seat_.server().nextSerial();
    BeginSend send = kBegins[indexOf(kind)];
    forActive(window, kind, [&](wl_resource* r, Surface& surface) { send(r, serial, timeMs, surface.resource(), fingers); });
}

void Gestures::swipeUpdate(WindowId window, double dxPx, double dyPx, uint32_t timeMs) {
    double density = seat_.server().densityOf(window);
    forActive(window, GestureKind::Swipe, [&](wl_resource* r, Surface&) {
        zwp_pointer_gesture_swipe_v1_send_update(r, timeMs, wl_fixed_from_double(dxPx / density),
                                                 wl_fixed_from_double(dyPx / density));
    });
}

void Gestures::pinchUpdate(WindowId window, double dxPx, double dyPx, double scale, double rotation,
                           uint32_t timeMs) {
    double density = seat_.server().densityOf(window);
    forActive(window, GestureKind::Pinch, [&](wl_resource* r, Surface&) {
        zwp_pointer_gesture_pinch_v1_send_update(r, timeMs, wl_fixed_from_double(dxPx / density),
                                                 wl_fixed_from_double(dyPx / density), wl_fixed_from_double(scale),
                                                 wl_fixed_from_double(rotation));
    });
}

void Gestures::end(WindowId window, GestureKind kind, bool isCancelled, uint32_t timeMs) {
    uint32_t serial = seat_.server().nextSerial();
    EndSend send = kEnds[indexOf(kind)];
    forActive(window, kind, [&](wl_resource* r, Surface&) { send(r, serial, timeMs, isCancelled ? 1 : 0); });
    if (active_[indexOf(kind)].window == window) active_[indexOf(kind)] = {};
}

// The client sees no end: the surface it would name is gone.
void Gestures::onSurfaceGone(Surface& surface) {
    for (Active& active : active_) {
        if (active.surface && surface.isAncestorOf(active.surface)) active = {};
    }
}

}  // namespace pcwl
