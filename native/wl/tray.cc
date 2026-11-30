#include "wl/tray.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pc-tray-v1-server-protocol.h"
#include "wl/server.h"

namespace pcwl {

struct Tray::Item {
    Tray& tray;
    wl_resource* resource;
    wl_client* client;
    TrayItemId id = 0;  // 0: over the client's limit, never shown
    TrayItemState pending;
    TrayItemState current;
    TrayMenuBuilder pendingMenu;
    bool hasNewMenu = false;
    bool isShown = false;
};

namespace {

constexpr uint32_t kTrayVersion = 1;

Tray& trayOf(wl_resource* r) { return *static_cast<Tray*>(wl_resource_get_user_data(r)); }
Tray::Item& itemOf(wl_resource* r) { return *static_cast<Tray::Item*>(wl_resource_get_user_data(r)); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

// The icon's bytes, only from a memfd that cannot shrink: anything else (a pipe, a file on a slow
// mount) could block the compositor thread, or change size while it is read.
bool readSealedBytes(int fd, uint32_t size, std::vector<uint8_t>& out) {
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < off_t(size)) return false;
    int seals = fcntl(fd, F_GET_SEALS);
    if (seals < 0 || !(seals & F_SEAL_SHRINK)) return false;
    out.resize(size);
    for (size_t done = 0; done < size;) {
        ssize_t n = pread(fd, out.data() + done, size - done, off_t(done));
        if (n <= 0) return false;
        done += size_t(n);
    }
    return true;
}

// ---- pc_tray_item_v1 ----

void setTitle(wl_client*, wl_resource* r, const char* title) {
    itemOf(r).pending.title = clampTrayText(title, tray_limits::kTextBytes);
}

void setTooltip(wl_client*, wl_resource* r, const char* text) {
    itemOf(r).pending.tooltip = clampTrayText(text, tray_limits::kTextBytes);
}

void setStatus(wl_client*, wl_resource* r, uint32_t status) { itemOf(r).pending.status = toTrayStatus(status); }

void setIcon(wl_client*, wl_resource* r, uint32_t format, int32_t fd, uint32_t size, uint32_t width,
             uint32_t height) {
    TrayIcon icon;
    auto f = static_cast<TrayIconFormat>(format);
    if (isTrayIconAcceptable(f, size, width, height) && readSealedBytes(fd, size, icon.bytes)) {
        icon.format = f;
        icon.width = f == TrayIconFormat::Argb32 ? width : 0;
        icon.height = f == TrayIconFormat::Argb32 ? height : 0;
    } else {
        icon.bytes.clear();
    }
    close(fd);
    itemOf(r).pending.icon = std::move(icon);
}

void setItemIsMenu(wl_client*, wl_resource* r, uint32_t isMenu) { itemOf(r).pending.isMenu = isMenu != 0; }

void menuClear(wl_client*, wl_resource* r) {
    Tray::Item& item = itemOf(r);
    item.pendingMenu.clear();
    item.hasNewMenu = true;
}

void menuAdd(wl_client*, wl_resource* r, int32_t id, int32_t parent, uint32_t flags, const char* label) {
    Tray::Item& item = itemOf(r);
    item.pendingMenu.add({id, parent, flags, label});
    item.hasNewMenu = true;
}

void commit(wl_client*, wl_resource* r) {
    Tray::Item& item = itemOf(r);
    item.tray.commit(item);
}

const struct pc_tray_item_v1_interface kItemImpl = {destroyRequest, setTitle,  setTooltip, setStatus,
                                                     setIcon,        setItemIsMenu, menuClear,  menuAdd,
                                                     commit};

void destroyItemResource(wl_resource* r) {
    Tray::Item& item = itemOf(r);
    item.tray.destroyItem(item);
}

// ---- pc_tray_manager_v1 ----

void getItem(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &pc_tray_item_v1_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    Tray::Item* item = trayOf(r).createItem(client, resource);
    wl_resource_set_implementation(resource, &kItemImpl, item, destroyItemResource);
}

const struct pc_tray_manager_v1_interface kManagerImpl = {destroyRequest, getItem};

void bindManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &pc_tray_manager_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kManagerImpl, data, nullptr);
}

}  // namespace

Tray::Tray(Server& server) : server_(server) {
    wl_global_create(server.display(), &pc_tray_manager_v1_interface, kTrayVersion, this, bindManager);
}

Tray::~Tray() = default;

size_t Tray::countItemsOf(wl_client* client) const {
    size_t count = 0;
    for (const auto& [id, item] : items_) count += item->client == client;
    return count;
}

Tray::Item* Tray::createItem(wl_client* client, wl_resource* resource) {
    auto* item = new Item{*this, resource, client};
    if (countItemsOf(client) >= tray_limits::kItemsPerClient) return item;
    item->id = ++lastId_;
    items_[item->id] = item;
    return item;
}

void Tray::commit(Item& item) {
    if (item.hasNewMenu) item.pending.menu = item.pendingMenu.entries();
    item.hasNewMenu = false;
    item.current = item.pending;
    if (item.id == 0) return;
    item.isShown = true;
    server_.scene().onTrayItemChanged(item.id, item.current);
}

void Tray::destroyItem(Item& item) {
    if (item.id != 0) items_.erase(item.id);
    if (item.isShown) server_.scene().onTrayItemRemoved(item.id);
    delete &item;
}

wl_resource* Tray::resourceOf(TrayItemId id) const {
    auto it = items_.find(id);
    return it == items_.end() || !it->second->isShown ? nullptr : it->second->resource;
}

void Tray::activate(TrayItemId id) {
    if (wl_resource* r = resourceOf(id)) pc_tray_item_v1_send_activate(r);
}

void Tray::secondaryActivate(TrayItemId id) {
    if (wl_resource* r = resourceOf(id)) pc_tray_item_v1_send_secondary_activate(r);
}

void Tray::contextMenu(TrayItemId id) {
    if (wl_resource* r = resourceOf(id)) pc_tray_item_v1_send_context_menu(r);
}

void Tray::scroll(TrayItemId id, int32_t delta, uint32_t orientation) {
    uint32_t o = orientation == PC_TRAY_ITEM_V1_ORIENTATION_HORIZONTAL ? PC_TRAY_ITEM_V1_ORIENTATION_HORIZONTAL
                                                                       : PC_TRAY_ITEM_V1_ORIENTATION_VERTICAL;
    if (wl_resource* r = resourceOf(id)) pc_tray_item_v1_send_scroll(r, delta, o);
}

void Tray::menuOpened(TrayItemId id) {
    if (wl_resource* r = resourceOf(id)) pc_tray_item_v1_send_menu_opened(r);
}

void Tray::menuClicked(TrayItemId id, int32_t entry) {
    if (wl_resource* r = resourceOf(id)) pc_tray_item_v1_send_menu_clicked(r, entry);
}

}  // namespace pcwl
