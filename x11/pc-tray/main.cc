// pc-tray's loop: the session bus and the compositor's Wayland socket in one poll. pc-containerd starts it
// with the session (piece "tray"); it waits for the bus, and for the compositor whenever it is not there.
#include <poll.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "tray.h"

using namespace pctray;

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

}  // namespace

int main() {
    sd_bus* bus = openBus();
    if (!bus) {
        std::fprintf(stderr, "pc-tray: no session bus\n");
        return 1;
    }
    Compositor compositor;
    Tray tray(bus, compositor);
    compositor.setSource(&tray);
    int r = tray.start();
    if (r < 0) {
        std::fprintf(stderr, "pc-tray: cannot be the tray (%s): another StatusNotifierWatcher runs\n", std::strerror(-r));
        return 1;
    }
    for (;;) {
        // The bus went away: the next start or exec of the container starts the session again.
        for (int processed = 1; processed > 0;) {
            processed = sd_bus_process(bus, nullptr);
            if (processed < 0) {
                std::fprintf(stderr, "pc-tray: session bus lost (%s)\n", std::strerror(-processed));
                return 1;
            }
        }
        compositor.keepConnected();

        bool isReading = compositor.prepareRead();
        pollfd fds[2] = {{sd_bus_get_fd(bus), short(sd_bus_get_events(bus)), 0}, {isReading ? compositor.fd() : -1, POLLIN, 0}};

        int timeoutMs = compositor.isConnected() ? -1 : kReconnectMs;
        uint64_t busTimeout = 0;
        if (sd_bus_get_timeout(bus, &busTimeout) >= 0 && busTimeout != UINT64_MAX) {
            timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            uint64_t now = uint64_t(ts.tv_sec) * 1000000 + uint64_t(ts.tv_nsec) / 1000;
            int busMs = busTimeout > now ? int((busTimeout - now + 999) / 1000) : 0;
            timeoutMs = timeoutMs < 0 || busMs < timeoutMs ? busMs : timeoutMs;
        }
        if (poll(fds, 2, timeoutMs) < 0 && errno != EINTR) break;
        if (isReading) compositor.dispatchAfterPoll(fds[1].revents);
    }
    sd_bus_flush_close_unref(bus);
    return 1;
}
