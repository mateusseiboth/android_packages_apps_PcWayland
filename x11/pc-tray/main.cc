// pc-tray's loop: the session bus and the compositor's Wayland socket in one poll. pc-containerd starts it
// with the session (piece "tray"); it waits for the bus, and for the compositor whenever it is not there.
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "pc-tray-v1-client-protocol.h"
#include "tray.h"

namespace pctray {

namespace {

constexpr int kReconnectMs = 5000;
constexpr int kBusWaitSeconds = 60;

uint64_t nowMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000 + uint64_t(ts.tv_nsec) / 1000000;
}

// The icon goes in a memfd sealed against changes, as the compositor requires; an empty one for none.
int iconFdOf(const Icon& icon) {
    int fd = memfd_create("pc-tray-icon", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done < icon.bytes.size()) {
        ssize_t n = write(fd, icon.bytes.data() + done, icon.bytes.size() - done);
        if (n <= 0) break;
        done += size_t(n);
    }
    fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    return fd;
}

}  // namespace

// ---- pc_tray_item_v1's events: what the person did in Android ----

namespace {

Tray* gEventTray = nullptr;

Item* itemOf(void* data) {
    return gEventTray ? gEventTray->find(uint64_t(reinterpret_cast<uintptr_t>(data))) : nullptr;
}

void onActivate(void* data, pc_tray_item_v1*) {
    if (Item* i = itemOf(data)) gEventTray->activate(*i);
}
void onSecondary(void* data, pc_tray_item_v1*) {
    if (Item* i = itemOf(data)) gEventTray->secondaryActivate(*i);
}
void onContextMenu(void* data, pc_tray_item_v1*) {
    if (Item* i = itemOf(data)) gEventTray->contextMenu(*i);
}
void onScroll(void* data, pc_tray_item_v1*, int32_t delta, uint32_t orientation) {
    if (Item* i = itemOf(data)) gEventTray->scroll(*i, delta, orientation == PC_TRAY_ITEM_V1_ORIENTATION_HORIZONTAL);
}
void onMenuOpened(void* data, pc_tray_item_v1*) {
    if (Item* i = itemOf(data)) gEventTray->menuOpened(*i);
}
void onMenuClicked(void* data, pc_tray_item_v1*, int32_t id) {
    if (Item* i = itemOf(data)) gEventTray->menuClicked(*i, id);
}
const pc_tray_item_v1_listener kItemListener = {onActivate, onSecondary, onContextMenu, onScroll, onMenuOpened, onMenuClicked};

void onGlobalRemove(void*, wl_registry*, uint32_t) {}

}  // namespace

void onGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
    auto* c = static_cast<Compositor*>(data);
    if (std::strcmp(interface, pc_tray_manager_v1_interface.name) == 0 && !c->manager_)
        c->manager_ = static_cast<pc_tray_manager_v1*>(wl_registry_bind(registry, name, &pc_tray_manager_v1_interface, 1));
}

namespace {
const wl_registry_listener kRegistryListener = {onGlobal, onGlobalRemove};
}

Compositor::~Compositor() { disconnect(); }

bool Compositor::connect() {
    display_ = wl_display_connect(nullptr);
    if (!display_) return false;
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &kRegistryListener, this);
    if (wl_display_roundtrip(display_) < 0 || !manager_) {
        // A compositor without pc_tray_v1 (an older PcWayland): try again later.
        disconnect();
        return false;
    }
    if (tray_)
        for (const auto& [serial, item] : tray_->items()) show(*item);
    flush();
    return true;
}

void Compositor::disconnect() {
    if (tray_)
        for (const auto& [serial, item] : tray_->items())
            if (item->proxy) {
                pc_tray_item_v1_destroy(item->proxy);
                item->proxy = nullptr;
            }
    if (manager_) pc_tray_manager_v1_destroy(manager_);
    if (registry_) wl_registry_destroy(registry_);
    if (display_) wl_display_disconnect(display_);
    manager_ = nullptr;
    registry_ = nullptr;
    display_ = nullptr;
}

int Compositor::fd() const { return display_ ? wl_display_get_fd(display_) : -1; }

bool Compositor::prepareRead() {
    if (!display_) return false;
    while (wl_display_prepare_read(display_) != 0)
        if (wl_display_dispatch_pending(display_) < 0) return false;
    return true;
}

bool Compositor::dispatchAfterPoll(bool isReadable) {
    if (isReadable) {
        if (wl_display_read_events(display_) < 0) return false;
    } else {
        wl_display_cancel_read(display_);
    }
    return wl_display_dispatch_pending(display_) >= 0;
}

void Compositor::flush() {
    if (display_ && wl_display_flush(display_) < 0 && errno != EAGAIN) disconnect();
}

void Compositor::show(Item& item) {
    if (!manager_ || !item.hasProperties) return;
    if (!item.proxy) {
        item.proxy = pc_tray_manager_v1_get_item(manager_);
        pc_tray_item_v1_add_listener(item.proxy, &kItemListener, reinterpret_cast<void*>(uintptr_t(item.serial)));
    }
    pc_tray_item_v1_set_title(item.proxy, (item.title.empty() ? item.id : item.title).c_str());
    pc_tray_item_v1_set_tooltip(item.proxy, item.tooltip.c_str());
    pc_tray_item_v1_set_status(item.proxy, item.status);
    Icon icon = resolveIcon(item);
    int fd = iconFdOf(icon);
    if (fd >= 0) {
        pc_tray_item_v1_set_icon(item.proxy, icon.format, fd, uint32_t(icon.bytes.size()), icon.width, icon.height);
        close(fd);
    }
    // A menu item without a menu would open an empty one: the click goes to the app instead.
    pc_tray_item_v1_set_item_is_menu(item.proxy, (item.isMenu || item.lacksActivate) && !item.menu.empty());
    pc_tray_item_v1_menu_clear(item.proxy);
    for (const MenuEntry& entry : item.menu)
        pc_tray_item_v1_menu_add(item.proxy, entry.id, entry.parent, entry.flags, entry.label.c_str());
    pc_tray_item_v1_commit(item.proxy);
}

void Compositor::hide(Item& item) {
    if (!item.proxy) return;
    pc_tray_item_v1_destroy(item.proxy);
    item.proxy = nullptr;
}

}  // namespace pctray

using namespace pctray;

namespace {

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
    compositor.setTray(&tray);
    gEventTray = &tray;
    int r = tray.start();
    if (r < 0) {
        std::fprintf(stderr, "pc-tray: cannot be the tray (%s): another StatusNotifierWatcher runs\n", std::strerror(-r));
        return 1;
    }
    uint64_t nextConnect = 0;
    for (;;) {
        // The bus went away: the next start or exec of the container starts the session again.
        for (int processed = 1; processed > 0;) {
            processed = sd_bus_process(bus, nullptr);
            if (processed < 0) {
                std::fprintf(stderr, "pc-tray: session bus lost (%s)\n", std::strerror(-processed));
                return 1;
            }
        }
        if (!compositor.isConnected() && nowMs() >= nextConnect && !compositor.connect()) nextConnect = nowMs() + kReconnectMs;
        compositor.flush();

        bool isReading = compositor.prepareRead();
        if (!isReading && compositor.isConnected()) compositor.disconnect();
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
        if (isReading && !compositor.dispatchAfterPoll(fds[1].revents & POLLIN)) compositor.disconnect();
        if (fds[1].revents & (POLLHUP | POLLERR)) compositor.disconnect();
    }
    sd_bus_flush_close_unref(bus);
    return 1;
}
