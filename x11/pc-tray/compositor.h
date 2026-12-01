// The pc_tray_v1 connection to the compositor, shared by pc-tray and pc-tray-x11: shows tray items and
// hands back what the person did with them. Connected again when the compositor restarts.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct pc_tray_item_v1;
struct pc_tray_manager_v1;
struct wl_display;
struct wl_registry;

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

uint64_t nowMs();  // monotonic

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

struct ShownItem {
    std::string title;
    std::string tooltip;
    uint32_t status = kStatusActive;
    Icon icon;
    bool isMenu = false;
    std::vector<MenuEntry> menu;
};

// Items go by a serial of the program's own, never reused: an event of an item that is already gone
// finds nothing.
class ItemSource {
public:
    virtual ~ItemSource() = default;
    virtual void showAll() = 0;  // the compositor came (back): every item again
    virtual void onActivate(uint64_t serial) = 0;
    virtual void onSecondaryActivate(uint64_t serial) = 0;
    virtual void onContextMenu(uint64_t serial) = 0;
    virtual void onScroll(uint64_t serial, int32_t delta, bool isHorizontal) = 0;
    virtual void onMenuOpened(uint64_t) {}
    virtual void onMenuClicked(uint64_t, int32_t) {}
};

class Compositor {
public:
    Compositor() = default;
    ~Compositor();
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;

    void setSource(ItemSource* source) { source_ = source; }
    // Connects when it is time to try again (every 5 s), and sends what is queued.
    void keepConnected();
    bool isConnected() const { return display_ != nullptr; }
    void disconnect();
    int fd() const;
    bool prepareRead();
    void dispatchAfterPoll(short revents);

    void show(uint64_t serial, const ShownItem& item);
    void hide(uint64_t serial);
    bool isShown(uint64_t serial) const { return proxies_.count(serial) != 0; }

private:
    friend struct CompositorEvents;
    bool connect();
    uint64_t serialOf(pc_tray_item_v1* proxy) const;

    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    pc_tray_manager_v1* manager_ = nullptr;
    ItemSource* source_ = nullptr;
    std::map<uint64_t, pc_tray_item_v1*> proxies_;
    uint64_t nextConnectMs_ = 0;
};

constexpr int kReconnectMs = 5000;

}  // namespace pctray
