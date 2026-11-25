#include "core/socket_dir.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace pcwl {
namespace {

ListeningSocket failure(ListeningSocket& s, const std::string& what) {
    s.error = what + ": " + std::strerror(errno);
    closeListeningSocket(s);
    return s;
}

// pc-containerd makes the folder for this Android user's system uid; an existing one is used as it is.
// A missing one is made like pc-containerd would (0711: containers may enter, not list).
bool ensureDir(const std::string& dir) {
    if (mkdir(dir.c_str(), 0711) == 0) return chmod(dir.c_str(), 0711) == 0;
    return errno == EEXIST;
}

bool bindTo(int fd, const std::string& path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof addr.sun_path) {
        errno = ENAMETOOLONG;
        return false;
    }
    std::strncpy(addr.sun_path, path.c_str(), sizeof addr.sun_path - 1);
    return bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
}

}  // namespace

std::string socketDirFor(const std::string& root, int androidUser) {
    return root + "/" + std::to_string(androidUser);
}

ListeningSocket openListeningSocket(const std::string& dir, const std::string& name) {
    ListeningSocket s;
    s.path = dir + "/" + name;
    if (!ensureDir(dir)) return failure(s, "socket folder " + dir);
    s.lockFd = open((s.path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (s.lockFd < 0) return failure(s, "lock file");
    if (flock(s.lockFd, LOCK_EX | LOCK_NB) != 0) return failure(s, "another compositor owns " + s.path);
    unlink(s.path.c_str());
    s.fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s.fd < 0) return failure(s, "socket");
    if (!bindTo(s.fd, s.path)) return failure(s, "bind " + s.path);
    if (chmod(s.path.c_str(), 0666) != 0) return failure(s, "chmod " + s.path);
    if (listen(s.fd, 128) != 0) return failure(s, "listen");
    return s;
}

void closeListeningSocket(ListeningSocket& s) {
    if (s.fd >= 0) {
        close(s.fd);
        unlink(s.path.c_str());
    }
    if (s.lockFd >= 0) close(s.lockFd);
    s.fd = -1;
    s.lockFd = -1;
}

}  // namespace pcwl
