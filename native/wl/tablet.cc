#include "wl/tablet.h"

#include <algorithm>
#include <cmath>

#include "tablet-unstable-v2-server-protocol.h"
#include "wl/seat.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/xdg.h"

namespace pcwl {

struct Tablet::Binding {
    Tablet* owner = nullptr;
    wl_resource* seat = nullptr;
    wl_resource* tablet = nullptr;
    wl_resource* tools[kTools] = {};
};

namespace {

constexpr uint32_t kTabletVersion = 1;
constexpr uint32_t kAxisMax = 65535;  // pressure and distance
constexpr uint32_t kToolTypes[] = {ZWP_TABLET_TOOL_V2_TYPE_PEN, ZWP_TABLET_TOOL_V2_TYPE_ERASER};
constexpr uint32_t kCapabilities[] = {ZWP_TABLET_TOOL_V2_CAPABILITY_TILT, ZWP_TABLET_TOOL_V2_CAPABILITY_PRESSURE,
                                      ZWP_TABLET_TOOL_V2_CAPABILITY_DISTANCE};

// ToolSample::buttons bits to evdev codes: as a tablet tool, and as the pointer when emulated.
struct ButtonCodes {
    uint32_t bit;
    uint32_t tool;
    uint32_t pointer;
};
constexpr ButtonCodes kButtons[] = {
    {kToolButtonPrimary, 0x14b, 0x111},    // BTN_STYLUS, BTN_RIGHT
    {kToolButtonSecondary, 0x14c, 0x112},  // BTN_STYLUS2, BTN_MIDDLE
};
constexpr uint32_t kButtonLeft = 0x110;

size_t indexOf(ToolKind kind) { return static_cast<size_t>(kind); }

uint32_t axisOf(double value) { return uint32_t(std::lround(std::clamp(value, 0.0, 1.0) * kAxisMax)); }

Tablet::Binding* bindingOf(wl_resource* r) { return static_cast<Tablet::Binding*>(wl_resource_get_user_data(r)); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

// zwp_tablet_v2 and zwp_tablet_tool_v2: the binding forgets them when the client destroys them.
void forgetDevice(wl_resource* r) {
    Tablet::Binding* binding = bindingOf(r);
    if (!binding) return;
    if (binding->tablet == r) binding->tablet = nullptr;
    for (wl_resource*& tool : binding->tools) {
        if (tool == r) tool = nullptr;
    }
}

const struct zwp_tablet_v2_interface kTabletImpl = {destroyRequest};

void toolSetCursor(wl_client*, wl_resource* r, uint32_t, wl_resource* surface, int32_t x, int32_t y) {
    Tablet::Binding* binding = bindingOf(r);
    if (binding) binding->owner->setCursor(*binding, r, surface, x, y);
}

const struct zwp_tablet_tool_v2_interface kToolImpl = {toolSetCursor, destroyRequest};

// The tablet and tools outlive their seat when the client keeps them: they get no more events.
void destroySeat(wl_resource* r) {
    Tablet::Binding* binding = bindingOf(r);
    if (binding->owner) binding->owner->removeBinding(binding);
    if (binding->tablet) wl_resource_set_user_data(binding->tablet, nullptr);
    for (wl_resource* tool : binding->tools) {
        if (tool) wl_resource_set_user_data(tool, nullptr);
    }
    delete binding;
}

const struct zwp_tablet_seat_v2_interface kSeatImpl = {destroyRequest};

void getTabletSeat(wl_client* client, wl_resource* manager, uint32_t id, wl_resource*) {
    wl_resource* resource =
        wl_resource_create(client, &zwp_tablet_seat_v2_interface, wl_resource_get_version(manager), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* binding = new Tablet::Binding();
    binding->owner = static_cast<Tablet*>(wl_resource_get_user_data(manager));
    binding->seat = resource;
    wl_resource_set_implementation(resource, &kSeatImpl, binding, destroySeat);
    binding->owner->addBinding(binding);
}

const struct zwp_tablet_manager_v2_interface kManagerImpl = {getTabletSeat, destroyRequest};

void bindManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_tablet_manager_v2_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kManagerImpl, data, nullptr);
}

}  // namespace

Tablet::Tablet(Seat& seat) : seat_(seat) {
    wl_global_create(seat.server().display(), &zwp_tablet_manager_v2_interface, kTabletVersion, this, bindManager);
}

Tablet::~Tablet() {
    for (Binding* binding : bindings_) binding->owner = nullptr;
}

void Tablet::addBinding(Binding* binding) {
    bindings_.push_back(binding);
    if (isPresent_) announce(*binding);
}

void Tablet::removeBinding(Binding* binding) { std::erase(bindings_, binding); }

void Tablet::announce(Binding& binding) {
    wl_client* client = wl_resource_get_client(binding.seat);
    int version = wl_resource_get_version(binding.seat);
    binding.tablet = wl_resource_create(client, &zwp_tablet_v2_interface, version, 0);
    if (!binding.tablet) return wl_client_post_no_memory(client);
    wl_resource_set_implementation(binding.tablet, &kTabletImpl, &binding, forgetDevice);
    zwp_tablet_seat_v2_send_tablet_added(binding.seat, binding.tablet);
    zwp_tablet_v2_send_name(binding.tablet, "Android stylus");
    zwp_tablet_v2_send_done(binding.tablet);
    for (size_t kind = 0; kind < kTools; kind++) {
        wl_resource* tool = wl_resource_create(client, &zwp_tablet_tool_v2_interface, version, 0);
        if (!tool) return wl_client_post_no_memory(client);
        binding.tools[kind] = tool;
        wl_resource_set_implementation(tool, &kToolImpl, &binding, forgetDevice);
        zwp_tablet_seat_v2_send_tool_added(binding.seat, tool);
        zwp_tablet_tool_v2_send_type(tool, kToolTypes[kind]);
        for (uint32_t capability : kCapabilities) zwp_tablet_tool_v2_send_capability(tool, capability);
        zwp_tablet_tool_v2_send_done(tool);
    }
}

void Tablet::retract(Binding& binding) {
    for (wl_resource*& tool : binding.tools) {
        if (!tool) continue;
        zwp_tablet_tool_v2_send_removed(tool);
        wl_resource_set_user_data(tool, nullptr);
        tool = nullptr;
    }
    if (!binding.tablet) return;
    zwp_tablet_v2_send_removed(binding.tablet);
    wl_resource_set_user_data(binding.tablet, nullptr);
    binding.tablet = nullptr;
}

void Tablet::setPresent(bool isPresent) {
    if (isPresent == isPresent_) return;
    isPresent_ = isPresent;
    if (isPresent) {
        for (Binding* binding : bindings_) announce(*binding);
        return;
    }
    uint32_t now = seat_.server().nowMs();
    for (size_t kind = 0; kind < kTools; kind++) leave(focus_[kind], ToolKind(kind), now);
    for (Binding* binding : bindings_) retract(*binding);
}

template <typename F>
void Tablet::forTools(wl_client* client, ToolKind kind, F send) {
    for (Binding* binding : bindings_) {
        wl_resource* tool = binding->tools[indexOf(kind)];
        if (tool && binding->tablet && wl_resource_get_client(tool) == client) send(tool, *binding);
    }
}

void Tablet::enter(Focus& focus, ToolKind kind, WindowId window, Surface* surface) {
    focus = {window, surface};
    bool hasTool = false;
    forTools(surface->client(), kind, [&](wl_resource*, Binding&) { hasTool = true; });
    focus.isEmulated = !hasTool;
    if (focus.isEmulated) return;
    uint32_t serial = seat_.server().nextSerial();
    forTools(surface->client(), kind, [&](wl_resource* tool, Binding& binding) {
        zwp_tablet_tool_v2_send_proximity_in(tool, serial, binding.tablet, surface->resource());
    });
}

void Tablet::sendSample(Focus& focus, ToolKind kind, const ToolSample& sample, double x, double y,
                        uint32_t timeMs) {
    const ToolSample& last = focus.last;
    bool isFirst = !focus.hasSample;
    uint32_t serial = seat_.server().nextSerial();
    forTools(focus.surface->client(), kind, [&](wl_resource* tool, Binding&) {
        zwp_tablet_tool_v2_send_motion(tool, wl_fixed_from_double(x), wl_fixed_from_double(y));
        if (isFirst || axisOf(sample.pressure) != axisOf(last.pressure))
            zwp_tablet_tool_v2_send_pressure(tool, axisOf(sample.pressure));
        if (isFirst || axisOf(sample.distance) != axisOf(last.distance))
            zwp_tablet_tool_v2_send_distance(tool, axisOf(sample.distance));
        if (isFirst || sample.tiltX != last.tiltX || sample.tiltY != last.tiltY)
            zwp_tablet_tool_v2_send_tilt(tool, wl_fixed_from_double(sample.tiltX), wl_fixed_from_double(sample.tiltY));
        bool wasDown = !isFirst && last.isDown;
        if (sample.isDown && !wasDown) zwp_tablet_tool_v2_send_down(tool, serial);
        if (!sample.isDown && wasDown) zwp_tablet_tool_v2_send_up(tool);
        uint32_t lastButtons = isFirst ? 0 : last.buttons;
        for (const ButtonCodes& b : kButtons) {
            bool isPressed = (sample.buttons & b.bit) != 0;
            if (isPressed == ((lastButtons & b.bit) != 0)) continue;
            zwp_tablet_tool_v2_send_button(tool, serial, b.tool,
                                           isPressed ? ZWP_TABLET_TOOL_V2_BUTTON_STATE_PRESSED
                                                     : ZWP_TABLET_TOOL_V2_BUTTON_STATE_RELEASED);
        }
        zwp_tablet_tool_v2_send_frame(tool, timeMs);
    });
}

void Tablet::emulateSample(Focus& focus, const ToolSample& sample, uint32_t timeMs) {
    const ToolSample last = focus.hasSample ? focus.last : ToolSample{};
    seat_.pointerMotion(focus.window, sample.xPx, sample.yPx, timeMs);
    if (sample.isDown != last.isDown) seat_.pointerButton(focus.window, kButtonLeft, sample.isDown, timeMs);
    for (const ButtonCodes& b : kButtons) {
        bool isPressed = (sample.buttons & b.bit) != 0;
        if (isPressed != ((last.buttons & b.bit) != 0)) seat_.pointerButton(focus.window, b.pointer, isPressed, timeMs);
    }
}

void Tablet::toolSample(WindowId window, ToolKind kind, const ToolSample& sample, uint32_t timeMs) {
    Window* target = seat_.server().findWindow(window);
    if (!target) return;
    Focus& focus = focus_[indexOf(kind)];
    if (focus.surface && focus.window != window) leave(focus, kind, timeMs);
    // While touching, the pen stays with the surface it went down on.
    bool isHeld = focus.surface && focus.hasSample && focus.last.isDown;
    double density = seat_.server().densityOf(*target);
    Surface* under = isHeld ? focus.surface : seat_.hitTest(*target, sample.xPx / density, sample.yPx / density).surface;
    if (under != focus.surface) leave(focus, kind, timeMs);
    if (!under) return;
    if (!focus.surface) enter(focus, kind, window, under);
    std::optional<Seat::Hit> local = seat_.localTo(*target, under, sample.xPx, sample.yPx);
    if (!local) return;
    if (focus.isEmulated) emulateSample(focus, sample, timeMs);
    if (!focus.isEmulated) sendSample(focus, kind, sample, local->x, local->y, timeMs);
    focus.last = sample;
    focus.hasSample = true;
}

void Tablet::toolOut(WindowId window, ToolKind kind, uint32_t timeMs) {
    Focus& focus = focus_[indexOf(kind)];
    if (focus.window == window) leave(focus, kind, timeMs);
}

// Buttons and contact end before the proximity_out, in the same frame.
void Tablet::leave(Focus& focus, ToolKind kind, uint32_t timeMs) {
    if (!focus.surface) return;
    bool isDown = focus.hasSample && focus.last.isDown;
    uint32_t buttons = focus.hasSample ? focus.last.buttons : 0;
    if (focus.isEmulated) {
        ToolSample released = focus.last;
        released.isDown = false;
        released.buttons = 0;
        if (focus.hasSample) emulateSample(focus, released, timeMs);
    }
    uint32_t serial = seat_.server().nextSerial();
    if (!focus.isEmulated) forTools(focus.surface->client(), kind, [&](wl_resource* tool, Binding&) {
        for (const ButtonCodes& b : kButtons) {
            if (buttons & b.bit)
                zwp_tablet_tool_v2_send_button(tool, serial, b.tool, ZWP_TABLET_TOOL_V2_BUTTON_STATE_RELEASED);
        }
        if (isDown) zwp_tablet_tool_v2_send_up(tool);
        zwp_tablet_tool_v2_send_proximity_out(tool);
        zwp_tablet_tool_v2_send_frame(tool, timeMs);
    });
    focus = {};
}

void Tablet::onSurfaceGone(Surface& surface) {
    for (Focus& focus : focus_) {
        if (focus.surface && surface.isAncestorOf(focus.surface)) focus = {};
    }
}

void Tablet::setCursor(Binding& binding, wl_resource* tool, wl_resource* surface, int32_t hotspotX, int32_t hotspotY) {
    auto found = std::find(std::begin(binding.tools), std::end(binding.tools), tool);
    if (found == std::end(binding.tools)) return;
    const Focus& focus = focus_[size_t(found - std::begin(binding.tools))];
    wl_client* client = wl_resource_get_client(tool);
    if (!focus.surface || focus.surface->client() != client) return;
    seat_.setCursorSurface(client, focus.window, tool, ZWP_TABLET_TOOL_V2_ERROR_ROLE, surface, hotspotX, hotspotY);
}

}  // namespace pcwl
