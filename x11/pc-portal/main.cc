// pc-portal's loop: the session bus, the bridge and the ScreenCast producers' output in one poll, waking to
// connect again. pc-containerd
// starts it with the session (D-Bus may start it first, through the bundle's service file); it waits for
// the bus, and for Android whenever it is not there.
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#include "portal.h"

using namespace pcportal;

namespace {

constexpr int kBusWaitSeconds = 60;
// pc-containerd hands its end to Diagnostics with the container's other logs (base_logs, PROTOCOL.md).
constexpr char kLogPath[] = "/var/tmp/pc-portal.log";
constexpr off_t kLogMaxBytes = 64 * 1024;

// pc-containerd starts the session's pieces with stderr on /dev/null: pc-portal's messages, and those of the
// ScreenCast producers it starts (they share its stderr), go to kLogPath instead. Left alone in a terminal.
void openLog() {
    if (isatty(STDERR_FILENO)) return;
    int fd = open(kLogPath, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return;
    struct stat st;
    bool isLong = fstat(fd, &st) == 0 && st.st_size > kLogMaxBytes;
    [[maybe_unused]] int truncated = isLong ? ftruncate(fd, 0) : 0;
    if (dup2(fd, STDERR_FILENO) >= 0) setvbuf(stderr, nullptr, _IOLBF, 0);
    close(fd);
    time_t now = time(nullptr);
    char stamp[32] = "";
    strftime(stamp, sizeof stamp, "%F %T", localtime(&now));
    std::fprintf(stderr, "pc-portal: started %s (pid %d)\n", stamp, int(getpid()));
}

sd_bus* openBus() {
    for (int i = 0; i < kBusWaitSeconds; i++) {
        sd_bus* bus = nullptr;
        if (sd_bus_open_user(&bus) >= 0) return bus;
        sleep(1);
    }
    return nullptr;
}

int sooner(int a, int b) { return a < 0 ? b : b < 0 || a < b ? a : b; }

int msUntilBusTimeout(sd_bus* bus) {
    uint64_t busTimeout = 0;
    if (sd_bus_get_timeout(bus, &busTimeout) < 0 || busTimeout == UINT64_MAX) return -1;
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = uint64_t(ts.tv_sec) * 1000000 + uint64_t(ts.tv_nsec) / 1000;
    return busTimeout > now ? int((busTimeout - now + 999) / 1000) : 0;
}

}  // namespace

int main() {
    // The ScreenCast producers (pc-screencast) are reaped by the kernel: no zombie when one ends.
    signal(SIGCHLD, SIG_IGN);
    openLog();
    sd_bus* bus = openBus();
    if (!bus) {
        std::fprintf(stderr, "pc-portal: no session bus\n");
        return 1;
    }
    Portal portal(bus);
    int r = portal.start();
    // Another pc-portal serves the session already.
    if (r == -EEXIST || r == -EALREADY) return 0;
    if (r < 0) {
        std::fprintf(stderr, "pc-portal: cannot serve %s (%s)\n", kBusName, std::strerror(-r));
        return 1;
    }
    for (;;) {
        for (int processed = 1; processed > 0;) {
            processed = sd_bus_process(bus, nullptr);
            if (processed < 0) {
                std::fprintf(stderr, "pc-portal: session bus lost (%s)\n", std::strerror(-processed));
                return 1;
            }
        }
        portal.keepBridge();
        portal.tidy();
        std::vector<pollfd> fds = {{sd_bus_get_fd(bus), short(sd_bus_get_events(bus)), 0}, {portal.bridgeFd(), POLLIN, 0}};
        for (int fd : portal.watchedFds()) fds.push_back({fd, POLLIN, 0});
        int timeoutMs = sooner(portal.msUntilWork(), msUntilBusTimeout(bus));
        if (poll(fds.data(), nfds_t(fds.size()), timeoutMs) < 0 && errno != EINTR) break;
        if (fds[1].revents) portal.onBridgeEvents(fds[1].revents);
        for (size_t i = 2; i < fds.size(); i++)
            if (fds[i].revents) portal.onWatchedEvents(fds[i].fd, fds[i].revents);
    }
    sd_bus_flush_close_unref(bus);
    return 1;
}
