// The compositor's listening socket: <root>/<android user>/wayland-0, a directory every container
// bind-mounts as /run/pc-wayland. pc-containerd makes the directory (owner: this user's system uid,
// mode 0711). Container users are mapped uids, not Android app uids, so the socket is world-writable;
// a lock file keeps a second compositor from stealing a live socket.
#pragma once

#include <string>

namespace pcwl {

struct ListeningSocket {
    int fd = -1;
    int lockFd = -1;
    std::string path;
    std::string error;
};

std::string socketDirFor(const std::string& root, int androidUser);
ListeningSocket openListeningSocket(const std::string& dir, const std::string& name);
void closeListeningSocket(ListeningSocket& socket);

}  // namespace pcwl
