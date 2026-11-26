// Drives the compositor with a real Wayland client over a socketpair, on one thread: pump() moves
// requests to the server and events back. FakeScene records what the compositor asks of Android.
#pragma once

#include <wayland-client.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "fractional-scale-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wl/scene.h"
#include "wl/server.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

namespace test {

struct FakeScene : pcwl::Scene {
    std::map<pcwl::WindowId, pcwl::WindowInfo> mapped;
    std::vector<pcwl::WindowId> unmapped;
    std::vector<pcwl::WindowInfo> changed;
    std::vector<std::pair<pcwl::WindowId, pcwl::WindowRequest>> requests;
    std::vector<std::pair<pcwl::WindowId, uint32_t>> drags;
    std::vector<pcwl::WindowFrame> frames;
    std::vector<std::optional<pcwl::CursorImage>> cursors;
    std::vector<bool> locks;
    bool keepsDmabufs = true;  // like SurfaceFlinger: a dmabuf stays locked until unlockAll()
    std::vector<pcwl::Buffer*> locked;

    void onWindowMapped(pcwl::WindowId id, const pcwl::WindowInfo& info) override { mapped[id] = info; }
    void onWindowChanged(pcwl::WindowId, const pcwl::WindowInfo& info) override { changed.push_back(info); }
    void onWindowUnmapped(pcwl::WindowId id) override { unmapped.push_back(id); }
    void onWindowRequest(pcwl::WindowId id, pcwl::WindowRequest r) override { requests.push_back({id, r}); }
    void onWindowDrag(pcwl::WindowId id, uint32_t edges) override { drags.push_back({id, edges}); }
    void present(const pcwl::WindowFrame& frame) override;
    void onCursor(pcwl::WindowId, const std::optional<pcwl::CursorImage>& image) override {
        cursors.push_back(image);
    }
    void onPointerLock(pcwl::WindowId, bool isLocked) override { locks.push_back(isLocked); }
    void unlockAll();
    const pcwl::NodeState* lastNode(pcwl::NodeId id) const;
};

struct Configure {
    int32_t width = -1;
    int32_t height = -1;
    std::vector<uint32_t> states;
    uint32_t serial = 0;
    int32_t popupX = 0, popupY = 0, popupW = 0, popupH = 0;
};

// A client-side toplevel or popup with every event it got.
struct ClientWindow {
    wl_surface* surface = nullptr;
    xdg_surface* xdg = nullptr;
    xdg_toplevel* toplevel = nullptr;
    xdg_popup* popup = nullptr;
    std::vector<Configure> configures;
    Configure pending;
    bool isClosed = false;
    bool isDone = false;  // popup_done
    std::vector<uint32_t> capabilities;
    std::vector<uint32_t> decorationModes;

    void ackLast();
};

struct Events {
    std::vector<std::string> log;  // pointer and keyboard events, in order
    double x = 0, y = 0;
    wl_surface* pointerSurface = nullptr;
    wl_surface* keyboardSurface = nullptr;
    int keymapFd = -1;
    uint32_t keymapSize = 0;
    uint32_t mods = 0;
    int32_t repeatRate = 0;
    int released = 0;
    std::vector<wl_buffer*> releasedBuffers;
    std::vector<uint32_t> frameDone;
    uint32_t fractionalScale = 0;
    int32_t outputScale = 0;
    int outputDone = 0;
    int32_t preferredBufferScale = 0;
    std::vector<std::string> surfaceEvents;
    std::vector<uint64_t> formats;  // dmabuf table entries as format << 32 ^ modifier low bits
    uint32_t tableSize = 0;
    dev_t mainDevice = 0;
    bool feedbackDone = false;
    int presented = 0;
    int discarded = 0;
    double relativeDx = 0, relativeDy = 0;
    int locked = 0, unlocked = 0;
    bool paramsFailed = false;
    wl_buffer* paramsCreated = nullptr;
};

class TestClient {
public:
    explicit TestClient(pcwl::Server& server);
    ~TestClient();

    void pump(int rounds = 4);
    void roundtrip();
    bool hasError() const { return wl_display_get_error(display) != 0; }
    uint32_t errorCode() const;

    ClientWindow* createToplevel(const char* title = nullptr, const char* appId = nullptr);
    ClientWindow* createPopup(ClientWindow* parent, xdg_positioner* positioner);
    wl_buffer* createShmBuffer(int32_t width, int32_t height, uint32_t format = WL_SHM_FORMAT_ARGB8888,
                               uint32_t fill = 0xff336699);
    void show(ClientWindow* window, int32_t width, int32_t height);  // ack, attach, commit
    wl_callback* requestFrame(wl_surface* surface);
    void watchSurface(wl_surface* surface);
    wl_pointer* pointer();
    wl_keyboard* keyboard();

    pcwl::Server& server;
    wl_display* display = nullptr;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_subcompositor* subcompositor = nullptr;
    wl_shm* shm = nullptr;
    xdg_wm_base* wmBase = nullptr;
    wl_seat* seat = nullptr;
    wl_output* output = nullptr;
    zwp_linux_dmabuf_v1* dmabuf = nullptr;
    zxdg_decoration_manager_v1* decorations = nullptr;
    wp_viewporter* viewporter = nullptr;
    wp_presentation* presentation = nullptr;
    wp_fractional_scale_manager_v1* fractional = nullptr;
    zwp_relative_pointer_manager_v1* relative = nullptr;
    zwp_pointer_constraints_v1* constraints = nullptr;
    zxdg_output_manager_v1* xdgOutputs = nullptr;
    xdg_activation_v1* activation = nullptr;
    std::vector<std::string> globals;
    std::map<std::string, uint32_t> versions;
    Events events;
    std::vector<ClientWindow*> windows;

private:
    wl_pointer* pointer_ = nullptr;
    wl_keyboard* keyboard_ = nullptr;
};

// The last window the scene learned about.
pcwl::WindowId lastWindow(const FakeScene& scene);

}  // namespace test
