#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <thread>

#include "core/socket_dir.h"
#include "core/task_queue.h"
#include "tests/check.hh"

using namespace pcwl;

static std::string makeTempDir() {
    char path[] = "/tmp/pcwl-test-XXXXXX";
    return mkdtemp(path);
}

static bool canConnect(const std::string& path) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof addr.sun_path - 1);
    bool ok = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
    close(fd);
    return ok;
}

static void theSocketDirIsPerAndroidUser() {
    CHECK_EQ(socketDirFor("/data/misc/pc-wayland", 10), std::string("/data/misc/pc-wayland/10"));
}

static void theSocketIsCreatedOpenToEveryone() {
    std::string root = makeTempDir();
    std::string dir = root + "/10";
    ListeningSocket s = openListeningSocket(dir, "wayland-0");
    CHECK(s.fd >= 0);
    CHECK(s.error.empty());
    struct stat st{};
    CHECK(stat((dir + "/wayland-0").c_str(), &st) == 0);
    CHECK_EQ(st.st_mode & 0777, mode_t(0666));
    CHECK(stat(dir.c_str(), &st) == 0);
    CHECK_EQ(st.st_mode & 0777, mode_t(0711));
    CHECK(canConnect(dir + "/wayland-0"));
    closeListeningSocket(s);
}

static void anExistingFolderKeepsItsMode() {
    // pc-containerd makes the folder (owned by this user's system uid, 0711); the compositor never changes it.
    std::string dir = makeTempDir();
    chmod(dir.c_str(), 0751);
    ListeningSocket s = openListeningSocket(dir, "wayland-0");
    struct stat st{};
    CHECK(stat(dir.c_str(), &st) == 0);
    CHECK_EQ(st.st_mode & 0777, mode_t(0751));
    closeListeningSocket(s);
}

static void aMissingParentIsReported() {
    ListeningSocket s = openListeningSocket("/proc/no-such-folder/10", "wayland-0");
    CHECK(s.fd < 0);
    CHECK(s.error.find("socket folder") != std::string::npos);
}

static void aStaleSocketIsReplaced() {
    std::string dir = makeTempDir();
    ListeningSocket first = openListeningSocket(dir, "wayland-0");
    // A crashed compositor leaves its socket file but no longer holds the lock.
    close(first.fd);
    close(first.lockFd);
    ListeningSocket second = openListeningSocket(dir, "wayland-0");
    CHECK(second.fd >= 0);
    CHECK(canConnect(dir + "/wayland-0"));
    closeListeningSocket(second);
}

static void aRunningCompositorKeepsItsSocket() {
    std::string dir = makeTempDir();
    ListeningSocket first = openListeningSocket(dir, "wayland-0");
    ListeningSocket second = openListeningSocket(dir, "wayland-0");
    CHECK(second.fd < 0);
    CHECK(!second.error.empty());
    CHECK(canConnect(dir + "/wayland-0"));
    closeListeningSocket(first);
}

static void tasksPostedFromOtherThreadsRunOnTheOwner() {
    TaskQueue queue;
    int total = 0;
    std::thread worker([&queue, &total] {
        for (int i = 1; i <= 10; i++) queue.post([&total, i] { total += i; });
    });
    worker.join();
    pollfd pfd{queue.fd(), POLLIN, 0};
    CHECK(poll(&pfd, 1, 1000) == 1);
    queue.runPending();
    CHECK_EQ(total, 55);
    CHECK(poll(&pfd, 1, 0) == 0);
}

int main() {
    RUN(theSocketDirIsPerAndroidUser);
    RUN(theSocketIsCreatedOpenToEveryone);
    RUN(anExistingFolderKeepsItsMode);
    RUN(aMissingParentIsReported);
    RUN(aStaleSocketIsReplaced);
    RUN(aRunningCompositorKeepsItsSocket);
    RUN(tasksPostedFromOtherThreadsRunOnTheOwner);
    return CHECK_DONE();
}
