// pc-notifications' connection to PcWayland's bridge (/run/pc-wayland/bridge, packages/apps/PcWayland/
// BRIDGE.md): JSON lines, pictures as memfds passed with SCM_RIGHTS on the line that names them. While
// PcWayland is not there it tries again every 5 s.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "json.h"

namespace pcnotify {

constexpr char kBridgePath[] = "/run/pc-wayland/bridge";
constexpr int kReconnectMs = 5000;
constexpr size_t kMaxLineBytes = 65536;
constexpr size_t kMaxFdsPerLine = 4;

uint64_t nowMs();  // monotonic

class Bridge {
public:
    using MessageHandler = std::function<void(const Fields&)>;

    explicit Bridge(MessageHandler onMessage) : onMessage_(std::move(onMessage)) {}
    ~Bridge() { disconnect(); }
    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    // Connects when it is time to try again, and then sends `hello` first.
    void keepConnected(const std::string& hello);
    bool isConnected() const { return fd_ >= 0; }
    int fd() const { return fd_; }
    // Counts the connections made: what was agreed on one does not hold on the next.
    uint64_t connection() const { return connection_; }
    // -1 while connected or with nothing to wait for.
    int msUntilRetry() const;
    void onEvents(short revents);
    // The line (with its newline) and the fds in one message; the fds stay the caller's. False when the
    // connection is gone.
    bool send(const std::string& line, const std::vector<int>& fds = {});
    void disconnect();

private:
    bool connect();
    bool sendPart(const char* data, size_t size, const std::vector<int>& fds, size_t& sent);
    void readAvailable();

    MessageHandler onMessage_;
    int fd_ = -1;
    uint64_t connection_ = 0;
    uint64_t nextConnectMs_ = 0;
    std::string pending_;
};

}  // namespace pcnotify
