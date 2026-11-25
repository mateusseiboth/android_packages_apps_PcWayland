#include "tests/check.hh"
#include "tests/harness.hh"
#include "wl/seat.h"
#include "wl/surface.h"

using namespace test;

namespace {

struct Fixture {
    FakeScene scene;
    pcwl::Server server{scene, {}};
    TestClient client{server};
    ClientWindow* window = nullptr;
    pcwl::WindowId id = 0;

    Fixture() {
        window = client.createToplevel();
        client.show(window, 400, 300);
        id = lastWindow(scene);
        server.attachWindow(id, 800, 600);
        client.roundtrip();
    }

    wl_surface* addChild(wl_surface* parent, wl_subsurface** out, int32_t w, int32_t h) {
        wl_surface* s = wl_compositor_create_surface(client.compositor);
        *out = wl_subcompositor_get_subsurface(client.subcompositor, s, parent);
        wl_surface_attach(s, client.createShmBuffer(w, h), 0, 0);
        wl_surface_commit(s);
        return s;
    }

    size_t nodesInLastFrame() const { return scene.frames.empty() ? 0 : scene.frames.back().nodes.size(); }
};

const pcwl::NodeState* nodeAt(const pcwl::WindowFrame& frame, size_t index) {
    return index < frame.nodes.size() ? &frame.nodes[index] : nullptr;
}

xdg_positioner* menuPositioner(TestClient& client, int32_t anchorY) {
    xdg_positioner* p = xdg_wm_base_create_positioner(client.wmBase);
    xdg_positioner_set_size(p, 200, 300);
    xdg_positioner_set_anchor_rect(p, 10, anchorY, 50, 20);
    xdg_positioner_set_anchor(p, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
    xdg_positioner_set_gravity(p, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(p, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y |
                                                    XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X);
    return p;
}

}  // namespace

static void aSynchronizedChildWaitsForItsParent() {
    Fixture f;
    wl_subsurface* sub;
    f.addChild(f.window->surface, &sub, 50, 50);
    wl_subsurface_set_position(sub, 10, 20);
    f.client.roundtrip();
    size_t framesBefore = f.scene.frames.size();
    CHECK_EQ(f.nodesInLastFrame(), size_t(1));
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    CHECK(f.scene.frames.size() > framesBefore);
    CHECK_EQ(f.nodesInLastFrame(), size_t(2));
    const pcwl::NodeState* child = nodeAt(f.scene.frames.back(), 1);
    CHECK(child && child->isVisible);
    CHECK(child && child->x == 10 && child->y == 20);
    CHECK(child && child->z == 1);
    CHECK(child && child->parent == f.scene.frames.back().nodes[0].id);
}

static void aDesynchronizedChildShowsAtOnce() {
    Fixture f;
    wl_subsurface* sub;
    wl_surface* child = wl_compositor_create_surface(f.client.compositor);
    sub = wl_subcompositor_get_subsurface(f.client.subcompositor, child, f.window->surface);
    wl_subsurface_set_desync(sub);
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    wl_surface_attach(child, f.client.createShmBuffer(30, 30), 0, 0);
    wl_surface_commit(child);
    f.client.roundtrip();
    const pcwl::NodeState* node = nodeAt(f.scene.frames.back(), 1);
    CHECK(node && node->isVisible && node->hasNewBuffer);
}

static void placeBelowPutsTheChildUnderItsParent() {
    Fixture f;
    wl_subsurface* sub;
    wl_surface* child = f.addChild(f.window->surface, &sub, 50, 50);
    wl_subsurface_place_below(sub, f.window->surface);
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    const pcwl::NodeState* node = nodeAt(f.scene.frames.back(), 1);
    CHECK(node && node->z == -1);
    (void)child;
}

static void destroyingAChildRemovesItsNode() {
    Fixture f;
    wl_subsurface* sub;
    wl_surface* child = f.addChild(f.window->surface, &sub, 50, 50);
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    pcwl::NodeId childId = f.scene.frames.back().nodes[1].id;
    wl_subsurface_destroy(sub);
    wl_surface_destroy(child);
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    const auto& removed = f.scene.frames.back().removed;
    CHECK_EQ(removed.size(), size_t(1));
    CHECK(!removed.empty() && removed[0] == childId);
}

static void theWindowGeometryMovesTheRoot() {
    Fixture f;
    xdg_surface_set_window_geometry(f.window->xdg, 8, 6, 384, 288);
    wl_surface_commit(f.window->surface);
    f.client.roundtrip();
    const pcwl::NodeState* root = nodeAt(f.scene.frames.back(), 0);
    CHECK(root && root->x == -8 && root->y == -6);
}

static void aPopupOpensUnderItsAnchor() {
    Fixture f;
    ClientWindow* popup = f.client.createPopup(f.window, menuPositioner(f.client, 0));
    wl_surface_commit(popup->surface);
    f.client.roundtrip();
    CHECK_EQ(popup->configures.size(), size_t(1));
    CHECK_EQ(popup->configures[0].popupX, 10);
    CHECK_EQ(popup->configures[0].popupY, 20);
    popup->ackLast();
    wl_surface_attach(popup->surface, f.client.createShmBuffer(200, 300), 0, 0);
    wl_surface_commit(popup->surface);
    f.client.roundtrip();
    const pcwl::NodeState* node = nodeAt(f.scene.frames.back(), 1);
    CHECK(node && node->isVisible && node->z >= 1000 && node->x == 10 && node->y == 20);
}

static void aPopupAtTheBottomFlipsUpInsideTheWindow() {
    Fixture f;
    // The window is 800x600: a 300 high menu under y=500 does not fit, above it does.
    ClientWindow* popup = f.client.createPopup(f.window, menuPositioner(f.client, 500));
    wl_surface_commit(popup->surface);
    f.client.roundtrip();
    CHECK_EQ(popup->configures[0].popupY, 200);
}

static void clickingOutsideAGrabbingPopupDismissesIt() {
    Fixture f;
    f.client.pointer();
    ClientWindow* popup = f.client.createPopup(f.window, menuPositioner(f.client, 0));
    xdg_popup_grab(popup->popup, f.client.seat, 0);
    wl_surface_commit(popup->surface);
    f.client.roundtrip();
    popup->ackLast();
    wl_surface_attach(popup->surface, f.client.createShmBuffer(200, 300), 0, 0);
    wl_surface_commit(popup->surface);
    f.client.roundtrip();
    f.server.seat().pointerMotion(f.id, 50, 100, 1);
    f.server.seat().pointerButton(f.id, 0x110, true, 2);
    f.client.roundtrip();
    CHECK(!popup->isDone);
    f.server.seat().pointerButton(f.id, 0x110, false, 3);
    f.server.seat().pointerMotion(f.id, 700, 500, 4);
    f.server.seat().pointerButton(f.id, 0x110, true, 5);
    f.server.seat().pointerButton(f.id, 0x110, false, 6);
    f.client.roundtrip();
    CHECK(popup->isDone);
    int buttons = 0;
    for (const auto& e : f.client.events.log) buttons += e.rfind("button", 0) == 0;
    CHECK_EQ(buttons, 2);  // the dismissing click does not reach the window
}

int main() {
    RUN(aSynchronizedChildWaitsForItsParent);
    RUN(aDesynchronizedChildShowsAtOnce);
    RUN(placeBelowPutsTheChildUnderItsParent);
    RUN(destroyingAChildRemovesItsNode);
    RUN(theWindowGeometryMovesTheRoot);
    RUN(aPopupOpensUnderItsAnchor);
    RUN(aPopupAtTheBottomFlipsUpInsideTheWindow);
    RUN(clickingOutsideAGrabbingPopupDismissesIt);
    return CHECK_DONE();
}
