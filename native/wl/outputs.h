// The output (Android's display) and the protocols tied to how surfaces reach it: wl_output 4,
// wp_presentation 1, wp_viewporter 1, wp_fractional_scale_manager_v1 1. Also the
// wl_data_device_manager 3 stub: clients find it, clipboard and drag and drop come in phase 3.
#pragma once

#include <wayland-server-core.h>

#include <vector>

#include "wl/resource_list.h"

namespace pcwl {

class Server;
class Surface;

class Outputs {
public:
    explicit Outputs(Server& server);
    ~Outputs();

    // A surface became visible: wl_surface.enter, the preferred scale, the fractional scale.
    void enterSurface(Surface& surface);
    // Density or display size changed.
    void announceChanges();
    void sendPresented(ResourceList& feedbacks, uint64_t presentNs, uint32_t refreshNs,
                       uint64_t sequence, uint32_t flags);
    void sendDiscarded(ResourceList& feedbacks);

    // Bookkeeping for the bound resources (called from the bind handlers).
    void addOutput(wl_resource* resource);
    void removeOutput(wl_resource* resource);
    void addFractional(wl_resource* resource);
    void removeFractional(wl_resource* resource);
    Server& server() const { return server_; }

private:
    void sendOutputState(wl_resource* resource);

    Server& server_;
    std::vector<wl_resource*> outputs_;
    std::vector<wl_resource*> fractionals_;
};

}  // namespace pcwl
