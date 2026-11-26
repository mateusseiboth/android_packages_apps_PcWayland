// xdg_activation_v1 1: a client (xwayland-satellite for an X11 window asking for focus, or an app
// handing focus to another) gets a token and activates a surface with it. Activating a window asks
// Android to bring its task to the front (WindowRequest::Activate). Tokens work once.
#pragma once

#include "core/activation_tokens.h"

namespace pcwl {

class Server;

class Activation {
public:
    explicit Activation(Server& server);

    Server& server() const { return server_; }
    ActivationTokens& tokens() { return tokens_; }

private:
    Server& server_;
    ActivationTokens tokens_;
};

}  // namespace pcwl
