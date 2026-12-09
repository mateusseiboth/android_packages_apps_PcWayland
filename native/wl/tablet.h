// zwp_tablet_manager_v2 1: while Android has a stylus, every tablet seat gets one tablet with two tools,
// the pen and its eraser, with pressure, tilt and hover distance. A client with no tool of that kind (no
// tablet seat) gets the pen as the pointer instead: contact holds the left button, the stylus buttons
// are the right and middle ones. No pad: Android gives a pad's buttons as keys.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <vector>

#include "wl/scene.h"

namespace pcwl {

class Seat;
class Surface;

enum class ToolKind : uint32_t { Pen, Eraser };

// Bits of ToolSample::buttons.
constexpr uint32_t kToolButtonPrimary = 1;    // BTN_STYLUS
constexpr uint32_t kToolButtonSecondary = 2;  // BTN_STYLUS2

// One MotionEvent sample of the pen, hovering or touching.
struct ToolSample {
    double xPx = 0;  // window pixels
    double yPx = 0;
    bool isDown = false;
    double pressure = 0;  // 0 to 1
    double distance = 0;  // 0 (touching) to 1 (as far as it is still seen)
    double tiltX = 0;     // degrees, positive with the top of the pen toward the right
    double tiltY = 0;     // degrees, positive with the top of the pen toward the bottom
    uint32_t buttons = 0;
};

class Tablet {
public:
    explicit Tablet(Seat& seat);
    ~Tablet();

    void setPresent(bool isPresent);
    // The pen moved (in proximity): enters the surface under it, or stays with the one it touches.
    void toolSample(WindowId window, ToolKind kind, const ToolSample& sample, uint32_t timeMs);
    // The pen left proximity of the window (hover exit, or lifted away).
    void toolOut(WindowId window, ToolKind kind, uint32_t timeMs);
    void onSurfaceGone(Surface& surface);

    // Bookkeeping for bound resources (Binding is one zwp_tablet_seat_v2).
    struct Binding;
    void addBinding(Binding* binding);
    void removeBinding(Binding* binding);
    void setCursor(Binding& binding, wl_resource* tool, wl_resource* surface, int32_t hotspotX, int32_t hotspotY);

private:
    static constexpr size_t kTools = 2;
    struct Focus {
        WindowId window = 0;
        Surface* surface = nullptr;
        bool isEmulated = false;
        bool hasSample = false;
        ToolSample last;
    };

    void announce(Binding& binding);
    void retract(Binding& binding);
    void enter(Focus& focus, ToolKind kind, WindowId window, Surface* surface);
    void sendSample(Focus& focus, ToolKind kind, const ToolSample& sample, double x, double y, uint32_t timeMs);
    void emulateSample(Focus& focus, const ToolSample& sample, uint32_t timeMs);
    void leave(Focus& focus, ToolKind kind, uint32_t timeMs);
    template <typename F>
    void forTools(wl_client* client, ToolKind kind, F send);

    Seat& seat_;
    bool isPresent_ = false;
    std::vector<Binding*> bindings_;
    Focus focus_[kTools];
};

}  // namespace pcwl
