// The outputs (one wl_output per Android display, each as its own global) and the protocols tied to how
// surfaces reach them: wl_output 4,
// zxdg_output_manager_v1 3 (the display in logical coordinates; Xwayland reads it through
// xwayland-satellite), wp_presentation 1, wp_viewporter 1, wp_fractional_scale_manager_v1 1.
#pragma once

#include <wayland-server-core.h>

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "wl/resource_list.h"
#include "wl/scene.h"

namespace pcwl {

class Server;
class Surface;

class Outputs {
public:
    // What a wl_output global is bound with: this and the display it shows.
    struct GlobalData {
        Outputs* outputs = nullptr;
        DisplayId display = kPrimaryDisplay;
    };
    explicit Outputs(Server& server);
    ~Outputs();

    // A surface became visible, or its window moved to another display: wl_surface.enter on the outputs of the
    // window's display (and leave on the others), the preferred scale, the fractional scale.
    void enterSurface(Surface& surface);
    // A display appeared, or its size, density, refresh rate or place changed. Windows on it hear the new scale.
    void setDisplay(const DisplayInfo& info);
    // The display is gone: its output goes away and its windows are shown on the primary one.
    void removeDisplay(DisplayId id);
    // The display (the primary one when [id] is unknown).
    const DisplayInfo& displayOf(DisplayId id) const;
    // The display a bound wl_output shows (xdg_toplevel.set_fullscreen names one); none for a resource that is not one.
    std::optional<DisplayId> findDisplayOfOutput(wl_resource* output) const;
    void sendPresented(ResourceList& feedbacks, DisplayId display, uint64_t presentNs, uint32_t refreshNs,
                       uint64_t sequence, uint32_t flags);
    void sendDiscarded(ResourceList& feedbacks);

    // Bookkeeping for the bound resources (called from the bind handlers).
    void addOutput(wl_resource* resource, DisplayId display);
    void removeOutput(wl_resource* resource);
    void addXdgOutput(wl_resource* xdgOutput, wl_resource* output);
    void removeXdgOutput(wl_resource* xdgOutput);
    void addFractional(wl_resource* resource, Surface* surface);
    void removeFractional(wl_resource* resource);
    void onSurfaceGone(Surface& surface);
    Server& server() const { return server_; }

private:
    struct XdgOutput {
        wl_resource* resource = nullptr;
        wl_resource* output = nullptr;  // null once the client destroyed the wl_output
    };

    struct Display {
        DisplayInfo info;
        wl_global* global = nullptr;
        std::vector<wl_resource*> resources;  // the wl_outputs clients bound to it
    };
    struct Fractional {
        wl_resource* resource = nullptr;
        Surface* surface = nullptr;
    };

    void sendOutputState(wl_resource* resource);
    void sendLogicalGeometry(wl_resource* xdgOutput);
    void createOutputGlobal(Display& display);
    void refreshWindows();
    const DisplayInfo& displayOfResource(wl_resource* output) const;
    const DisplayInfo& displayOfSurface(Surface& surface) const;

    Server& server_;
    std::map<DisplayId, Display> displays_;
    std::map<wl_resource*, DisplayId> resourceDisplay_;  // every live wl_output
    std::vector<std::unique_ptr<GlobalData>> globalData_;
    std::vector<wl_global*> removedGlobals_;             // destroyed with the compositor, not under a client
    std::vector<XdgOutput> xdgOutputs_;
    std::vector<Fractional> fractionals_;
};

}  // namespace pcwl
