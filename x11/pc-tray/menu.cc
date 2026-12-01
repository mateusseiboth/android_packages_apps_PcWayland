// com.canonical.dbusmenu: the menu of a tray icon, read whole (GetLayout) and flattened for pc_tray_v1.
#include <ctime>

#include "bus.h"
#include "tray.h"

namespace pctray {
namespace {

constexpr char kMenuInterface[] = "com.canonical.dbusmenu";

struct EntryProperties {
    std::string label;
    bool isEnabled = true;
    bool isVisible = true;
    std::string type;
    std::string toggleType;
    int32_t toggleState = 0;
};

// "_File" shows "File" (the underscore marks a keyboard mnemonic); "__" is an underscore.
std::string withoutMnemonic(const std::string& label) {
    std::string out;
    for (size_t i = 0; i < label.size(); i++) {
        if (label[i] != '_') {
            out += label[i];
        } else if (i + 1 < label.size() && label[i + 1] == '_') {
            out += '_';
            i++;
        }
    }
    return out;
}

int readBool(sd_bus_message* m, bool& out) {
    int b = 0;
    int r = sd_bus_message_read(m, "b", &b);
    out = b != 0;
    return r;
}

int readProperties(sd_bus_message* m, EntryProperties& p) {
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        std::string key;
        if (readString(m, key) < 0) return -1;
        if (key == "label") r = readVariant(m, "s", [&](sd_bus_message* v) { return readString(v, p.label); });
        else if (key == "enabled") r = readVariant(m, "b", [&](sd_bus_message* v) { return readBool(v, p.isEnabled); });
        else if (key == "visible") r = readVariant(m, "b", [&](sd_bus_message* v) { return readBool(v, p.isVisible); });
        else if (key == "type") r = readVariant(m, "s", [&](sd_bus_message* v) { return readString(v, p.type); });
        else if (key == "toggle-type") r = readVariant(m, "s", [&](sd_bus_message* v) { return readString(v, p.toggleType); });
        else if (key == "toggle-state")
            r = readVariant(m, "i", [&](sd_bus_message* v) { return sd_bus_message_read(v, "i", &p.toggleState); });
        else r = sd_bus_message_skip(m, "v");
        if (r < 0) return r;
        sd_bus_message_exit_container(m);
    }
    if (r < 0) return r;
    return sd_bus_message_exit_container(m);
}

uint32_t flagsOf(const EntryProperties& p) {
    uint32_t flags = p.isEnabled ? 0 : kMenuDisabled;
    if (p.type == "separator") flags |= kMenuSeparator;
    if (p.toggleType == "checkmark") flags |= kMenuCheckbox;
    if (p.toggleType == "radio") flags |= kMenuRadio;
    if (p.toggleState == 1) flags |= kMenuChecked;
    return flags;
}

// One node (ia{sv}av) and its children. The root (the layout's id 0) is the top level itself; hidden
// entries are left out with their children, and so is what passes the limits.
int readNode(sd_bus_message* m, std::vector<MenuEntry>& out, int32_t parent, int depth, bool isRoot) {
    int r = sd_bus_message_enter_container(m, 'r', "ia{sv}av");
    if (r < 0) return r;
    int32_t id = 0;
    EntryProperties p;
    if (sd_bus_message_read(m, "i", &id) < 0 || readProperties(m, p) < 0) return -1;
    bool isKept = isRoot || (p.isVisible && id != 0 && depth <= kMaxMenuDepth && int(out.size()) < kMaxMenuEntries);
    if (isKept && !isRoot) out.push_back({id, parent, flagsOf(p), withoutMnemonic(p.label)});
    r = sd_bus_message_enter_container(m, 'a', "v");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'v', "(ia{sv}av)")) > 0) {
        if (isKept) {
            if (readNode(m, out, isRoot ? 0 : id, isRoot ? 1 : depth + 1, false) < 0) return -1;
        } else if (sd_bus_message_skip(m, "(ia{sv}av)") < 0) {
            return -1;
        }
        sd_bus_message_exit_container(m);
    }
    if (r < 0) return r;
    sd_bus_message_exit_container(m);
    return sd_bus_message_exit_container(m);
}

}  // namespace

int onLayoutReply(sd_bus_message* m, void* userdata, sd_bus_error*);
int onAboutToShowReply(sd_bus_message* m, void* userdata, sd_bus_error*);

void Tray::fetchMenu(Item& item) {
    if (item.menuPath.empty() || item.menuPath == "/") return;
    if (item.isMenuFetching) {
        item.isMenuDirty = true;
        return;
    }
    item.isMenuFetching = true;
    item.isMenuDirty = false;
    int r = sd_bus_call_method_async(bus_, nullptr, item.busName.c_str(), item.menuPath.c_str(), kMenuInterface,
                                     "GetLayout", onLayoutReply, userdataOf(item.serial), "iias", 0, -1, 0);
    if (r < 0) item.isMenuFetching = false;
}

void Tray::onLayout(Item& item, sd_bus_message* reply) {
    item.isMenuFetching = false;
    if (!sd_bus_message_is_method_error(reply, nullptr)) {
        uint32_t revision = 0;
        std::vector<MenuEntry> entries;
        if (sd_bus_message_read(reply, "u", &revision) >= 0 && readNode(reply, entries, 0, 0, true) >= 0) {
            item.menu = std::move(entries);
            show(item);
        }
    }
    if (item.isMenuDirty) fetchMenu(item);
}

void Tray::onMenuOpened(uint64_t serial) {
    const Item* item = find(serial);
    if (!item || item->menuPath.empty() || item->menuPath == "/") return;
    sd_bus_call_method_async(bus_, nullptr, item->busName.c_str(), item->menuPath.c_str(), kMenuInterface, "AboutToShow",
                             onAboutToShowReply, userdataOf(serial), "i", 0);
}

void Tray::onMenuClicked(uint64_t serial, int32_t id) {
    const Item* item = find(serial);
    if (!item || item->menuPath.empty() || item->menuPath == "/") return;
    sd_bus_call_method_async(bus_, nullptr, item->busName.c_str(), item->menuPath.c_str(), kMenuInterface, "Event",
                             nullptr, nullptr, "isvu", id, "clicked", "i", 0, uint32_t(std::time(nullptr)));
}

}  // namespace pctray
