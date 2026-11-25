// zwp_linux_dmabuf_v1 4: clients share GPU buffers by dmabuf. Version 4 adds feedback: the format
// table (formats and modifiers the gralloc can describe) and the main device (the render node Mesa
// opens in the container).
#pragma once

#include <wayland-server-core.h>

#include <cstddef>
#include <vector>

#include "core/formats.h"

namespace pcwl {

class Server;

class Dmabuf {
public:
    explicit Dmabuf(Server& server);
    ~Dmabuf();

    const std::vector<FormatModifier>& formats() const { return formats_; }
    void sendFeedback(wl_resource* feedback) const;
    Server& server() const { return server_; }

private:
    Server& server_;
    std::vector<FormatModifier> formats_;
    int tableFd_ = -1;
    size_t tableSize_ = 0;
};

}  // namespace pcwl
