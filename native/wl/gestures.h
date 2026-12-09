// zwp_pointer_gestures_v1 3: a touchpad's multi-finger swipe, pinch and hold, as Android classifies them,
// go to the client under the pointer. A gesture stays with the surface it began on.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <vector>

#include "wl/scene.h"

namespace pcwl {

class Seat;
class Surface;

enum class GestureKind : uint32_t { Swipe, Pinch, Hold };

class Gestures {
public:
    explicit Gestures(Seat& seat);

    // Positions and distances are window pixels; [scale] is relative to the begin, [rotation] degrees
    // clockwise since the last update. A begin while one of the same kind is going cancels that one.
    void begin(WindowId window, GestureKind kind, uint32_t fingers, uint32_t timeMs);
    void swipeUpdate(WindowId window, double dxPx, double dyPx, uint32_t timeMs);
    void pinchUpdate(WindowId window, double dxPx, double dyPx, double scale, double rotation, uint32_t timeMs);
    void end(WindowId window, GestureKind kind, bool isCancelled, uint32_t timeMs);
    void onSurfaceGone(Surface& surface);

    void add(GestureKind kind, wl_resource* r);
    void remove(wl_resource* r);

private:
    static constexpr size_t kKinds = 3;
    struct Active {
        WindowId window = 0;
        Surface* surface = nullptr;
    };

    template <typename F>
    void forActive(WindowId window, GestureKind kind, F send);

    Seat& seat_;
    std::vector<wl_resource*> resources_[kKinds];
    Active active_[kKinds];
};

}  // namespace pcwl
