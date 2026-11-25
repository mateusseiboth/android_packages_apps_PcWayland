#include "android/compositor.h"

#include <log/log.h>
#include <poll.h>

#include "android/presenter.h"

namespace pcwl {

std::unique_ptr<Compositor> Compositor::start(const StartOptions& options, JavaBridge& bridge, std::string& error) {
    std::string dir = socketDirFor(options.socketRoot, options.config.androidUser);
    ListeningSocket socket = openListeningSocket(dir, "wayland-0");
    if (socket.fd < 0) {
        error = socket.error;
        return nullptr;
    }
    std::unique_ptr<Compositor> compositor(new Compositor(bridge, socket, options.config));
    compositor->thread_ = std::thread([c = compositor.get()] { c->run(); });
    return compositor;
}

Compositor::Compositor(JavaBridge& bridge, ListeningSocket socket, ServerConfig config)
    : bridge_(bridge), socket_(std::move(socket)), config_(std::move(config)),
      queue_(std::make_shared<TaskQueue>()) {}

Compositor::~Compositor() {
    post([this](Server&, Presenter&) { isStopping_ = true; });
    if (thread_.joinable()) thread_.join();
    closeListeningSocket(socket_);
}

void Compositor::post(std::function<void(Server&, Presenter&)> task) {
    queue_->post([this, task = std::move(task)] { task(*server_, *presenter_); });
}

void Compositor::run() {
    presenter_ = std::make_unique<Presenter>(bridge_, queue_, uint32_t(config_.androidUser));
    server_ = std::make_unique<Server>(*presenter_, config_);
    presenter_->setServer(server_.get());
    if (server_->addSocketFd(socket_.fd) != 0) ALOGE("wayland: cannot serve %s", socket_.path.c_str());
    ALOGI("wayland: serving %s", socket_.path.c_str());
    pollfd fds[2] = {{wl_event_loop_get_fd(server_->loop()), POLLIN, 0}, {queue_->fd(), POLLIN, 0}};
    while (!isStopping_) {
        server_->dispatch(0);
        poll(fds, 2, -1);
        if (fds[1].revents & POLLIN) queue_->runPending();
    }
    server_.reset();
    presenter_.reset();
    bridge_.onThreadExit();
}

}  // namespace pcwl
