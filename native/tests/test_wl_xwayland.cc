// What xwayland-satellite (X11 apps, one xdg_toplevel per X11 window) binds: the globals it requires,
// and the optional ones it passes on to Xwayland or uses itself (xdg-output, xdg-activation).
#include <algorithm>
#include <string>

#include "tests/check.hh"
#include "tests/harness.hh"
#include "wl/seat.h"

using namespace test;

namespace {

struct XdgOutputEvents {
    int32_t x = -1, y = -1, width = 0, height = 0;
    std::string name, description;
    int done = 0;
};

void onLogicalPosition(void* d, zxdg_output_v1*, int32_t x, int32_t y) {
    static_cast<XdgOutputEvents*>(d)->x = x;
    static_cast<XdgOutputEvents*>(d)->y = y;
}
void onLogicalSize(void* d, zxdg_output_v1*, int32_t w, int32_t h) {
    static_cast<XdgOutputEvents*>(d)->width = w;
    static_cast<XdgOutputEvents*>(d)->height = h;
}
void onXdgOutputDone(void* d, zxdg_output_v1*) { static_cast<XdgOutputEvents*>(d)->done++; }
void onXdgOutputName(void* d, zxdg_output_v1*, const char* n) { static_cast<XdgOutputEvents*>(d)->name = n; }
void onXdgOutputDescription(void* d, zxdg_output_v1*, const char* n) {
    static_cast<XdgOutputEvents*>(d)->description = n;
}
const zxdg_output_v1_listener kXdgOutput = {onLogicalPosition, onLogicalSize, onXdgOutputDone, onXdgOutputName,
                                            onXdgOutputDescription};

void onTokenDone(void* d, xdg_activation_token_v1*, const char* token) { *static_cast<std::string*>(d) = token; }
const xdg_activation_token_v1_listener kToken = {onTokenDone};

std::string requestToken(TestClient& client, wl_surface* surface) {
    std::string token;
    xdg_activation_token_v1* t = xdg_activation_v1_get_activation_token(client.activation);
    xdg_activation_token_v1_add_listener(t, &kToken, &token);
    xdg_activation_token_v1_set_app_id(t, "vlc");
    if (surface) xdg_activation_token_v1_set_surface(t, surface);
    xdg_activation_token_v1_commit(t);
    client.roundtrip();
    xdg_activation_token_v1_destroy(t);
    return token;
}

pcwl::ServerConfig hiDpi() {
    pcwl::ServerConfig config;
    config.density = 1.5;
    config.displayWidthPx = 1920;
    config.displayHeightPx = 1080;
    return config;
}

size_t activations(const FakeScene& scene) {
    return size_t(std::count_if(scene.requests.begin(), scene.requests.end(),
                                [](const auto& r) { return r.second == pcwl::WindowRequest::Activate; }));
}

}  // namespace

// xwayland-satellite exits without these (src/server/mod.rs: bind(...).expect).
static void satellitesRequiredGlobalsAreThere() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.versions["xdg_wm_base"] >= 2u);
    CHECK(client.versions["wl_compositor"] >= 4u);
    CHECK(client.versions["wl_subcompositor"] >= 1u);
    CHECK(client.versions["wl_shm"] >= 1u);
    CHECK(client.versions["wp_viewporter"] >= 1u);
    CHECK(client.versions.count("wl_seat"));
    CHECK(client.versions.count("wl_output"));
}

static void xdgOutputAndActivationAreAdvertised() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK_EQ(client.versions["zxdg_output_manager_v1"], 3u);
    CHECK_EQ(client.versions["xdg_activation_v1"], 1u);
}

static void theXdgOutputIsTheDisplayInLogicalCoordinates() {
    FakeScene scene;
    pcwl::Server server(scene, hiDpi());
    TestClient client(server);
    CHECK(client.xdgOutputs);
    if (!client.xdgOutputs) return;
    XdgOutputEvents events;
    int doneBefore = client.events.outputDone;
    zxdg_output_v1* output = zxdg_output_manager_v1_get_xdg_output(client.xdgOutputs, client.output);
    zxdg_output_v1_add_listener(output, &kXdgOutput, &events);
    client.roundtrip();
    CHECK_EQ(events.x, 0);
    CHECK_EQ(events.y, 0);
    CHECK_EQ(events.width, 1280);
    CHECK_EQ(events.height, 720);
    CHECK_EQ(events.name, std::string("android-0"));
    CHECK(!events.description.empty());
    // Version 3: the wl_output's done ends the xdg_output's events, its own done is not sent.
    CHECK_EQ(events.done, 0);
    CHECK_EQ(client.events.outputDone, doneBefore + 1);
    zxdg_output_v1_destroy(output);
    CHECK(!client.hasError());
}

static void aDensityChangeResizesTheXdgOutput() {
    FakeScene scene;
    pcwl::Server server(scene, hiDpi());
    TestClient client(server);
    CHECK(client.xdgOutputs);
    if (!client.xdgOutputs) return;
    XdgOutputEvents events;
    zxdg_output_v1* output = zxdg_output_manager_v1_get_xdg_output(client.xdgOutputs, client.output);
    zxdg_output_v1_add_listener(output, &kXdgOutput, &events);
    client.roundtrip();
    server.setDensity(2.0);
    client.roundtrip();
    CHECK_EQ(events.width, 960);
    CHECK_EQ(events.height, 540);
    zxdg_output_v1_destroy(output);
}

static void anXdgOutputOutlivesItsWlOutput() {
    FakeScene scene;
    pcwl::Server server(scene, hiDpi());
    TestClient client(server);
    CHECK(client.xdgOutputs);
    if (!client.xdgOutputs) return;
    XdgOutputEvents events;
    zxdg_output_v1* output = zxdg_output_manager_v1_get_xdg_output(client.xdgOutputs, client.output);
    zxdg_output_v1_add_listener(output, &kXdgOutput, &events);
    client.roundtrip();
    wl_output_release(client.output);
    client.output = nullptr;
    client.roundtrip();
    server.setDensity(2.0);
    client.roundtrip();
    zxdg_output_v1_destroy(output);
    client.roundtrip();
    CHECK(!client.hasError());
}

static void anActivationRaisesTheWindow() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.activation);
    if (!client.activation) return;
    ClientWindow* w = client.createToplevel("VLC", "vlc");
    client.show(w, 320, 200);
    std::string token = requestToken(client, w->surface);
    CHECK(!token.empty());
    xdg_activation_v1_activate(client.activation, token.c_str(), w->surface);
    client.roundtrip();
    CHECK_EQ(activations(scene), size_t(1));
    CHECK(!scene.requests.empty() && scene.requests.back().first == lastWindow(scene));
    CHECK(!client.hasError());
}

static void aTokenWorksOnce() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.activation);
    if (!client.activation) return;
    ClientWindow* w = client.createToplevel("VLC", "vlc");
    client.show(w, 320, 200);
    std::string token = requestToken(client, nullptr);
    xdg_activation_v1_activate(client.activation, token.c_str(), w->surface);
    xdg_activation_v1_activate(client.activation, token.c_str(), w->surface);
    client.roundtrip();
    CHECK_EQ(activations(scene), size_t(1));
}

static void tokensDiffer() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.activation);
    if (!client.activation) return;
    std::string a = requestToken(client, nullptr);
    std::string b = requestToken(client, nullptr);
    CHECK(!a.empty());
    CHECK(a != b);
}

static void anUnknownTokenIsIgnored() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.activation);
    if (!client.activation) return;
    ClientWindow* w = client.createToplevel("VLC", "vlc");
    client.show(w, 320, 200);
    xdg_activation_v1_activate(client.activation, "made-up", w->surface);
    client.roundtrip();
    CHECK_EQ(activations(scene), size_t(0));
    CHECK(!client.hasError());
}

static void activatingASurfaceWithoutWindowDoesNothing() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.activation);
    if (!client.activation) return;
    wl_surface* plain = wl_compositor_create_surface(client.compositor);
    std::string token = requestToken(client, nullptr);
    xdg_activation_v1_activate(client.activation, token.c_str(), plain);
    client.roundtrip();
    CHECK(scene.requests.empty());
    CHECK(!client.hasError());
    wl_surface_destroy(plain);
}

static void committingATokenTwiceIsAnError() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    CHECK(client.activation);
    if (!client.activation) return;
    std::string token;
    xdg_activation_token_v1* t = xdg_activation_v1_get_activation_token(client.activation);
    xdg_activation_token_v1_add_listener(t, &kToken, &token);
    xdg_activation_token_v1_commit(t);
    xdg_activation_token_v1_commit(t);
    client.roundtrip();
    CHECK(client.hasError());
    CHECK_EQ(client.errorCode(), uint32_t(XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED));
}

// xwayland-satellite destroys a buffer it has committed when an X11 window is resized, then commits other
// state (its viewport) before the new buffer. Only attaching NULL unmaps: the window keeps its input and the
// new buffer is no "buffer before the first configure".
static void aDestroyedBufferKeepsTheWindowMapped() {
    FakeScene scene;
    pcwl::Server server(scene, {});
    TestClient client(server);
    client.pointer();
    ClientWindow* w = client.createToplevel("VLC", "vlc");
    client.roundtrip();
    w->ackLast();
    wl_buffer* first = client.createShmBuffer(320, 200);
    wl_surface_attach(w->surface, first, 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    pcwl::WindowId id = lastWindow(scene);
    wl_buffer_destroy(first);
    wl_surface_commit(w->surface);
    client.roundtrip();
    CHECK(scene.unmapped.empty());
    server.seat().pointerMotion(id, 10, 10, 1);
    client.roundtrip();
    CHECK(client.events.pointerSurface == w->surface);
    wl_surface_attach(w->surface, client.createShmBuffer(400, 300), 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    CHECK(!client.hasError());
}

int main() {
    RUN(satellitesRequiredGlobalsAreThere);
    RUN(xdgOutputAndActivationAreAdvertised);
    RUN(theXdgOutputIsTheDisplayInLogicalCoordinates);
    RUN(aDensityChangeResizesTheXdgOutput);
    RUN(anXdgOutputOutlivesItsWlOutput);
    RUN(anActivationRaisesTheWindow);
    RUN(aTokenWorksOnce);
    RUN(tokensDiffer);
    RUN(anUnknownTokenIsIgnored);
    RUN(activatingASurfaceWithoutWindowDoesNothing);
    RUN(committingATokenTwiceIsAnError);
    RUN(aDestroyedBufferKeepsTheWindowMapped);
    return CHECK_DONE();
}
