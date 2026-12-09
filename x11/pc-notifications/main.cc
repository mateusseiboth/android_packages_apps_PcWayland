// pc-notifications' loop: the session bus and the bridge in one poll, waking for expiries and to connect
// again. pc-containerd starts it with the session; it waits for the bus, and for Android whenever it is
// not there (notifications are kept meanwhile and shown once it is).
#include <poll.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "notifications.h"

using namespace pcnotify;

namespace {

constexpr int kBusWaitSeconds = 60;

sd_bus* openBus() {
    for (int i = 0; i < kBusWaitSeconds; i++) {
        sd_bus* bus = nullptr;
        if (sd_bus_open_user(&bus) >= 0) return bus;
        sleep(1);
    }
    return nullptr;
}

// The sooner of two waits, -1 being none.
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
    sd_bus* bus = openBus();
    if (!bus) {
        std::fprintf(stderr, "pc-notifications: no session bus\n");
        return 1;
    }
    Server server(bus);
    int r = server.start();
    if (r < 0) {
        std::fprintf(stderr, "pc-notifications: cannot serve org.freedesktop.Notifications (%s)\n", std::strerror(-r));
        return 1;
    }
    for (;;) {
        // The bus went away: the next start or exec of the container starts the session again.
        for (int processed = 1; processed > 0;) {
            processed = sd_bus_process(bus, nullptr);
            if (processed < 0) {
                std::fprintf(stderr, "pc-notifications: session bus lost (%s)\n", std::strerror(-processed));
                return 1;
            }
        }
        server.keepBridge();
        server.expire();
        pollfd fds[2] = {{sd_bus_get_fd(bus), short(sd_bus_get_events(bus)), 0}, {server.bridgeFd(), POLLIN, 0}};
        int timeoutMs = sooner(server.msUntilWork(), msUntilBusTimeout(bus));
        if (poll(fds, 2, timeoutMs) < 0 && errno != EINTR) break;
        if (fds[1].revents) server.onBridgeEvents(fds[1].revents);
    }
    sd_bus_flush_close_unref(bus);
    return 1;
}
