#include "wl/outputs.h"

#include <wayland-server-protocol.h>

#include <algorithm>
#include <cmath>
#include <ctime>

#include "core/scale.h"
#include "fractional-scale-v1-server-protocol.h"
#include "presentation-time-server-protocol.h"
#include "viewporter-server-protocol.h"
#include "xdg-output-unstable-v1-server-protocol.h"
#include "wl/server.h"
#include "wl/surface.h"

namespace pcwl {
namespace {

constexpr uint32_t kOutputVersion = 4;
constexpr uint32_t kXdgOutputVersion = 3;
constexpr const char* kOutputName = "android-0";
constexpr const char* kOutputDescription = "Android display";
constexpr uint32_t kPresentationVersion = 1;
constexpr uint32_t kViewporterVersion = 1;
constexpr uint32_t kFractionalVersion = 1;
constexpr uint32_t kDataDeviceVersion = 3;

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
    wl_resource* resource = createResource(client, &wl_output_interface, version, id);
    if (!resource) return;
    auto* outputs = static_cast<Outputs*>(data);
    wl_resource_set_implementation(resource, &kOutputImpl, outputs, [](wl_resource* r) {
        outputsOf(r).removeOutput(r);
    });
    outputs->addOutput(resource);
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

void fractionalGet(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    wl_resource* resource = createResource(client, &wp_fractional_scale_v1_interface, 1, id);
    if (!resource) return;
    Outputs& outputs = outputsOf(r);
    wl_resource_set_implementation(resource, &kFractionalImpl, &outputs, [](wl_resource* f) {
        outputsOf(f).removeFractional(f);
    });
    outputs.addFractional(resource);
}

const struct wp_fractional_scale_manager_v1_interface kFractionalManagerImpl = {destroyRequest,
                                                                                fractionalGet};

void bindFractional(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &wp_fractional_scale_manager_v1_interface, version, id);
    if (resource) wl_resource_set_implementation(resource, &kFractionalManagerImpl, data, nullptr);
}

// ---- wl_data_device_manager (stub until clipboard and drag and drop) ----

void sourceOffer(wl_client*, wl_resource*, const char*) {}
void sourceSetActions(wl_client*, wl_resource*, uint32_t) {}

const struct wl_data_source_interface kDataSourceImpl = {sourceOffer, destroyRequest, sourceSetActions};

// The selection and drags go nowhere yet: the source learns it is no longer used.
void cancelSource(wl_resource* source) {
    if (source) wl_data_source_send_cancelled(source);
}

void deviceStartDrag(wl_client*, wl_resource*, wl_resource* source, wl_resource*, wl_resource*, uint32_t) {
    cancelSource(source);
}
void deviceSetSelection(wl_client*, wl_resource*, wl_resource* source, uint32_t) { cancelSource(source); }

const struct wl_data_device_interface kDataDeviceImpl = {deviceStartDrag, deviceSetSelection, destroyRequest};

void managerCreateSource(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource =
        createResource(client, &wl_data_source_interface, uint32_t(wl_resource_get_version(r)), id);
    if (resource) wl_resource_set_implementation(resource, &kDataSourceImpl, nullptr, nullptr);
}

void managerGetDevice(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    wl_resource* resource =
        createResource(client, &wl_data_device_interface, uint32_t(wl_resource_get_version(r)), id);
    if (resource) wl_resource_set_implementation(resource, &kDataDeviceImpl, nullptr, nullptr);
}

const struct wl_data_device_manager_interface kDataDeviceManagerImpl = {managerCreateSource,
                                                                        managerGetDevice};

void bindDataDeviceManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &wl_data_device_manager_interface, version, id);
    if (resource) wl_resource_set_implementation(resource, &kDataDeviceManagerImpl, data, nullptr);
}

}  // namespace

Outputs::Outputs(Server& server) : server_(server) {
    wl_display* d = server.display();
    wl_global_create(d, &wl_output_interface, kOutputVersion, this, bindOutput);
    wl_global_create(d, &zxdg_output_manager_v1_interface, kXdgOutputVersion, this, bindXdgOutputManager);
    wl_global_create(d, &wp_presentation_interface, kPresentationVersion, this, bindPresentation);
    wl_global_create(d, &wp_viewporter_interface, kViewporterVersion, this, bindViewporter);
    wl_global_create(d, &wp_fractional_scale_manager_v1_interface, kFractionalVersion, this, bindFractional);
    wl_global_create(d, &wl_data_device_manager_interface, kDataDeviceVersion, this, bindDataDeviceManager);
}

Outputs::~Outputs() = default;

void Outputs::addOutput(wl_resource* resource) {
    outputs_.push_back(resource);
    sendOutputState(resource);
}

void Outputs::removeOutput(wl_resource* resource) {
    std::erase(outputs_, resource);
    for (XdgOutput& x : xdgOutputs_) {
        if (x.output == resource) x.output = nullptr;
    }
}

// Version 3 ends the events with the wl_output's done; older ones with their own.
void Outputs::addXdgOutput(wl_resource* xdgOutput, wl_resource* output) {
    xdgOutputs_.push_back({xdgOutput, output});
    sendLogicalGeometry(xdgOutput);
    if (wl_resource_get_version(xdgOutput) >= ZXDG_OUTPUT_V1_NAME_SINCE_VERSION) {
        zxdg_output_v1_send_name(xdgOutput, kOutputName);
        zxdg_output_v1_send_description(xdgOutput, kOutputDescription);
    }
    if (wl_resource_get_version(xdgOutput) < 3) return zxdg_output_v1_send_done(xdgOutput);
    if (output && wl_resource_get_version(output) >= WL_OUTPUT_DONE_SINCE_VERSION) wl_output_send_done(output);
}

void Outputs::removeXdgOutput(wl_resource* xdgOutput) {
    std::erase_if(xdgOutputs_, [xdgOutput](const XdgOutput& x) { return x.resource == xdgOutput; });
}

void Outputs::sendLogicalGeometry(wl_resource* xdgOutput) {
    const ServerConfig& c = server_.config();
    Size logical = logicalSizeOf(c.displayWidthPx, c.displayHeightPx, c.density);
    zxdg_output_v1_send_logical_position(xdgOutput, 0, 0);
    zxdg_output_v1_send_logical_size(xdgOutput, logical.width, logical.height);
}

void Outputs::addFractional(wl_resource* resource) {
    fractionals_.push_back(resource);
    wp_fractional_scale_v1_send_preferred_scale(resource, fractionalScaleFor(server_.config().density));
}

void Outputs::removeFractional(wl_resource* resource) { std::erase(fractionals_, resource); }

void Outputs::sendOutputState(wl_resource* r) {
    const ServerConfig& c = server_.config();
    int version = wl_resource_get_version(r);
    wl_output_send_geometry(r, 0, 0, 0, 0, WL_OUTPUT_SUBPIXEL_UNKNOWN, "LineageOS", "Android display",
                            WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, c.displayWidthPx,
                        c.displayHeightPx, c.refreshMilliHz);
    if (version >= WL_OUTPUT_SCALE_SINCE_VERSION) wl_output_send_scale(r, outputScaleFor(c.density));
    if (version >= WL_OUTPUT_NAME_SINCE_VERSION) {
        wl_output_send_name(r, kOutputName);
        wl_output_send_description(r, kOutputDescription);
    }
    for (const XdgOutput& x : xdgOutputs_) {
        if (x.output != r) continue;
        sendLogicalGeometry(x.resource);
        if (wl_resource_get_version(x.resource) < 3) zxdg_output_v1_send_done(x.resource);
    }
    if (version >= WL_OUTPUT_DONE_SINCE_VERSION) wl_output_send_done(r);
}

void Outputs::enterSurface(Surface& surface) {
    for (wl_resource* output : outputs_) surface.sendEnterOnce(output);
    surface.sendPreferredScale(outputScaleFor(server_.config().density));
}

void Outputs::announceChanges() {
    for (wl_resource* output : outputs_) sendOutputState(output);
    for (wl_resource* f : fractionals_) {
        wp_fractional_scale_v1_send_preferred_scale(f, fractionalScaleFor(server_.config().density));
    }
}

void Outputs::sendPresented(ResourceList& feedbacks, uint64_t presentNs, uint32_t refreshNs,
                            uint64_t sequence, uint32_t flags) {
    uint64_t seconds = presentNs / 1000000000ull;
    uint32_t nanos = uint32_t(presentNs % 1000000000ull);
    feedbacks.consume([&](wl_resource* f) {
        wl_client* client = wl_resource_get_client(f);
        for (wl_resource* output : outputs_) {
            if (wl_resource_get_client(output) == client) wp_presentation_feedback_send_sync_output(f, output);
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
