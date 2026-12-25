#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include "tests/check.hh"
#include "tests/harness.hh"
#include "wl/seat.h"

using namespace test;

namespace {

struct Fixture {
    FakeScene scene;
    pcwl::Server server;
    TestClient client;
    ClientWindow* window = nullptr;
    pcwl::WindowId id = 0;

    explicit Fixture(double density = 1.0) : server(scene, configFor(density)), client(server) {
        client.pointer();
        client.keyboard();
        window = client.createToplevel();
        client.show(window, 400, 300);
        id = lastWindow(scene);
        server.attachWindow(id, 800, 600);
        client.roundtrip();
    }

    static pcwl::ServerConfig configFor(double density) {
        pcwl::ServerConfig c;
        c.density = density;
        return c;
    }

    pcwl::Seat& seat() { return server.seat(); }

    bool logged(const std::string& event) const {
        for (const auto& e : client.events.log) {
            if (e == event) return true;
        }
        return false;
    }
};

std::string keymapText(const Events& e) {
    void* map = mmap(nullptr, e.keymapSize, PROT_READ, MAP_PRIVATE, e.keymapFd, 0);
    std::string text(static_cast<const char*>(map));
    munmap(map, e.keymapSize);
    return text;
}

}  // namespace

static void motionEntersTheSurfaceInLogicalCoordinates() {
    Fixture f(2.0);
    f.seat().pointerMotion(f.id, 100, 60, 10);
    f.client.roundtrip();
    CHECK(f.client.events.pointerSurface == f.window->surface);
    CHECK_EQ(f.client.events.x, 50.0);
    CHECK_EQ(f.client.events.y, 30.0);
    CHECK(f.logged("enter"));
    CHECK(f.logged("frame"));
}

static void leavingTheSurfaceSendsLeave() {
    Fixture f;
    f.seat().pointerMotion(f.id, 10, 10, 1);
    f.seat().pointerMotion(f.id, 500, 10, 2);  // outside the 400x300 surface
    f.client.roundtrip();
    CHECK(f.client.events.pointerSurface == nullptr);
    CHECK(f.logged("leave"));
}

static void buttonsGoToTheFocusedSurface() {
    Fixture f;
    f.seat().pointerMotion(f.id, 10, 10, 1);
    f.seat().pointerButton(f.id, 0x111, true, 2);
    f.client.roundtrip();
    CHECK(f.logged("button 273 1"));
}

static void wheelClicksSendValue120() {
    Fixture f;
    f.seat().pointerMotion(f.id, 10, 10, 1);
    f.seat().pointerAxis(f.id, WL_POINTER_AXIS_VERTICAL_SCROLL, 15, 120, WL_POINTER_AXIS_SOURCE_WHEEL, 2);
    f.client.roundtrip();
    CHECK(f.logged("source 0"));
    CHECK(f.logged("value120 120"));
    CHECK(f.logged("axis 0 15"));
}

static void fingerScrollIsContinuousAndEndsWithStop() {
    Fixture f;
    f.seat().pointerMotion(f.id, 10, 10, 1);
    f.seat().pointerAxis(f.id, WL_POINTER_AXIS_VERTICAL_SCROLL, 3, 0, WL_POINTER_AXIS_SOURCE_FINGER, 2);
    f.seat().pointerScrollStop(f.id, WL_POINTER_AXIS_SOURCE_FINGER, 3);
    f.client.roundtrip();
    CHECK(f.logged("source 1"));
    CHECK(f.logged("axis 0 3"));
    CHECK(!f.logged("value120 0"));
    // Both axes stop in one frame.
    const std::vector<std::string>& log = f.client.events.log;
    const std::vector<std::string> end = {"source 1", "stop 0", "stop 1", "frame"};
    CHECK(log.size() >= end.size() && std::equal(end.begin(), end.end(), log.end() - end.size()));
}

static void theKeymapAndRepeatArriveWithTheKeyboard() {
    Fixture f;
    CHECK(f.client.events.keymapFd >= 0);
    CHECK(f.client.events.keymapSize > 100);
    CHECK(keymapText(f.client.events).find("xkb_keycodes") != std::string::npos);
    CHECK_EQ(f.client.events.repeatRate, 25);
}

static void aNewLayoutResendsTheKeymap() {
    Fixture f;
    f.server.setKeymap({{30, {{'q'}, {'Q'}, {}, {}}}});
    f.client.roundtrip();
    CHECK(keymapText(f.client.events).find("key <E30>") != std::string::npos);
}

static void focusSendsEnterAndKeysCarryModifiers() {
    Fixture f;
    f.server.setWindowFocus(f.id, true);
    f.client.roundtrip();
    CHECK(f.client.events.keyboardSurface == f.window->surface);
    f.seat().key(f.id, 42, true, 1);  // left shift
    f.seat().key(f.id, 30, true, 2);
    f.seat().key(f.id, 30, false, 3);
    f.client.roundtrip();
    CHECK(f.logged("key 30 1"));
    CHECK(f.logged("key 30 0"));
    CHECK_EQ(f.client.events.mods, 1u);  // Shift
    f.server.setWindowFocus(f.id, false);
    f.client.roundtrip();
    CHECK(f.logged("key-leave"));
}

static void repeatedPressesAreDropped() {
    Fixture f;
    f.server.setWindowFocus(f.id, true);
    f.seat().key(f.id, 30, true, 1);
    f.seat().key(f.id, 30, true, 2);
    f.client.roundtrip();
    int presses = 0;
    for (const auto& e : f.client.events.log) presses += e == "key 30 1";
    CHECK_EQ(presses, 1);
}

static void aLockedPointerAsksForCaptureAndGetsRelativeMotion() {
    Fixture f;
    zwp_relative_pointer_v1* relative = zwp_relative_pointer_manager_v1_get_relative_pointer(f.client.relative, f.client.pointer());
    static const zwp_relative_pointer_v1_listener kRelative = {
        [](void* d, zwp_relative_pointer_v1*, uint32_t, uint32_t, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t, wl_fixed_t) {
            auto* e = static_cast<Events*>(d);
            e->relativeDx += wl_fixed_to_double(dx);
            e->relativeDy += wl_fixed_to_double(dy);
        }};
    zwp_relative_pointer_v1_add_listener(relative, &kRelative, &f.client.events);
    zwp_locked_pointer_v1* lock = zwp_pointer_constraints_v1_lock_pointer(
        f.client.constraints, f.window->surface, f.client.pointer(), nullptr,
        ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    static const zwp_locked_pointer_v1_listener kLock = {
        [](void* d, zwp_locked_pointer_v1*) { static_cast<Events*>(d)->locked++; },
        [](void* d, zwp_locked_pointer_v1*) { static_cast<Events*>(d)->unlocked++; }};
    zwp_locked_pointer_v1_add_listener(lock, &kLock, &f.client.events);
    f.server.setWindowFocus(f.id, true);
    f.seat().pointerMotion(f.id, 10, 10, 1);
    f.client.roundtrip();
    CHECK_EQ(f.client.events.locked, 1);
    CHECK(!f.scene.locks.empty() && f.scene.locks.back());
    f.seat().relativeMotion(f.id, 4, -2, 4, -2, 1000);
    f.client.roundtrip();
    CHECK_EQ(f.client.events.relativeDx, 4.0);
    CHECK_EQ(f.client.events.relativeDy, -2.0);
    f.server.setWindowFocus(f.id, false);
    f.client.roundtrip();
    CHECK_EQ(f.client.events.unlocked, 1);
    CHECK(!f.scene.locks.back());
}

static void aCursorSurfaceBecomesAPointerIcon() {
    Fixture f;
    f.seat().pointerMotion(f.id, 10, 10, 1);
    f.client.roundtrip();
    wl_surface* cursor = wl_compositor_create_surface(f.client.compositor);
    wl_surface_attach(cursor, f.client.createShmBuffer(24, 24, WL_SHM_FORMAT_ARGB8888, 0xff000000), 0, 0);
    wl_surface_commit(cursor);
    wl_pointer_set_cursor(f.client.pointer(), 0, cursor, 3, 4);
    f.client.roundtrip();
    CHECK(!f.scene.cursors.empty());
    const auto& image = f.scene.cursors.back();
    CHECK(image.has_value());
    CHECK(image && image->width == 24 && image->hotspotX == 3 && image->hotspotY == 4);
    CHECK(image && image->pixels.size() == 24 * 24 && image->pixels[0] == 0xff000000u);
    wl_pointer_set_cursor(f.client.pointer(), 0, nullptr, 0, 0);
    f.client.roundtrip();
    CHECK(!f.scene.cursors.back().has_value());
}

static void inputRegionsLetClicksFallThrough() {
    Fixture f;
    wl_region* region = wl_compositor_create_region(f.client.compositor);
    wl_region_add(region, 0, 0, 100, 100);
    wl_surface_set_input_region(f.window->surface, region);
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    f.seat().pointerMotion(f.id, 200, 200, 1);
    f.client.roundtrip();
    CHECK(f.client.events.pointerSurface == nullptr);
    f.seat().pointerMotion(f.id, 50, 50, 2);
    f.client.roundtrip();
    CHECK(f.client.events.pointerSurface == f.window->surface);
}

int main() {
    RUN(motionEntersTheSurfaceInLogicalCoordinates);
    RUN(leavingTheSurfaceSendsLeave);
    RUN(buttonsGoToTheFocusedSurface);
    RUN(wheelClicksSendValue120);
RUN(fingerScrollIsContinuousAndEndsWithStop);
    RUN(theKeymapAndRepeatArriveWithTheKeyboard);
    RUN(aNewLayoutResendsTheKeymap);
    RUN(focusSendsEnterAndKeysCarryModifiers);
    RUN(repeatedPressesAreDropped);
    RUN(aLockedPointerAsksForCaptureAndGetsRelativeMotion);
    RUN(aCursorSurfaceBecomesAPointerIcon);
    RUN(inputRegionsLetClicksFallThrough);
    return CHECK_DONE();
}
