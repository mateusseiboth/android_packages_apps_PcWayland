#include "wl/outputs.h"

#include <wayland-server-protocol.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <string>

#include "core/scale.h"
#include "fractional-scale-v1-server-protocol.h"
#include "presentation-time-server-protocol.h"
#include "viewporter-server-protocol.h"
#include "xdg-output-unstable-v1-server-protocol.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/xdg.h"

namespace pcwl {
namespace {

constexpr uint32_t kOutputVersion = 4;
constexpr uint32_t kXdgOutputVersion = 3;
constexpr const char* kPrimaryName = "android-0";
constexpr const char* kPrimaryDescription = "Android display";
constexpr uint32_t kPresentationVersion = 1;
constexpr uint32_t kViewporterVersion = 1;
constexpr uint32_t kFractionalVersion = 1;

Outputs& outputsOf(wl_resource* r) { return *static_cast<Outputs*>(wl_resource_get_user_data(r)); }

wl_resource* createResource(wl_client* client, const wl_interface* interface, uint32_t version,
                            uint32_t id) {
    wl_resource* resource = wl_resource_create(client, interface, int(version), id);
    if (!resource) wl_client_post_no_memory(client);
    return resource;
}

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

// ---- wl_output ----

const struct wl_output_interface kOutputImpl = {destroyRequest};

void bindOutput(wl_client* client, void* data, uint32_t version, uint32_t id) {
    auto* global = static_cast<Outputs::GlobalData*>(data);
    wl_resource* resource = createResource(client, &wl_output_interface, version, id);
    if (!resource) return;
    wl_resource_set_implementation(resource, &kOutputImpl, global->outputs, [](wl_resource* r) {
        outputsOf(r).removeOutput(r);
    });
    global->outputs->addOutput(resource, global->display);
}

// ---- zxdg_output_manager_v1 ----

const struct zxdg_output_v1_interface kXdgOutputImpl = {destroyRequest};

void managerGetXdgOutput(wl_client* client, wl_resource* r, uint32_t id, wl_resource* output) {
    wl_resource* resource =
        createResource(client, &zxdg_output_v1_interface, uint32_t(wl_resource_get_version(r)), id);
    if (!resource) return;
    auto* outputs = static_cast<Outputs*>(wl_resource_get_user_data(r));
    wl_resource_set_implementation(resource, &kXdgOutputImpl, outputs, [](wl_resource* x) {
        outputsOf(x).removeXdgOutput(x);
    });
    outputs->addXdgOutput(resource, output);
}

const struct zxdg_output_manager_v1_interface kXdgOutputManagerImpl = {destroyRequest, managerGetXdgOutput};

void bindXdgOutputManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &zxdg_output_manager_v1_interface, version, id);
    if (resource) wl_resource_set_implementation(resource, &kXdgOutputManagerImpl, data, nullptr);
}

// ---- wp_presentation ----

void presentationFeedback(wl_client* client, wl_resource* r, wl_resource* surfaceResource, uint32_t id) {
    wl_resource* feedback = createResource(client, &wp_presentation_feedback_interface, 1, id);
    if (!feedback) return;
    wl_resource_set_implementation(feedback, nullptr, nullptr, ResourceList::unlinkOnDestroy);
    (void)r;
    Surface::from(surfaceResource)->addPendingFeedback(feedback);
}

const struct wp_presentation_interface kPresentationImpl = {destroyRequest, presentationFeedback};

void bindPresentation(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &wp_presentation_interface, version, id);
    if (!resource) return;
    wl_resource_set_implementation(resource, &kPresentationImpl, data, nullptr);
    wp_presentation_send_clock_id(resource, CLOCK_MONOTONIC);
}

// ---- wp_viewporter ----

Surface* viewportSurface(wl_resource* r) { return static_cast<Surface*>(wl_resource_get_user_data(r)); }

void viewportDestroyed(wl_resource* r) {
    Surface* surface = viewportSurface(r);
    if (!surface) return;
    surface->setViewport(nullptr);
    surface->setPendingSource(std::nullopt);
    surface->setPendingDestination(std::nullopt);
}

void viewportSetSource(wl_client*, wl_resource* r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h) {
    Surface* surface = viewportSurface(r);
    if (!surface) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE, "the surface is gone");
        return;
    }
    bool isUnset = x == wl_fixed_from_int(-1) && y == wl_fixed_from_int(-1) &&
                   w == wl_fixed_from_int(-1) && h == wl_fixed_from_int(-1);
    if (isUnset) {
        surface->setPendingSource(std::nullopt);
        return;
    }
    if (x < 0 || y < 0 || w <= 0 || h <= 0) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "bad source rectangle");
        return;
    }
    surface->setPendingSource(SourceRect{wl_fixed_to_double(x), wl_fixed_to_double(y),
                                         wl_fixed_to_double(w), wl_fixed_to_double(h)});
}

void viewportSetDestination(wl_client*, wl_resource* r, int32_t w, int32_t h) {
    Surface* surface = viewportSurface(r);
    if (!surface) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE, "the surface is gone");
        return;
    }
    if (w == -1 && h == -1) {
        surface->setPendingDestination(std::nullopt);
        return;
    }
    if (w <= 0 || h <= 0) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "bad destination size");
        return;
    }
    surface->setPendingDestination(Size{w, h});
}

const struct wp_viewport_interface kViewportImpl = {destroyRequest, viewportSetSource,
                                                    viewportSetDestination};

void viewporterGetViewport(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surfaceResource) {
    Surface* surface = Surface::from(surfaceResource);
    if (surface->viewport()) {
        wl_resource_post_error(r, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS, "the surface has a viewport");
        return;
    }
    wl_resource* resource = createResource(client, &wp_viewport_interface, 1, id);
    if (!resource) return;
    wl_resource_set_implementation(resource, &kViewportImpl, surface, viewportDestroyed);
    surface->setViewport(resource);
}

const struct wp_viewporter_interface kViewporterImpl = {destroyRequest, viewporterGetViewport};

void bindViewporter(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &wp_viewporter_interface, version, id);
    if (resource) wl_resource_set_implementation(resource, &kViewporterImpl, data, nullptr);
}

// ---- wp_fractional_scale_manager_v1 ----

const struct wp_fractional_scale_v1_interface kFractionalImpl = {destroyRequest};

void fractionalGet(wl_client* client, wl_resource* r, uint32_t id, wl_resource* surface) {
    wl_resource* resource = createResource(client, &wp_fractional_scale_v1_interface, 1, id);
    if (!resource) return;
    Outputs& outputs = outputsOf(r);
    wl_resource_set_implementation(resource, &kFractionalImpl, &outputs, [](wl_resource* f) {
        outputsOf(f).removeFractional(f);
    });
    outputs.addFractional(resource, Surface::from(surface));
}

const struct wp_fractional_scale_manager_v1_interface kFractionalManagerImpl = {destroyRequest,
                                                                                fractionalGet};

void bindFractional(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &wp_fractional_scale_manager_v1_interface, version, id);
    if (resource) wl_resource_set_implementation(resource, &kFractionalManagerImpl, data, nullptr);
}

}  // namespace

Outputs::Outputs(Server& server) : server_(server) {
    wl_display* d = server.display();
    const ServerConfig& c = server.config();
    DisplayInfo primary;
    primary.widthPx = c.displayWidthPx;
    primary.heightPx = c.displayHeightPx;
    primary.density = c.density;
    primary.refreshMilliHz = c.refreshMilliHz;
    Display& display = displays_[kPrimaryDisplay];
    display.info = primary;
    createOutputGlobal(display);
    wl_global_create(d, &zxdg_output_manager_v1_interface, kXdgOutputVersion, this, bindXdgOutputManager);
    wl_global_create(d, &wp_presentation_interface, kPresentationVersion, this, bindPresentation);
    wl_global_create(d, &wp_viewporter_interface, kViewporterVersion, this, bindViewporter);
    wl_global_create(d, &wp_fractional_scale_manager_v1_interface, kFractionalVersion, this, bindFractional);
}

Outputs::~Outputs() = default;

void Outputs::createOutputGlobal(Display& display) {
    globalData_.push_back(std::make_unique<GlobalData>(GlobalData{this, display.info.id}));
    display.global = wl_global_create(server_.display(), &wl_output_interface, kOutputVersion,
                                      globalData_.back().get(), bindOutput);
}

const DisplayInfo& Outputs::displayOf(DisplayId id) const {
    auto found = displays_.find(id);
    return found != displays_.end() ? found->second.info : displays_.at(kPrimaryDisplay).info;
}

std::optional<DisplayId> Outputs::findDisplayOfOutput(wl_resource* output) const {
    auto found = resourceDisplay_.find(output);
    if (found == resourceDisplay_.end()) return std::nullopt;
    return found->second;
}

const DisplayInfo& Outputs::displayOfResource(wl_resource* output) const {
    auto found = resourceDisplay_.find(output);
    return displayOf(found != resourceDisplay_.end() ? found->second : kPrimaryDisplay);
}

const DisplayInfo& Outputs::displayOfSurface(Surface& surface) const {
    Window* window = surface.window();
    return displayOf(window ? window->displayId : kPrimaryDisplay);
}

// ---- displays ----

void Outputs::setDisplay(const DisplayInfo& info) {
    auto [found, isNew] = displays_.try_emplace(info.id);
    found->second.info = info;
    if (isNew) createOutputGlobal(found->second);
    for (wl_resource* output : found->second.resources) sendOutputState(output);
    refreshWindows();
}

void Outputs::removeDisplay(DisplayId id) {
    auto found = displays_.find(id);
    if (id == kPrimaryDisplay || found == displays_.end()) return;
    // Its windows are on the primary display now; the clients that bound the output hear it is gone.
    Display gone = std::move(found->second);
    displays_.erase(found);
    server_.moveWindowsToPrimary(id);
    server_.forEachWindow([&](Window& window) {
        if (Surface* surface = window.surface()) {
            for (wl_resource* output : gone.resources) surface->sendLeave(output);
        }
    });
    wl_global_remove(gone.global);
    removedGlobals_.push_back(gone.global);
    refreshWindows();
}

// Every window hears the outputs it is on and their scale again.
void Outputs::refreshWindows() {
    server_.forEachWindow([&](Window& window) {
        if (Surface* surface = window.surface()) enterSurface(*surface);
    });
}

void Outputs::addOutput(wl_resource* resource, DisplayId display) {
    auto found = displays_.find(display);
    if (found == displays_.end()) return;
    found->second.resources.push_back(resource);
    resourceDisplay_[resource] = display;
    sendOutputState(resource);
}

void Outputs::removeOutput(wl_resource* resource) {
    auto known = resourceDisplay_.find(resource);
    if (known != resourceDisplay_.end()) {
        auto display = displays_.find(known->second);
        if (display != displays_.end()) std::erase(display->second.resources, resource);
        resourceDisplay_.erase(known);
    }
    for (XdgOutput& x : xdgOutputs_) {
        if (x.output == resource) x.output = nullptr;
    }
}

// Version 3 ends the events with the wl_output's done; older ones with their own.
void Outputs::addXdgOutput(wl_resource* xdgOutput, wl_resource* output) {
    xdgOutputs_.push_back({xdgOutput, output});
    sendLogicalGeometry(xdgOutput);
    if (wl_resource_get_version(xdgOutput) >= ZXDG_OUTPUT_V1_NAME_SINCE_VERSION) {
        const DisplayInfo& info = output ? displayOfResource(output) : displayOf(kPrimaryDisplay);
        std::string name = info.id == kPrimaryDisplay ? kPrimaryName : "android-" + std::to_string(info.id);
        std::string description =
            info.id == kPrimaryDisplay ? kPrimaryDescription : "Android display " + std::to_string(info.id);
        zxdg_output_v1_send_name(xdgOutput, name.c_str());
        zxdg_output_v1_send_description(xdgOutput, description.c_str());
    }
    if (wl_resource_get_version(xdgOutput) < 3) return zxdg_output_v1_send_done(xdgOutput);
    if (output && wl_resource_get_version(output) >= WL_OUTPUT_DONE_SINCE_VERSION) wl_output_send_done(output);
}

void Outputs::removeXdgOutput(wl_resource* xdgOutput) {
    std::erase_if(xdgOutputs_, [xdgOutput](const XdgOutput& x) { return x.resource == xdgOutput; });
}

void Outputs::sendLogicalGeometry(wl_resource* xdgOutput) {
    wl_resource* output = nullptr;
    for (const XdgOutput& x : xdgOutputs_) {
        if (x.resource == xdgOutput) output = x.output;
    }
    const DisplayInfo& info = output ? displayOfResource(output) : displayOf(kPrimaryDisplay);
    Size logical = logicalSizeOf(info.widthPx, info.heightPx, info.density);
    zxdg_output_v1_send_logical_position(xdgOutput, info.leftDp, info.topDp);
    zxdg_output_v1_send_logical_size(xdgOutput, logical.width, logical.height);
}

// A client binds zwp's fractional scale per surface: the scale is the one of the window's display.
void Outputs::addFractional(wl_resource* resource, Surface* surface) {
    fractionals_.push_back({resource, surface});
    wp_fractional_scale_v1_send_preferred_scale(resource, fractionalScaleFor(displayOfSurface(*surface).density));
}

void Outputs::removeFractional(wl_resource* resource) {
    std::erase_if(fractionals_, [resource](const Fractional& f) { return f.resource == resource; });
}

void Outputs::onSurfaceGone(Surface& surface) {
    std::erase_if(fractionals_, [&surface](const Fractional& f) { return f.surface == &surface; });
}

void Outputs::sendOutputState(wl_resource* r) {
    const DisplayInfo& c = displayOfResource(r);
    int version = wl_resource_get_version(r);
    wl_output_send_geometry(r, c.leftDp, c.topDp, 0, 0, WL_OUTPUT_SUBPIXEL_UNKNOWN, "LineageOS",
                            "Android display", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, c.widthPx, c.heightPx,
                        c.refreshMilliHz);
    if (version >= WL_OUTPUT_SCALE_SINCE_VERSION) wl_output_send_scale(r, outputScaleFor(c.density));
    if (version >= WL_OUTPUT_NAME_SINCE_VERSION) {
        std::string name = c.id == kPrimaryDisplay ? kPrimaryName : "android-" + std::to_string(c.id);
        std::string description = c.id == kPrimaryDisplay ? kPrimaryDescription : "Android display " + std::to_string(c.id);
        wl_output_send_name(r, name.c_str());
        wl_output_send_description(r, description.c_str());
    }
    for (const XdgOutput& x : xdgOutputs_) {
        if (x.output != r) continue;
        sendLogicalGeometry(x.resource);
        if (wl_resource_get_version(x.resource) < 3) zxdg_output_v1_send_done(x.resource);
    }
    if (version >= WL_OUTPUT_DONE_SINCE_VERSION) wl_output_send_done(r);
}

void Outputs::enterSurface(Surface& surface) {
    const DisplayInfo& shown = displayOfSurface(surface);
    for (auto& [id, display] : displays_) {
        for (wl_resource* output : display.resources) {
            if (id == shown.id) surface.sendEnterOnce(output);
            if (id != shown.id) surface.sendLeave(output);
        }
    }
    surface.sendPreferredScale(outputScaleFor(shown.density));
    for (const Fractional& f : fractionals_) {
        if (f.surface == &surface) {
            wp_fractional_scale_v1_send_preferred_scale(f.resource, fractionalScaleFor(shown.density));
        }
    }
}

void Outputs::sendPresented(ResourceList& feedbacks, DisplayId display, uint64_t presentNs, uint32_t refreshNs,
                            uint64_t sequence, uint32_t flags) {
    uint64_t seconds = presentNs / 1000000000ull;
    uint32_t nanos = uint32_t(presentNs % 1000000000ull);
    auto shown = displays_.find(display);
    feedbacks.consume([&](wl_resource* f) {
        wl_client* client = wl_resource_get_client(f);
        if (shown != displays_.end()) {
            for (wl_resource* output : shown->second.resources) {
                if (wl_resource_get_client(output) == client) wp_presentation_feedback_send_sync_output(f, output);
            }
        }
        wp_presentation_feedback_send_presented(f, uint32_t(seconds >> 32), uint32_t(seconds), nanos,
                                                refreshNs, uint32_t(sequence >> 32), uint32_t(sequence),
                                                flags);
    });
}

void Outputs::sendDiscarded(ResourceList& feedbacks) {
    feedbacks.consume([](wl_resource* f) { wp_presentation_feedback_send_discarded(f); });
}

}  // namespace pcwl
