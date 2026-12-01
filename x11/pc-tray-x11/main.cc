// pc-tray-x11's loop: the X server and the compositor's Wayland socket in one poll. pc-containerd starts it
// with the session (piece "tray-x11"). Apart from pc-tray, so an X server that hangs does not hold it.
#include <poll.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>

#include "xtray.h"

using namespace pctray;

int main() {
    if (!std::getenv("DISPLAY")) {
        std::fprintf(stderr, "pc-tray-x11: no DISPLAY\n");
        return 0;
    }
    Compositor compositor;
    XTray tray(compositor);
    compositor.setSource(&tray);
    for (;;) {
        tray.keepConnected();
        tray.process();
        compositor.keepConnected();

        bool isReading = compositor.prepareRead();
        pollfd fds[2] = {{tray.fd(), POLLIN, 0}, {isReading ? compositor.fd() : -1, POLLIN, 0}};
        int timeoutMs = tray.timeoutMs();
        if (!compositor.isConnected()) timeoutMs = timeoutMs < 0 ? kReconnectMs : std::min(timeoutMs, kReconnectMs);
        if (poll(fds, 2, timeoutMs) < 0 && errno != EINTR) return 1;
        if (isReading) compositor.dispatchAfterPoll(fds[1].revents);
    }
}
