#include "wl/activation.h"

#include "wl/server.h"
#include "wl/surface.h"
#include "wl/xdg.h"
#include "xdg-activation-v1-server-protocol.h"

namespace pcwl {
namespace {

constexpr uint32_t kActivationVersion = 1;

Activation& activationOf(wl_resource* r) { return *static_cast<Activation*>(wl_resource_get_user_data(r)); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

// ---- xdg_activation_token_v1 ----
// The serial, app id and surface only matter to a compositor that refuses focus stealing; Android
// windows here are raised on request, so they are accepted and not kept.

struct TokenRequest {
    Activation& activation;
    bool isCommitted = false;
};

TokenRequest& tokenOf(wl_resource* r) { return *static_cast<TokenRequest*>(wl_resource_get_user_data(r)); }

void tokenSetSerial(wl_client*, wl_resource*, uint32_t, wl_resource*) {}
void tokenSetAppId(wl_client*, wl_resource*, const char*) {}
void tokenSetSurface(wl_client*, wl_resource*, wl_resource*) {}

void tokenCommit(wl_client*, wl_resource* r) {
    TokenRequest& request = tokenOf(r);
    if (request.isCommitted) {
        wl_resource_post_error(r, XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED, "the token was already committed");
        return;
    }
    request.isCommitted = true;
    xdg_activation_token_v1_send_done(r, request.activation.tokens().issue().c_str());
}

const struct xdg_activation_token_v1_interface kTokenImpl = {tokenSetSerial, tokenSetAppId, tokenSetSurface,
                                                              tokenCommit, destroyRequest};

// ---- xdg_activation_v1 ----

void getActivationToken(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &xdg_activation_token_v1_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kTokenImpl, new TokenRequest{activationOf(r)},
                                   [](wl_resource* t) { delete &tokenOf(t); });
}

void activate(wl_client*, wl_resource* r, const char* token, wl_resource* surfaceResource) {
    Activation& activation = activationOf(r);
    if (!activation.tokens().take(token)) return;
    Surface* surface = Surface::from(surfaceResource);
    Window* window = surface ? surface->window() : nullptr;
    if (!window || !window->hasAnnounced) return;
    activation.server().scene().onWindowRequest(window->id(), WindowRequest::Activate);
}

const struct xdg_activation_v1_interface kActivationImpl = {destroyRequest, getActivationToken, activate};

void bindActivation(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &xdg_activation_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kActivationImpl, data, nullptr);
}

}  // namespace

Activation::Activation(Server& server) : server_(server) {
    wl_global_create(server.display(), &xdg_activation_v1_interface, kActivationVersion, this, bindActivation);
}

}  // namespace pcwl
