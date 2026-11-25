// The compositor thread: owns the Server and the Presenter and runs the Wayland event loop. Every
// other thread talks to it with post().
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "android/bridge.h"
#include "core/socket_dir.h"
#include "core/task_queue.h"
#include "wl/server.h"

namespace pcwl {

class Presenter;

struct StartOptions {
    std::string socketRoot;  // /data/misc/pc-wayland
    ServerConfig config;
};

class Compositor {
public:
    // Opens the socket and starts the thread; nullptr with `error` set when the socket is not usable.
    static std::unique_ptr<Compositor> start(const StartOptions& options, JavaBridge& bridge, std::string& error);
    ~Compositor();

    void post(std::function<void(Server&, Presenter&)> task);
    const std::string& socketPath() const { return socket_.path; }

private:
    Compositor(JavaBridge& bridge, ListeningSocket socket, ServerConfig config);
    void run();

    JavaBridge& bridge_;
    ListeningSocket socket_;
    ServerConfig config_;
    std::shared_ptr<TaskQueue> queue_;
    std::unique_ptr<Presenter> presenter_;
    std::unique_ptr<Server> server_;
    bool isStopping_ = false;
    std::thread thread_;
};

}  // namespace pcwl
