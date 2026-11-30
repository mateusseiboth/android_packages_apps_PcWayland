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

struct pc_tray_item_v1;

namespace pctray {

// pc_tray_item_v1's values.
constexpr uint32_t kStatusPassive = 0;
constexpr uint32_t kStatusActive = 1;
constexpr uint32_t kStatusNeedsAttention = 2;
constexpr uint32_t kIconNone = 0;
constexpr uint32_t kIconPng = 1;
constexpr uint32_t kIconSvg = 2;
constexpr uint32_t kIconArgb32 = 3;
constexpr uint32_t kMenuDisabled = 1;
constexpr uint32_t kMenuSeparator = 2;
constexpr uint32_t kMenuCheckbox = 4;
constexpr uint32_t kMenuRadio = 8;
constexpr uint32_t kMenuChecked = 16;

// The compositor caps the same values; staying under them keeps what is shown whole.
constexpr size_t kMaxItems = 32;
constexpr int kMaxMenuEntries = 200;
constexpr int kMaxMenuDepth = 4;
constexpr size_t kMaxIconBytes = 512 * 1024;
constexpr int32_t kMaxPixmapSide = 256;

struct MenuEntry {
    int32_t id = 0;
    int32_t parent = 0;  // 0: the top level
    uint32_t flags = 0;
    std::string label;
};

struct Icon {
    uint32_t format = kIconNone;
    uint32_t width = 0;  // argb32 only
    uint32_t height = 0;
    std::string bytes;
};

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
    pc_tray_item_v1* proxy = nullptr;

    std::string key() const { return busName + path; }
};

class Compositor;

class Tray {
public:
    Tray(sd_bus* bus, Compositor& compositor);
    ~Tray();

    int start();  // owns the watcher names; < 0 when another watcher runs
    void registerItem(const std::string& sender, const std::string& service);
    void onNameGone(const std::string& name);
    std::vector<std::string> keys() const;

    Item* find(uint64_t serial) const;
    const std::map<uint64_t, std::unique_ptr<Item>>& items() const { return items_; }

    void fetch(Item& item);
    void onProperties(Item& item, sd_bus_message* reply);
    void fetchMenu(Item& item);
    void onLayout(Item& item, sd_bus_message* reply);

    // From the compositor (pc_tray_item_v1's events).
    void activate(Item& item);
    void secondaryActivate(Item& item);
    void contextMenu(Item& item);
    void scroll(Item& item, int32_t delta, bool isHorizontal);
    void menuOpened(Item& item);
    void menuClicked(Item& item, int32_t id);
    void onActivateMissing(Item& item);

    sd_bus* bus() const { return bus_; }

private:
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

// The pc_tray_v1 connection, reconnected when the compositor restarts.
class Compositor {
public:
    ~Compositor();
    void setTray(Tray* tray) { tray_ = tray; }
    bool connect();
    bool isConnected() const { return display_ != nullptr; }
    void disconnect();
    int fd() const;
    bool prepareRead();
    bool dispatchAfterPoll(bool isReadable);
    void flush();

    void show(Item& item);
    void hide(Item& item);

private:
    struct wl_display* display_ = nullptr;
    struct wl_registry* registry_ = nullptr;
    struct pc_tray_manager_v1* manager_ = nullptr;
    Tray* tray_ = nullptr;

    friend void onGlobal(void*, struct wl_registry*, uint32_t, const char*, uint32_t);
};

}  // namespace pctray
