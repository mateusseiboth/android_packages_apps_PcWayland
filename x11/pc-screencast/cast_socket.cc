#include "cast_socket.h"

#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace pccast {

int receiveMessage(int socket, Message& message, std::vector<int>& fds) {
    for (;;) {
        fds.clear();
        iovec part = {&message, sizeof message};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxPlanes)];
        msghdr header{};
        header.msg_iov = &part;
        header.msg_iovlen = 1;
        header.msg_control = control;
        header.msg_controllen = sizeof control;
        ssize_t n = recvmsg(socket, &header, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return int(n);
        for (cmsghdr* c = CMSG_FIRSTHDR(&header); c; c = CMSG_NXTHDR(&header, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
            size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < count; i++) {
                int fd;
                std::memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof fd);
                fds.push_back(fd);
            }
        }
        if (size_t(n) == sizeof message && !(header.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) return 1;
        for (int fd : fds) close(fd);
    }
}

bool sendRelease(int socket, uint32_t slot) {
    Message message{};
    message.type = kMessageRelease;
    message.slot = slot;
    for (;;) {
        ssize_t n = send(socket, &message, sizeof message, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        return n == ssize_t(sizeof message);
    }
}

}  // namespace pccast
