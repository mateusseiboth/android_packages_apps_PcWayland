#include <algorithm>

#include "tests/check.hh"
#include "tests/harness.hh"
#include "wl/buffer.h"

using namespace test;

namespace {

bool hasState(const Configure& c, uint32_t state) {
    return std::find(c.states.begin(), c.states.end(), state) != c.states.end();
}

}  // namespace

static void theGlobalsAreAdvertised() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK_EQ(client.versions["wl_compositor"], 6u);
    CHECK_EQ(client.versions["xdg_wm_base"], 6u);
    CHECK_EQ(client.versions["wl_seat"], 9u);
    CHECK_EQ(client.versions["zwp_linux_dmabuf_v1"], 4u);
    CHECK_EQ(client.versions["wl_output"], 4u);
    CHECK(client.versions.count("zxdg_decoration_manager_v1"));
    CHECK(client.versions.count("wp_fractional_scale_manager_v1"));
    CHECK(client.versions.count("wl_data_device_manager"));
    CHECK(client.versions.count("wl_subcompositor"));
}

static void theInitialCommitGetsAConfigure() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel("Editor", "org.example.Editor");
    CHECK_EQ(w->configures.size(), size_t(1));
    CHECK_EQ(w->configures[0].width, 0);
    CHECK_EQ(w->configures[0].height, 0);
    CHECK(scene.mapped.empty());
}

static void theFirstBufferAsksAndroidForAWindow() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel("Editor", "org.example.Editor");
    client.show(w, 320, 200);
    CHECK_EQ(scene.mapped.size(), size_t(1));
    const pcwl::WindowInfo& info = scene.mapped.begin()->second;
    CHECK_EQ(info.title, std::string("Editor"));
    CHECK_EQ(info.appId, std::string("org.example.Editor"));
    CHECK_EQ(info.size.width, 320);
    CHECK_EQ(info.size.height, 200);
    CHECK(scene.frames.empty());
    CHECK(!client.hasError());
}

static void aBufferBeforeTheAckIsAProtocolError() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    wl_surface_attach(w->surface, client.createShmBuffer(10, 10), 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    CHECK(client.hasError());
    CHECK_EQ(client.errorCode(), uint32_t(XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER));
}

static void anAttachedWindowShowsTheBufferAndGetsItsSize() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.show(w, 320, 200);
    server.attachWindow(lastWindow(scene), 640, 480);
    client.roundtrip();
    CHECK_EQ(scene.frames.size(), size_t(1));
    const pcwl::NodeState& node = scene.frames[0].nodes.at(0);
    CHECK(node.hasNewBuffer);
    CHECK(node.isVisible);
    CHECK_EQ(node.parent, pcwl::NodeId(0));
    CHECK_EQ(node.content.bufferWidth, 320);
    CHECK(node.buffer->kind() == pcwl::Buffer::Kind::Shm);
    CHECK_EQ(client.events.released, 1);
    CHECK_EQ(w->configures.back().width, 640);
    CHECK_EQ(w->configures.back().height, 480);
    CHECK_EQ(client.events.surfaceEvents.size(), size_t(1));
}

static void theDensityScalesSizesAndAnnouncesTheScale() {
    FakeScene scene;
    pcwl::ServerConfig config;
    config.density = 1.5;
    pcwl::Server server(scene, config);
    TestClient client(server);
    CHECK_EQ(client.events.outputScale, 2);
    ClientWindow* w = client.createToplevel();
    wp_fractional_scale_v1* fractional = wp_fractional_scale_manager_v1_get_fractional_scale(client.fractional, w->surface);
    static const wp_fractional_scale_v1_listener kFractional = {
        [](void* d, wp_fractional_scale_v1*, uint32_t scale) { static_cast<Events*>(d)->fractionalScale = scale; }};
    wp_fractional_scale_v1_add_listener(fractional, &kFractional, &client.events);
    client.show(w, 300, 200);
    server.attachWindow(lastWindow(scene), 1500, 900);
    client.roundtrip();
    CHECK_EQ(client.events.fractionalScale, 180u);
    CHECK_EQ(client.events.preferredBufferScale, 2);
    CHECK_EQ(w->configures.back().width, 1000);
    CHECK_EQ(w->configures.back().height, 600);
}

static void frameCallbacksWaitForTheLatch() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.show(w, 100, 100);
    server.attachWindow(lastWindow(scene), 100, 100);
    client.roundtrip();
    client.requestFrame(w->surface);
    wl_surface_attach(w->surface, client.createShmBuffer(100, 100), 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    CHECK(client.events.frameDone.empty());
    server.onFrameLatched(scene.frames.back().frameId, 1234);
    client.roundtrip();
    CHECK_EQ(client.events.frameDone.size(), size_t(1));
    CHECK_EQ(client.events.frameDone[0], 1234u);
}

static void focusAndStatesReachTheConfigure() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.show(w, 100, 100);
    pcwl::WindowId id = lastWindow(scene);
    server.attachWindow(id, 100, 100);
    server.setWindowFocus(id, true);
    server.setWindowStates(id, true, false, false);
    client.roundtrip();
    CHECK(hasState(w->configures.back(), XDG_TOPLEVEL_STATE_ACTIVATED));
    CHECK(hasState(w->configures.back(), XDG_TOPLEVEL_STATE_MAXIMIZED));
    server.setWindowStates(id, false, false, true);
    client.roundtrip();
    CHECK(hasState(w->configures.back(), XDG_TOPLEVEL_STATE_SUSPENDED));
    CHECK(!hasState(w->configures.back(), XDG_TOPLEVEL_STATE_MAXIMIZED));
}

static void decorationsFollowTheClientUntilShown() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    zxdg_toplevel_decoration_v1* decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(client.decorations, w->toplevel);
    static const zxdg_toplevel_decoration_v1_listener kDecoration = {
        [](void* d, zxdg_toplevel_decoration_v1*, uint32_t mode) {
            static_cast<ClientWindow*>(d)->decorationModes.push_back(mode);
        }};
    zxdg_toplevel_decoration_v1_add_listener(decoration, &kDecoration, w);
    client.roundtrip();
    CHECK_EQ(w->decorationModes.back(), uint32_t(ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE));
    // Electron's frameless windows ask for client_side: they get no caption.
    zxdg_toplevel_decoration_v1_set_mode(decoration, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
    client.roundtrip();
    CHECK_EQ(w->decorationModes.size(), size_t(2));
    CHECK_EQ(w->decorationModes.back(), uint32_t(ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE));
    CHECK(w->configures.size() >= 2);
    client.show(w, 100, 100);
    CHECK(scene.mapped.at(lastWindow(scene)).isSelfDecorated);
    // Shown: the Activity is chosen, so a later request gets the mode it has.
    zxdg_toplevel_decoration_v1_set_mode(decoration, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    client.roundtrip();
    CHECK_EQ(w->decorationModes.back(), uint32_t(ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE));
}

static void theCloseButtonAsksTheClient() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.show(w, 100, 100);
    server.closeWindow(lastWindow(scene));
    client.roundtrip();
    CHECK(w->isClosed);
}

static void titleChangesReachTheWindow() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel("One");
    client.show(w, 100, 100);
    xdg_toplevel_set_title(w->toplevel, "Two");
    client.roundtrip();
    CHECK_EQ(scene.changed.size(), size_t(1));
    CHECK_EQ(scene.changed[0].title, std::string("Two"));
}

static void aNullBufferUnmapsAndDestroyEndsTheWindow() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.show(w, 100, 100);
    wl_surface_attach(w->surface, nullptr, 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    CHECK_EQ(scene.unmapped.size(), size_t(1));
    wl_surface_commit(w->surface);
    client.roundtrip();
    client.show(w, 100, 100);
    CHECK_EQ(scene.mapped.size(), size_t(1));
    xdg_toplevel_destroy(w->toplevel);
    client.roundtrip();
    CHECK_EQ(scene.unmapped.size(), size_t(2));
}

static void windowRequestsReachAndroid() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.show(w, 100, 100);
    xdg_toplevel_set_fullscreen(w->toplevel, nullptr);
    xdg_toplevel_set_minimized(w->toplevel);
    client.roundtrip();
    CHECK_EQ(scene.requests.size(), size_t(2));
    CHECK(scene.requests[0].second == pcwl::WindowRequest::Fullscreen);
    CHECK(scene.requests[1].second == pcwl::WindowRequest::Minimize);
    CHECK_EQ(w->capabilities.size(), size_t(3));
}

static void hiddenWindowsGetThrottledFrames() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    client.requestFrame(w->surface);
    client.show(w, 100, 100);
    CHECK(client.events.frameDone.empty());
    for (int i = 0; i < 30 && client.events.frameDone.empty(); i++) {
        server.dispatch(50);
        client.pump(1);
    }
    CHECK_EQ(client.events.frameDone.size(), size_t(1));
}

int main() {
    RUN(theGlobalsAreAdvertised);
    RUN(theInitialCommitGetsAConfigure);
    RUN(theFirstBufferAsksAndroidForAWindow);
    RUN(aBufferBeforeTheAckIsAProtocolError);
    RUN(anAttachedWindowShowsTheBufferAndGetsItsSize);
    RUN(theDensityScalesSizesAndAnnouncesTheScale);
    RUN(frameCallbacksWaitForTheLatch);
    RUN(focusAndStatesReachTheConfigure);
    RUN(decorationsFollowTheClientUntilShown);
    RUN(theCloseButtonAsksTheClient);
    RUN(titleChangesReachTheWindow);
    RUN(aNullBufferUnmapsAndDestroyEndsTheWindow);
    RUN(windowRequestsReachAndroid);
    RUN(hiddenWindowsGetThrottledFrames);
    return CHECK_DONE();
}
