#include "tests/harness.hh"

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>

#include "wl/buffer.h"

namespace test {

void FakeScene::present(const pcwl::WindowFrame& frame) {
    for (const pcwl::NodeState& node : frame.nodes) {
        if (!node.hasNewBuffer || !node.buffer) continue;
        if (node.buffer->kind() == pcwl::Buffer::Kind::Dmabuf && keepsDmabufs) {
            node.buffer->lock();
            locked.push_back(node.buffer);
        }
    }
    frames.push_back(frame);
}

void FakeScene::unlockAll() {
    for (pcwl::Buffer* b : locked) b->unlock();
    locked.clear();
}

const pcwl::NodeState* FakeScene::lastNode(pcwl::NodeId id) const {
    for (auto f = frames.rbegin(); f != frames.rend(); ++f) {
        for (const pcwl::NodeState& n : f->nodes) {
            if (n.id == id) return &n;
        }
    }
    return nullptr;
}

pcwl::WindowId lastWindow(const FakeScene& scene) {
    return scene.mapped.empty() ? 0 : scene.mapped.rbegin()->first;
}

void ClientWindow::ackLast() { xdg_surface_ack_configure(xdg, configures.back().serial); }

namespace {

extern const wl_output_listener kOutput;

template <typename T>
T* bindGlobal(wl_registry* registry, uint32_t name, const wl_interface* interface, uint32_t version) {
    return static_cast<T*>(wl_registry_bind(registry, name, interface, version));
}

void onGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    auto* c = static_cast<TestClient*>(data);
    c->globals.push_back(interface);
    c->versions[interface] = version;
    std::string i = interface;
    if (i == "wl_compositor") c->compositor = bindGlobal<wl_compositor>(registry, name, &wl_compositor_interface, 6);
    if (i == "wl_subcompositor") c->subcompositor = bindGlobal<wl_subcompositor>(registry, name, &wl_subcompositor_interface, 1);
    if (i == "wl_shm") c->shm = bindGlobal<wl_shm>(registry, name, &wl_shm_interface, 1);
    if (i == "xdg_wm_base") c->wmBase = bindGlobal<xdg_wm_base>(registry, name, &xdg_wm_base_interface, 6);
    if (i == "wl_seat") c->seat = bindGlobal<wl_seat>(registry, name, &wl_seat_interface, 9);
    if (i == "wl_output") {
        c->output = bindGlobal<wl_output>(registry, name, &wl_output_interface, 4);
        wl_output_add_listener(c->output, &kOutput, &c->events);
    }
    if (i == "zwp_linux_dmabuf_v1") c->dmabuf = bindGlobal<zwp_linux_dmabuf_v1>(registry, name, &zwp_linux_dmabuf_v1_interface, 4);
    if (i == "zxdg_decoration_manager_v1") c->decorations = bindGlobal<zxdg_decoration_manager_v1>(registry, name, &zxdg_decoration_manager_v1_interface, 1);
    if (i == "wp_viewporter") c->viewporter = bindGlobal<wp_viewporter>(registry, name, &wp_viewporter_interface, 1);
    if (i == "wp_presentation") c->presentation = bindGlobal<wp_presentation>(registry, name, &wp_presentation_interface, 1);
    if (i == "wp_fractional_scale_manager_v1") c->fractional = bindGlobal<wp_fractional_scale_manager_v1>(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    if (i == "zwp_relative_pointer_manager_v1") c->relative = bindGlobal<zwp_relative_pointer_manager_v1>(registry, name, &zwp_relative_pointer_manager_v1_interface, 1);
    if (i == "zxdg_output_manager_v1") c->xdgOutputs = bindGlobal<zxdg_output_manager_v1>(registry, name, &zxdg_output_manager_v1_interface, 3);
    if (i == "xdg_activation_v1") c->activation = bindGlobal<xdg_activation_v1>(registry, name, &xdg_activation_v1_interface, 1);
    if (i == "zwp_pointer_constraints_v1") c->constraints = bindGlobal<zwp_pointer_constraints_v1>(registry, name, &zwp_pointer_constraints_v1_interface, 1);
}

void onGlobalRemove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener kRegistry = {onGlobal, onGlobalRemove};

void onPing(void*, xdg_wm_base* base, uint32_t serial) { xdg_wm_base_pong(base, serial); }
const xdg_wm_base_listener kWmBase = {onPing};

void onOutputGeometry(void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {}
void onOutputMode(void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {}
void onOutputDone(void* data, wl_output*) { static_cast<Events*>(data)->outputDone++; }
void onOutputScale(void* data, wl_output*, int32_t scale) { static_cast<Events*>(data)->outputScale = scale; }
void onOutputName(void*, wl_output*, const char*) {}
void onOutputDescription(void*, wl_output*, const char*) {}
extern const wl_output_listener kOutput = {onOutputGeometry, onOutputMode, onOutputDone, onOutputScale, onOutputName, onOutputDescription};

// xdg_surface / toplevel / popup
void onXdgConfigure(void* data, xdg_surface*, uint32_t serial) {
    auto* w = static_cast<ClientWindow*>(data);
    w->pending.serial = serial;
    w->configures.push_back(w->pending);
}
const xdg_surface_listener kXdgSurface = {onXdgConfigure};

void onToplevelConfigure(void* data, xdg_toplevel*, int32_t width, int32_t height, wl_array* states) {
    auto* w = static_cast<ClientWindow*>(data);
    w->pending.width = width;
    w->pending.height = height;
    w->pending.states.clear();
    for (uint32_t* s = static_cast<uint32_t*>(states->data);
         reinterpret_cast<char*>(s) < static_cast<char*>(states->data) + states->size; s++) {
        w->pending.states.push_back(*s);
    }
}
void onToplevelClose(void* data, xdg_toplevel*) { static_cast<ClientWindow*>(data)->isClosed = true; }
void onToplevelBounds(void*, xdg_toplevel*, int32_t, int32_t) {}
void onToplevelCapabilities(void* data, xdg_toplevel*, wl_array* caps) {
    auto* w = static_cast<ClientWindow*>(data);
    for (uint32_t* c = static_cast<uint32_t*>(caps->data);
         reinterpret_cast<char*>(c) < static_cast<char*>(caps->data) + caps->size; c++) {
        w->capabilities.push_back(*c);
    }
}
const xdg_toplevel_listener kToplevel = {onToplevelConfigure, onToplevelClose, onToplevelBounds, onToplevelCapabilities};

void onPopupConfigure(void* data, xdg_popup*, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto* win = static_cast<ClientWindow*>(data);
    win->pending.popupX = x;
    win->pending.popupY = y;
    win->pending.popupW = w;
    win->pending.popupH = h;
}
void onPopupDone(void* data, xdg_popup*) { static_cast<ClientWindow*>(data)->isDone = true; }
void onPopupRepositioned(void*, xdg_popup*, uint32_t) {}
const xdg_popup_listener kPopup = {onPopupConfigure, onPopupDone, onPopupRepositioned};

void onBufferRelease(void* data, wl_buffer* buffer) {
    auto* e = static_cast<Events*>(data);
    e->released++;
    e->releasedBuffers.push_back(buffer);
}
const wl_buffer_listener kBuffer = {onBufferRelease};

void onFrameDone(void* data, wl_callback* callback, uint32_t time) {
    static_cast<Events*>(data)->frameDone.push_back(time);
    wl_callback_destroy(callback);
}
const wl_callback_listener kFrame = {onFrameDone};

void onSurfaceEnter(void* data, wl_surface*, wl_output*) { static_cast<Events*>(data)->surfaceEvents.push_back("enter"); }
void onSurfaceLeave(void* data, wl_surface*, wl_output*) { static_cast<Events*>(data)->surfaceEvents.push_back("leave"); }
void onPreferredScale(void* data, wl_surface*, int32_t scale) { static_cast<Events*>(data)->preferredBufferScale = scale; }
void onPreferredTransform(void*, wl_surface*, uint32_t) {}
const wl_surface_listener kSurface = {onSurfaceEnter, onSurfaceLeave, onPreferredScale, onPreferredTransform};

// pointer
void onEnter(void* data, wl_pointer*, uint32_t, wl_surface* s, wl_fixed_t x, wl_fixed_t y) {
    auto* e = static_cast<Events*>(data);
    e->pointerSurface = s;
    e->x = wl_fixed_to_double(x);
    e->y = wl_fixed_to_double(y);
    e->log.push_back("enter");
}
void onLeave(void* data, wl_pointer*, uint32_t, wl_surface*) {
    auto* e = static_cast<Events*>(data);
    e->pointerSurface = nullptr;
    e->log.push_back("leave");
}
void onMotion(void* data, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
    auto* e = static_cast<Events*>(data);
    e->x = wl_fixed_to_double(x);
    e->y = wl_fixed_to_double(y);
    e->log.push_back("motion");
}
void onButton(void* data, wl_pointer*, uint32_t, uint32_t, uint32_t button, uint32_t state) {
    static_cast<Events*>(data)->log.push_back("button " + std::to_string(button) + " " + std::to_string(state));
}
void onAxis(void* data, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t value) {
    static_cast<Events*>(data)->log.push_back("axis " + std::to_string(axis) + " " +
                                              std::to_string(int(wl_fixed_to_double(value))));
}
void onFrame(void* data, wl_pointer*) { static_cast<Events*>(data)->log.push_back("frame"); }
void onAxisSource(void* data, wl_pointer*, uint32_t source) {
    static_cast<Events*>(data)->log.push_back("source " + std::to_string(source));
}
void onAxisStop(void* data, wl_pointer*, uint32_t, uint32_t axis) {
    static_cast<Events*>(data)->log.push_back("stop " + std::to_string(axis));
}
void onAxisDiscrete(void* data, wl_pointer*, uint32_t, int32_t d) {
    static_cast<Events*>(data)->log.push_back("discrete " + std::to_string(d));
}
void onAxisValue120(void* data, wl_pointer*, uint32_t, int32_t v) {
    static_cast<Events*>(data)->log.push_back("value120 " + std::to_string(v));
}
void onAxisDirection(void*, wl_pointer*, uint32_t, uint32_t) {}
const wl_pointer_listener kPointer = {onEnter, onLeave, onMotion, onButton, onAxis, onFrame, onAxisSource,
                                      onAxisStop, onAxisDiscrete, onAxisValue120, onAxisDirection};

// keyboard
void onKeymap(void* data, wl_keyboard*, uint32_t, int32_t fd, uint32_t size) {
    auto* e = static_cast<Events*>(data);
    if (e->keymapFd >= 0) close(e->keymapFd);
    e->keymapFd = fd;
    e->keymapSize = size;
}
void onKeyEnter(void* data, wl_keyboard*, uint32_t, wl_surface* s, wl_array*) {
    auto* e = static_cast<Events*>(data);
    e->keyboardSurface = s;
    e->log.push_back("key-enter");
}
void onKeyLeave(void* data, wl_keyboard*, uint32_t, wl_surface*) {
    auto* e = static_cast<Events*>(data);
    e->keyboardSurface = nullptr;
    e->log.push_back("key-leave");
}
void onKey(void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
    static_cast<Events*>(data)->log.push_back("key " + std::to_string(key) + " " + std::to_string(state));
}
void onModifiers(void* data, wl_keyboard*, uint32_t, uint32_t depressed, uint32_t, uint32_t, uint32_t) {
    static_cast<Events*>(data)->mods = depressed;
}
void onRepeat(void* data, wl_keyboard*, int32_t rate, int32_t) { static_cast<Events*>(data)->repeatRate = rate; }
const wl_keyboard_listener kKeyboard = {onKeymap, onKeyEnter, onKeyLeave, onKey, onModifiers, onRepeat};

}  // namespace

TestClient::TestClient(pcwl::Server& s) : server(s) {
    int fds[2];
    socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds);
    wl_client_create(server.display(), fds[0]);
    display = wl_display_connect_to_fd(fds[1]);
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &kRegistry, this);
    roundtrip();
    if (wmBase) xdg_wm_base_add_listener(wmBase, &kWmBase, this);
}

TestClient::~TestClient() {
    if (events.keymapFd >= 0) close(events.keymapFd);
    for (ClientWindow* w : windows) delete w;
    wl_display_disconnect(display);
    server.dispatch(0);
}

uint32_t TestClient::errorCode() const {
    const wl_interface* interface = nullptr;
    uint32_t id = 0;
    return wl_display_get_protocol_error(display, &interface, &id);
}

void TestClient::pump(int rounds) {
    for (int i = 0; i < rounds; i++) {
        wl_display_flush(display);
        server.dispatch(0);
        while (wl_display_prepare_read(display) != 0) wl_display_dispatch_pending(display);
        pollfd pfd{wl_display_get_fd(display), POLLIN, 0};
        if (poll(&pfd, 1, 0) > 0) {
            wl_display_read_events(display);
        } else {
            wl_display_cancel_read(display);
        }
        wl_display_dispatch_pending(display);
    }
}

void TestClient::roundtrip() {
    for (int pass = 0; pass < 2; pass++) {
        bool done = false;
        wl_callback* sync = wl_display_sync(display);
        static const wl_callback_listener kSync = {
            [](void* d, wl_callback* cb, uint32_t) {
                *static_cast<bool*>(d) = true;
                wl_callback_destroy(cb);
            }};
        wl_callback_add_listener(sync, &kSync, &done);
        for (int i = 0; i < 100 && !done && !hasError(); i++) pump(1);
    }
}

ClientWindow* TestClient::createToplevel(const char* title, const char* appId) {
    auto* w = new ClientWindow();
    windows.push_back(w);
    w->surface = wl_compositor_create_surface(compositor);
    watchSurface(w->surface);
    w->xdg = xdg_wm_base_get_xdg_surface(wmBase, w->surface);
    xdg_surface_add_listener(w->xdg, &kXdgSurface, w);
    w->toplevel = xdg_surface_get_toplevel(w->xdg);
    xdg_toplevel_add_listener(w->toplevel, &kToplevel, w);
    if (title) xdg_toplevel_set_title(w->toplevel, title);
    if (appId) xdg_toplevel_set_app_id(w->toplevel, appId);
    wl_surface_commit(w->surface);
    roundtrip();
    return w;
}

ClientWindow* TestClient::createPopup(ClientWindow* parent, xdg_positioner* positioner) {
    auto* w = new ClientWindow();
    windows.push_back(w);
    w->surface = wl_compositor_create_surface(compositor);
    w->xdg = xdg_wm_base_get_xdg_surface(wmBase, w->surface);
    xdg_surface_add_listener(w->xdg, &kXdgSurface, w);
    w->popup = xdg_surface_get_popup(w->xdg, parent->xdg, positioner);
    xdg_popup_add_listener(w->popup, &kPopup, w);
    return w;
}

wl_buffer* TestClient::createShmBuffer(int32_t width, int32_t height, uint32_t format, uint32_t fill) {
    int32_t stride = width * 4;
    int32_t size = stride * height;
    int fd = memfd_create("test-shm", MFD_CLOEXEC);
    if (ftruncate(fd, size) != 0) return nullptr;
    auto* pixels = static_cast<uint32_t*>(mmap(nullptr, size_t(size), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    for (int32_t i = 0; i < width * height; i++) pixels[i] = fill;
    munmap(pixels, size_t(size));
    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, size);
    wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_buffer_add_listener(buffer, &kBuffer, &events);
    return buffer;
}

void TestClient::show(ClientWindow* window, int32_t width, int32_t height) {
    window->ackLast();
    wl_surface_attach(window->surface, createShmBuffer(width, height), 0, 0);
    wl_surface_damage_buffer(window->surface, 0, 0, width, height);
    wl_surface_commit(window->surface);
    roundtrip();
}

wl_callback* TestClient::requestFrame(wl_surface* surface) {
    wl_callback* callback = wl_surface_frame(surface);
    wl_callback_add_listener(callback, &kFrame, &events);
    return callback;
}

void TestClient::watchSurface(wl_surface* surface) { wl_surface_add_listener(surface, &kSurface, &events); }

wl_pointer* TestClient::pointer() {
    if (!pointer_) {
        pointer_ = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(pointer_, &kPointer, &events);
        roundtrip();
    }
    return pointer_;
}

wl_keyboard* TestClient::keyboard() {
    if (!keyboard_) {
        keyboard_ = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(keyboard_, &kKeyboard, &events);
        roundtrip();
    }
    return keyboard_;
}

}  // namespace test
