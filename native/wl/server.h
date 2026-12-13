// The compositor: the Wayland display, its globals and the windows. Everything here runs on one
// thread (the compositor thread); Android's threads reach it through a TaskQueue (android/).
#pragma once

#include <sys/types.h>
#include <wayland-server-core.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/formats.h"
#include "core/key_grabs.h"
#include "core/keymap.h"
#include "wl/resource_list.h"
#include "wl/scene.h"

namespace pcwl {

class Surface;
class Window;
class Seat;
class Outputs;
class Dmabuf;
class Activation;
class Tray;
class Selection;
class PrimarySelection;
class Dnd;

struct ServerConfig {
    double density = 1.0;
    int32_t displayWidthPx = 1920;
    int32_t displayHeightPx = 1080;
    int32_t refreshMilliHz = 60000;
    int androidUser = 0;
    dev_t renderDevice = 0;                // linux-dmabuf main device (the GPU's render node)
    std::vector<FormatModifier> eglFormats;  // what the GPU's EGL can import
    int32_t repeatRate = 25;               // keys per second
    int32_t repeatDelayMs = 600;
};

class Server {
public:
    Server(Scene& scene, ServerConfig config);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    wl_display* display() const { return display_; }
    wl_event_loop* loop() const { return loop_; }
    Scene& scene() const { return scene_; }
    const ServerConfig& config() const { return config_; }
    Seat& seat() const { return *seat_; }
    Outputs& outputs() const { return *outputs_; }
    Tray& tray() const { return *tray_; }
    Activation& activation() const { return *activation_; }
    Selection& selection() const { return *selection_; }
    PrimarySelection& primarySelection() const { return *primarySelection_; }
    Dnd& dnd() const { return *dnd_; }

    int addSocketFd(int listeningFd);
    void dispatch(int timeoutMs);

    NodeId nextNodeId() { return ++lastNodeId_; }
    WindowId nextWindowId() { return ++lastWindowId_; }
    uint32_t nextSerial() { return wl_display_next_serial(display_); }
    uint32_t nowMs() const;

    // Windows (one per xdg_toplevel).
    void addWindow(Window* window);
    void removeWindow(Window* window);
    Window* findWindow(WindowId id) const;
    void schedulePresent(Window& window);
    void onSurfaceCreated(Surface& surface);
    void onSurfaceCommitted(Surface& surface);
    void onSurfaceDestroyed(Surface& surface);

    // From Android.
    void attachWindow(WindowId id, int32_t widthPx, int32_t heightPx);
    void resizeWindow(WindowId id, int32_t widthPx, int32_t heightPx);
    void detachWindow(WindowId id);
    void setWindowFocus(WindowId id, bool isFocused);
    void setWindowStates(WindowId id, bool isMaximized, bool isFullscreen, bool isSuspended);
    void closeWindow(WindowId id);
    // The host pid of the client of a window (what pc-containerd's `kill` takes); 0 when unknown.
    int clientPidOf(WindowId id) const;
    // A client that never answers closeWindow: the window goes (the scene hears it unmapped) so none outlives it.
    // Ending the client's process is pc-containerd's work (Kotlin asks it first).
    void forceCloseWindow(WindowId id);
    void setDensity(double density);
    // The displays: one wl_output each, with its own scale, size, refresh rate and place. Windows start on the
    // primary one and move when Android's window does.
    void setDisplay(const DisplayInfo& info);
    void removeDisplay(DisplayId id);
    void setWindowDisplay(WindowId id, DisplayId display);
    void moveWindowsToPrimary(DisplayId from);
    // The container a window's app runs in, and what that container's screen reader grabbed (none: cleared).
    void setWindowContainer(WindowId id, std::string container);
    void setKeyGrabs(const std::string& container, KeyGrabs grabs);
    const KeyGrabs* keyGrabsOf(const std::string& container) const;
    // The display [window] shows on, and its density: its pixels over logical coordinates.
    const DisplayInfo& displayOf(const Window& window) const;
    double densityOf(const Window& window) const { return displayOf(window).density; }
    double densityOf(WindowId id) const;
    template <typename F>
    void forEachWindow(F fn) {
        for (auto& entry : windows_) fn(*entry.second);
    }
    void setKeymap(const std::vector<KeyLevels>& keys);

    // From the presenter.
    void onFrameLatched(uint64_t frameId, uint32_t timeMs);
    void onFramePresented(uint64_t frameId, uint64_t presentNs, uint32_t refreshNs, uint64_t sequence,
                          uint32_t flags);
    void onFrameDiscarded(uint64_t frameId);

private:
    struct PendingFrame {
        ResourceList callbacks;
        ResourceList feedbacks;
        WindowId window = 0;
        bool isLatched = false;
    };

    static void presentIdle(void* data);
    static int onThrottleTimer(void* data);
    void presentNow(Window& window);
    void collectFrameResources(Window& window, PendingFrame& frame);
    void releaseFinishedFrame(uint64_t frameId);
    void fireThrottledCallbacks();

    Scene& scene_;
    ServerConfig config_;
    wl_display* display_;
    wl_event_loop* loop_;
    wl_event_source* throttleTimer_ = nullptr;
    std::unique_ptr<Seat> seat_;
    std::unique_ptr<Outputs> outputs_;
    std::unique_ptr<Dmabuf> dmabuf_;
    std::unique_ptr<Activation> activation_;
    std::unique_ptr<Tray> tray_;
    std::unique_ptr<Selection> selection_;
    std::unique_ptr<PrimarySelection> primarySelection_;
    std::unique_ptr<Dnd> dnd_;
    std::map<WindowId, Window*> windows_;
    std::map<std::string, KeyGrabs> keyGrabs_;
    std::vector<WindowId> presentQueue_;
    std::map<uint64_t, std::unique_ptr<PendingFrame>> frames_;
    std::vector<Surface*> surfaces_;
    NodeId lastNodeId_ = 0;
    WindowId lastWindowId_ = 0;
    uint64_t lastFrameId_ = 0;
};

}  // namespace pcwl
