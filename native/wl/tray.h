#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <map>

#include "core/tray_state.h"

namespace pcwl {

class Server;

// pc_tray_manager_v1: the tray icons of a container's apps, sent by pc-tray. Each committed item goes
// to Scene::onTrayItemChanged; the clicks on it in Android come back through the methods below.
class Tray {
public:
    explicit Tray(Server& server);
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    // From Android. An unknown id (the item already went away) does nothing.
    void activate(TrayItemId id);
    void secondaryActivate(TrayItemId id);
    void contextMenu(TrayItemId id);
    void scroll(TrayItemId id, int32_t delta, uint32_t orientation);
    void menuOpened(TrayItemId id);
    void menuClicked(TrayItemId id, int32_t entry);

    struct Item;
    Item* createItem(wl_client* client, wl_resource* resource);
    void commit(Item& item);
    void destroyItem(Item& item);

private:
    wl_resource* resourceOf(TrayItemId id) const;
    size_t countItemsOf(wl_client* client) const;

    Server& server_;
    std::map<TrayItemId, Item*> items_;
    TrayItemId lastId_ = 0;
};

}  // namespace pcwl
