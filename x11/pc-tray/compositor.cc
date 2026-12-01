#include "compositor.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include <cerrno>
#include <cstring>

#include "pc-tray-v1-client-protocol.h"

namespace pctray {

uint64_t nowMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000 + uint64_t(ts.tv_nsec) / 1000000;
}

namespace {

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

// The protocol's callbacks: what the person did in Android.
struct CompositorEvents {
    static void onGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
        auto* c = static_cast<Compositor*>(data);
        if (std::strcmp(interface, pc_tray_manager_v1_interface.name) == 0 && !c->manager_)
            c->manager_ = static_cast<pc_tray_manager_v1*>(wl_registry_bind(registry, name, &pc_tray_manager_v1_interface, 1));
    }
    static void onGlobalRemove(void*, wl_registry*, uint32_t) {}

    template <typename F>
    static void withItem(void* data, pc_tray_item_v1* proxy, F call) {
        auto* c = static_cast<Compositor*>(data);
        uint64_t serial = c->serialOf(proxy);
        if (serial && c->source_) call(*c->source_, serial);
    }
    static void onActivate(void* data, pc_tray_item_v1* p) {
        withItem(data, p, [](ItemSource& s, uint64_t i) { s.onActivate(i); });
    }
    static void onSecondary(void* data, pc_tray_item_v1* p) {
        withItem(data, p, [](ItemSource& s, uint64_t i) { s.onSecondaryActivate(i); });
    }
    static void onContextMenu(void* data, pc_tray_item_v1* p) {
        withItem(data, p, [](ItemSource& s, uint64_t i) { s.onContextMenu(i); });
    }
    static void onScroll(void* data, pc_tray_item_v1* p, int32_t delta, uint32_t orientation) {
        bool isHorizontal = orientation == PC_TRAY_ITEM_V1_ORIENTATION_HORIZONTAL;
        withItem(data, p, [=](ItemSource& s, uint64_t i) { s.onScroll(i, delta, isHorizontal); });
    }
    static void onMenuOpened(void* data, pc_tray_item_v1* p) {
        withItem(data, p, [](ItemSource& s, uint64_t i) { s.onMenuOpened(i); });
    }
    static void onMenuClicked(void* data, pc_tray_item_v1* p, int32_t id) {
        withItem(data, p, [=](ItemSource& s, uint64_t i) { s.onMenuClicked(i, id); });
    }

    static constexpr wl_registry_listener kRegistry = {onGlobal, onGlobalRemove};
    static constexpr pc_tray_item_v1_listener kItem = {onActivate, onSecondary,  onContextMenu,
                                                       onScroll,   onMenuOpened, onMenuClicked};
};

Compositor::~Compositor() { disconnect(); }

bool Compositor::connect() {
    display_ = wl_display_connect(nullptr);
    if (!display_) return false;
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &CompositorEvents::kRegistry, this);
    if (wl_display_roundtrip(display_) < 0 || !manager_) {
        // A compositor without pc_tray_v1 (an older PcWayland): try again later.
        disconnect();
        return false;
    }
    if (source_) source_->showAll();
    return true;
}

void Compositor::keepConnected() {
    if (!isConnected() && nowMs() >= nextConnectMs_ && !connect()) nextConnectMs_ = nowMs() + kReconnectMs;
    if (display_ && wl_display_flush(display_) < 0 && errno != EAGAIN) disconnect();
}

void Compositor::disconnect() {
    for (const auto& [serial, proxy] : proxies_) pc_tray_item_v1_destroy(proxy);
    proxies_.clear();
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
        if (wl_display_dispatch_pending(display_) < 0) {
            disconnect();
            return false;
        }
    return true;
}

void Compositor::dispatchAfterPoll(short revents) {
    if (revents & POLLIN) {
        if (wl_display_read_events(display_) < 0) return disconnect();
    } else {
        wl_display_cancel_read(display_);
    }
    if (wl_display_dispatch_pending(display_) < 0 || (revents & (POLLHUP | POLLERR))) disconnect();
}

uint64_t Compositor::serialOf(pc_tray_item_v1* proxy) const {
    for (const auto& [serial, known] : proxies_)
        if (known == proxy) return serial;
    return 0;
}

void Compositor::show(uint64_t serial, const ShownItem& item) {
    if (!manager_) return;
    pc_tray_item_v1*& proxy = proxies_[serial];
    if (!proxy) {
        proxy = pc_tray_manager_v1_get_item(manager_);
        pc_tray_item_v1_add_listener(proxy, &CompositorEvents::kItem, this);
    }
    pc_tray_item_v1_set_title(proxy, item.title.c_str());
    pc_tray_item_v1_set_tooltip(proxy, item.tooltip.c_str());
    pc_tray_item_v1_set_status(proxy, item.status);
    int fd = iconFdOf(item.icon);
    if (fd >= 0) {
        pc_tray_item_v1_set_icon(proxy, item.icon.format, fd, uint32_t(item.icon.bytes.size()), item.icon.width, item.icon.height);
        close(fd);
    }
    pc_tray_item_v1_set_item_is_menu(proxy, item.isMenu);
    pc_tray_item_v1_menu_clear(proxy);
    for (const MenuEntry& entry : item.menu)
        pc_tray_item_v1_menu_add(proxy, entry.id, entry.parent, entry.flags, entry.label.c_str());
    pc_tray_item_v1_commit(proxy);
}

void Compositor::hide(uint64_t serial) {
    auto it = proxies_.find(serial);
    if (it == proxies_.end()) return;
    pc_tray_item_v1_destroy(it->second);
    proxies_.erase(it);
}

}  // namespace pctray
