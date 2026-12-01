// pc-tray: the system tray of a container session. It is the session's StatusNotifierWatcher and
// StatusNotifierHost (org.kde.StatusNotifierWatcher on the session bus), reads each app's
// StatusNotifierItem and its com.canonical.dbusmenu menu, and shows them in Android's status bar through
// the compositor's pc_tray_v1. Every call to an app is asynchronous: an app that hangs on D-Bus only
// keeps its own icon stale.
#pragma once

#include <systemd/sd-bus.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "compositor.h"

namespace pctray {

// The compositor caps the same values; staying under them keeps what is shown whole.
constexpr size_t kMaxItems = 32;
constexpr int kMaxMenuEntries = 200;
constexpr int kMaxMenuDepth = 4;
constexpr size_t kMaxIconBytes = 512 * 1024;
constexpr int32_t kMaxPixmapSide = 256;

struct Item {
    uint64_t serial = 0;  // ours, never reused: what async replies carry
    std::string busName;
    std::string path;
    std::string interface = "org.kde.StatusNotifierItem";

    std::string id;
    std::string title;
    std::string tooltip;
    uint32_t status = kStatusActive;
    std::string iconName;
    std::string attentionIconName;
    std::string iconThemePath;
    Icon pixmap;
    Icon attentionPixmap;
    std::string menuPath;
    bool isMenu = false;
    bool lacksActivate = false;  // libappindicator's items (Steam) have no Activate: a click opens the menu
    std::vector<MenuEntry> menu;

    bool hasProperties = false;
    bool isFetching = false;
    bool isDirty = false;
    bool isMenuFetching = false;
    bool isMenuDirty = false;
    sd_bus_slot* itemMatch = nullptr;
    sd_bus_slot* menuMatch = nullptr;
    std::string matchedMenuPath;

    std::string key() const { return busName + path; }
};

class Tray : public ItemSource {
public:
    Tray(sd_bus* bus, Compositor& compositor);
    ~Tray() override;

    int start();  // owns the watcher names; < 0 when another watcher runs
    void registerItem(const std::string& sender, const std::string& service);
    void onNameGone(const std::string& name);
    std::vector<std::string> keys() const;

    Item* find(uint64_t serial) const;

    void fetch(Item& item);
    void onProperties(Item& item, sd_bus_message* reply);
    void fetchMenu(Item& item);
    void onLayout(Item& item, sd_bus_message* reply);

    void showAll() override;
    void onActivate(uint64_t serial) override;
    void onSecondaryActivate(uint64_t serial) override;
    void onContextMenu(uint64_t serial) override;
    void onScroll(uint64_t serial, int32_t delta, bool isHorizontal) override;
    void onMenuOpened(uint64_t serial) override;
    void onMenuClicked(uint64_t serial, int32_t id) override;
    void onActivateMissing(Item& item);

    sd_bus* bus() const { return bus_; }

private:
    void show(const Item& item);
    void remove(uint64_t serial);
    void watchMenu(Item& item);
    void emit(const char* member, const std::string& key);

    sd_bus* bus_;
    Compositor& compositor_;
    std::map<uint64_t, std::unique_ptr<Item>> items_;
    uint64_t lastSerial_ = 0;
    std::vector<sd_bus_slot*> slots_;
};

// The icon to show: the named one from the icon themes, else the app's pixels.
Icon resolveIcon(const Item& item);

}  // namespace pctray
