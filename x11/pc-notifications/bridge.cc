#include "bridge.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace pcnotify {
namespace {

// A PcWayland that stops reading must not stop the session bus with it.
constexpr timeval kSendTimeout = {2, 0};

}  // namespace

uint64_t nowMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000 + uint64_t(ts.tv_nsec) / 1000000;
}

bool Bridge::connect() {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, kBridgePath, sizeof address.sun_path - 1);
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        close(fd);
        return false;
    }
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &kSendTimeout, sizeof kSendTimeout);
    fd_ = fd;
    connection_++;
    pending_.clear();
    closeQueuedFds();
    return true;
}

void Bridge::keepConnected(const std::string& hello) {
    if (fd_ >= 0 || nowMs() < nextConnectMs_) return;
    if (!connect()) {
        nextConnectMs_ = nowMs() + kReconnectMs;
        return;
    }
    send(hello);
}

int Bridge::msUntilRetry() const {
    if (fd_ >= 0) return -1;
    uint64_t now = nowMs();
    return nextConnectMs_ > now ? int(nextConnectMs_ - now) : 0;
}

void Bridge::disconnect() {
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    pending_.clear();
    closeQueuedFds();
    nextConnectMs_ = nowMs() + kReconnectMs;
}

void Bridge::closeQueuedFds() {
    for (int fd : queuedFds_) close(fd);
    queuedFds_.clear();
}

// The fds ride on the first part only: the receiver takes them with the line they arrived with.
bool Bridge::sendPart(const char* data, size_t size, const std::vector<int>& fds, size_t& sent) {
    iovec part = {const_cast<char*>(data), size};
    msghdr message{};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxFdsPerLine)] = {};
    if (!fds.empty()) {
        message.msg_control = control;
        message.msg_controllen = CMSG_SPACE(sizeof(int) * fds.size());
        cmsghdr* header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
        std::memcpy(CMSG_DATA(header), fds.data(), sizeof(int) * fds.size());
    }
    ssize_t n = sendmsg(fd_, &message, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) return true;
    if (n <= 0) return false;
    sent = size_t(n);
    return true;
}

bool Bridge::send(const std::string& line, const std::vector<int>& fds) {
    if (fd_ < 0 || fds.size() > kMaxFdsPerLine || line.size() > kMaxLineBytes) return false;
    size_t done = 0;
    while (done < line.size()) {
        size_t sent = 0;
        if (!sendPart(line.data() + done, line.size() - done, done == 0 ? fds : std::vector<int>{}, sent)) {
            disconnect();
            return false;
        }
        done += sent;
    }
    return true;
}

// The files ride on the message that carries the first bytes of their line: they are queued as they come,
// close-on-exec, and taken in order by the lines that count them.
ssize_t Bridge::receive(char* buffer, size_t size) {
    iovec part = {buffer, size};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxQueuedFds)];
    msghdr message{};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    ssize_t n = recvmsg(fd_, &message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    for (cmsghdr* header = n >= 0 ? CMSG_FIRSTHDR(&message) : nullptr; header; header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) continue;
        size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < count; i++) {
            int fd;
            std::memcpy(&fd, CMSG_DATA(header) + i * sizeof(int), sizeof fd);
            queuedFds_.push_back(fd);
        }
    }
    return n;
}

void Bridge::readAvailable() {
    char buffer[4096];
    for (;;) {
        ssize_t n = receive(buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n <= 0) return disconnect();
        pending_.append(buffer, size_t(n));
        if (pending_.size() > kMaxLineBytes && pending_.find('\n') == std::string::npos) return disconnect();
        if (queuedFds_.size() > kMaxQueuedFds) return disconnect();
    }
    for (size_t end = pending_.find('\n'); end != std::string::npos; end = pending_.find('\n')) {
        std::string line = pending_.substr(0, end);
        pending_.erase(0, end + 1);
        dispatch(line);
        if (fd_ < 0) return;
    }
}

void Bridge::dispatch(const std::string& line) {
    Fields fields = parseFields(line);
    auto counted = fields.find("fds");
    size_t count = counted == fields.end() ? 0 : std::strtoul(counted->second.c_str(), nullptr, 10);
    count = std::min({count, kMaxFdsPerLine, queuedFds_.size()});
    lineFds_.assign(queuedFds_.begin(), queuedFds_.begin() + long(count));
    queuedFds_.erase(queuedFds_.begin(), queuedFds_.begin() + long(count));
    onMessage_(fields);
    for (int fd : lineFds_)
        if (fd >= 0) close(fd);
    lineFds_.clear();
}

int Bridge::takeLineFd(size_t index) {
    if (index >= lineFds_.size()) return -1;
    int fd = lineFds_[index];
    lineFds_[index] = -1;
    return fd;
}

void Bridge::onEvents(short revents) {
    if (fd_ < 0) return;
    if (revents & POLLIN) readAvailable();
    if (fd_ >= 0 && (revents & (POLLHUP | POLLERR)) && !(revents & POLLIN)) disconnect();
}

}  // namespace pcnotify
