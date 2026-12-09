// A memfd holding some bytes, sealed against changes: how pictures leave the container session, for the
// compositor (pc_tray_v1, which requires the seals) and for the bridge (pc-notifications). Header only, so
// pc-tray-x11 needs no other source of pc-tray's.
#pragma once

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <string>

namespace pctray {

// -1 when no memfd can be made; an empty one for no bytes.
inline int sealedFdOf(const char* name, const std::string& bytes) {
    int fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done < bytes.size()) {
        ssize_t n = write(fd, bytes.data() + done, bytes.size() - done);
        if (n <= 0) break;
        done += size_t(n);
    }
    fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    return fd;
}

}  // namespace pctray
