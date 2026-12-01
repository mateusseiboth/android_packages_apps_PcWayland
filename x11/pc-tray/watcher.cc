#include <cstdio>
#include <cstring>
#include <functional>

#include <unistd.h>

#include "bus.h"
#include "tray.h"

namespace pctray {
namespace {

constexpr char kWatcherPath[] = "/StatusNotifierWatcher";
// KDE's names, which every library uses; some also look for the freedesktop ones.
constexpr const char* kWatcherInterfaces[] = {"org.kde.StatusNotifierWatcher", "org.freedesktop.StatusNotifierWatcher"};

// Where libappindicator puts its items, which have no Activate.
constexpr char kAppIndicatorPaths[] = "/org/ayatana/NotificationItem/";

Tray* gTray = nullptr;

int onRegisterItem(sd_bus_message* m, void*, sd_bus_error*) {
    const char* service = nullptr;
    int r = sd_bus_message_read(m, "s", &service);
    if (r < 0) return r;
    const char* sender = sd_bus_message_get_sender(m);
    gTray->registerItem(sender ? sender : "", service ? service : "");
    return sd_bus_reply_method_return(m, "");
}

int onRegisterHost(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, ""); }

int getItems(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    int r = sd_bus_message_open_container(reply, 'a', "s");
    for (const std::string& key : gTray->keys())
        if (r >= 0) r = sd_bus_message_append(reply, "s", key.c_str());
    return r < 0 ? r : sd_bus_message_close_container(reply);
}

int getHostRegistered(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "b", 1);
}

int getProtocolVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "i", 0);
}

const sd_bus_vtable kWatcher[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", onRegisterItem, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", onRegisterHost, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", getItems, 0, 0),
    SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", getHostRegistered, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ProtocolVersion", "i", getProtocolVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
    SD_BUS_SIGNAL("StatusNotifierHostUnregistered", "", 0),
    SD_BUS_VTABLE_END,
};

int onNameOwnerChanged(sd_bus_message* m, void*, sd_bus_error*) {
    const char *name = nullptr, *before = nullptr, *after = nullptr;
    if (sd_bus_message_read(m, "sss", &name, &before, &after) < 0) return 0;
    if (name && after && !*after) gTray->onNameGone(name);
    return 0;
}

// Any change the item announces (NewIcon, NewStatus, NewToolTip, PropertiesChanged...): read it again.
int onItemSignal(sd_bus_message*, void* userdata, sd_bus_error*) {
    if (Item* item = gTray->find(serialOf(userdata))) gTray->fetch(*item);
    return 0;
}

int onMenuSignal(sd_bus_message*, void* userdata, sd_bus_error*) {
    if (Item* item = gTray->find(serialOf(userdata))) gTray->fetchMenu(*item);
    return 0;
}

int onPropertiesReply(sd_bus_message* m, void* userdata, sd_bus_error*) {
    if (Item* item = gTray->find(serialOf(userdata))) gTray->onProperties(*item, m);
    return 0;
}

uint32_t statusOf(const std::string& s) {
    if (s == "Passive") return kStatusPassive;
    if (s == "NeedsAttention") return kStatusNeedsAttention;
    return kStatusActive;
}

// The largest pixmap no bigger than 64 pixels, else the smallest one: a status bar icon is small.
int readPixmaps(sd_bus_message* m, Icon& out) {
    out = Icon{};
    int r = sd_bus_message_enter_container(m, 'a', "(iiay)");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'r', "iiay")) > 0) {
        int32_t w = 0, h = 0;
        const void* data = nullptr;
        size_t size = 0;
        if (sd_bus_message_read(m, "ii", &w, &h) < 0 || sd_bus_message_read_array(m, 'y', &data, &size) < 0) return -1;
        sd_bus_message_exit_container(m);
        bool isValid = w > 0 && h > 0 && w <= kMaxPixmapSide && h <= kMaxPixmapSide && size == size_t(w) * h * 4;
        if (!isValid) continue;
        uint32_t side = uint32_t(w > h ? w : h);
        uint32_t best = out.width > out.height ? out.width : out.height;
        bool isBetter = out.format == kIconNone || (side <= 64 && (best > 64 || side > best)) || (best > 64 && side < best);
        if (!isBetter) continue;
        out.format = kIconArgb32;
        out.width = uint32_t(w);
        out.height = uint32_t(h);
        out.bytes.assign(static_cast<const char*>(data), size);
    }
    if (r < 0) return r;
    return sd_bus_message_exit_container(m);
}

// Tooltips may carry KDE's rich text: keep the words.
std::string withoutMarkup(const std::string& text) {
    std::string out;
    bool isInTag = false;
    for (char c : text) {
        if (c == '<') isInTag = true;
        else if (c == '>') isInTag = false;
        else if (!isInTag) out += c;
    }
    return out;
}

int readTooltip(sd_bus_message* m, std::string& out) {
    const char *title = nullptr, *text = nullptr;
    int r = sd_bus_message_enter_container(m, 'r', "sa(iiay)ss");
    if (r < 0) return r;
    if (sd_bus_message_skip(m, "s") < 0 || sd_bus_message_skip(m, "a(iiay)") < 0 ||
        sd_bus_message_read(m, "ss", &title, &text) < 0)
        return -1;
    std::string t = withoutMarkup(title ? title : ""), x = withoutMarkup(text ? text : "");
    out = x.empty() || x == t ? t : t.empty() ? x : t + ": " + x;
    return sd_bus_message_exit_container(m);
}

using PropertyReader = std::function<int(sd_bus_message*, Item&)>;

const std::map<std::string, std::pair<const char*, PropertyReader>>& propertyReaders() {
    static const std::map<std::string, std::pair<const char*, PropertyReader>> readers = {
        {"Id", {"s", [](sd_bus_message* m, Item& i) { return readString(m, i.id); }}},
        {"Title", {"s", [](sd_bus_message* m, Item& i) { return readString(m, i.title); }}},
        {"Status", {"s", [](sd_bus_message* m, Item& i) {
             std::string s;
             int r = readString(m, s);
             i.status = statusOf(s);
             return r;
         }}},
        {"IconName", {"s", [](sd_bus_message* m, Item& i) { return readString(m, i.iconName); }}},
        {"AttentionIconName", {"s", [](sd_bus_message* m, Item& i) { return readString(m, i.attentionIconName); }}},
        {"IconThemePath", {"s", [](sd_bus_message* m, Item& i) { return readString(m, i.iconThemePath); }}},
        {"Menu", {"o", [](sd_bus_message* m, Item& i) { return readObjectPath(m, i.menuPath); }}},
        {"ItemIsMenu", {"b", [](sd_bus_message* m, Item& i) {
             int b = 0;
             int r = sd_bus_message_read(m, "b", &b);
             i.isMenu = b != 0;
             return r;
         }}},
        {"IconPixmap", {"a(iiay)", [](sd_bus_message* m, Item& i) { return readPixmaps(m, i.pixmap); }}},
        {"AttentionIconPixmap", {"a(iiay)", [](sd_bus_message* m, Item& i) { return readPixmaps(m, i.attentionPixmap); }}},
        {"ToolTip", {"(sa(iiay)ss)", [](sd_bus_message* m, Item& i) { return readTooltip(m, i.tooltip); }}},
    };
    return readers;
}

// "service" is a bus name, a bus name followed by the object path, or (libappindicator, and every
// Flatpak app, which may not own a name) only the object path, on the sender's connection.
std::pair<std::string, std::string> parseService(const std::string& sender, const std::string& service) {
    if (!service.empty() && service[0] == '/') return {sender, service};
    size_t slash = service.find('/');
    if (slash != std::string::npos) return {service.substr(0, slash), service.substr(slash)};
    return {service, "/StatusNotifierItem"};
}

}  // namespace

int onLayoutReply(sd_bus_message* m, void* userdata, sd_bus_error*) {
    if (Item* item = gTray ? gTray->find(serialOf(userdata)) : nullptr) gTray->onLayout(*item, m);
    return 0;
}

// AboutToShow answers whether the menu changed for the occasion.
int onAboutToShowReply(sd_bus_message* m, void* userdata, sd_bus_error*) {
    Item* item = gTray ? gTray->find(serialOf(userdata)) : nullptr;
    int needsUpdate = 0;
    if (!item || sd_bus_message_is_method_error(m, nullptr) || sd_bus_message_read(m, "b", &needsUpdate) < 0) return 0;
    if (needsUpdate) gTray->fetchMenu(*item);
    return 0;
}

// An item without the method opens its menu from the next click on.
int onActivateReply(sd_bus_message* m, void* userdata, sd_bus_error*) {
    Item* item = gTray ? gTray->find(serialOf(userdata)) : nullptr;
    bool isMissing = sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_METHOD) ||
                     sd_bus_message_is_method_error(m, SD_BUS_ERROR_NOT_SUPPORTED);
    if (item && isMissing) gTray->onActivateMissing(*item);
    return 0;
}

Tray::Tray(sd_bus* bus, Compositor& compositor) : bus_(bus), compositor_(compositor) { gTray = this; }

Tray::~Tray() {
    for (auto& [serial, item] : items_) {
        sd_bus_slot_unref(item->itemMatch);
        sd_bus_slot_unref(item->menuMatch);
    }
    for (sd_bus_slot* slot : slots_) sd_bus_slot_unref(slot);
    gTray = nullptr;
}

int Tray::start() {
    for (const char* interface : kWatcherInterfaces) {
        sd_bus_slot* slot = nullptr;
        int r = sd_bus_add_object_vtable(bus_, &slot, kWatcherPath, interface, kWatcher, nullptr);
        if (r < 0) return r;
        slots_.push_back(slot);
    }
    sd_bus_slot* slot = nullptr;
    int r = sd_bus_match_signal(bus_, &slot, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                "NameOwnerChanged", onNameOwnerChanged, nullptr);
    if (r < 0) return r;
    slots_.push_back(slot);
    for (const char* interface : kWatcherInterfaces) {
        r = sd_bus_request_name(bus_, interface, 0);
        if (r < 0) return r;
    }
    char host[64];
    std::snprintf(host, sizeof host, "org.kde.StatusNotifierHost-%d", int(getpid()));
    sd_bus_request_name(bus_, host, 0);
    for (const char* interface : kWatcherInterfaces)
        sd_bus_emit_signal(bus_, kWatcherPath, interface, "StatusNotifierHostRegistered", "");
    return 0;
}

std::vector<std::string> Tray::keys() const {
    std::vector<std::string> out;
    for (const auto& [serial, item] : items_) out.push_back(item->key());
    return out;
}

Item* Tray::find(uint64_t serial) const {
    auto it = items_.find(serial);
    return it == items_.end() ? nullptr : it->second.get();
}

void Tray::emit(const char* member, const std::string& key) {
    for (const char* interface : kWatcherInterfaces) sd_bus_emit_signal(bus_, kWatcherPath, interface, member, "s", key.c_str());
}

void Tray::registerItem(const std::string& sender, const std::string& service) {
    auto [busName, path] = parseService(sender, service);
    if (busName.empty() || path.empty() || path[0] != '/') return;
    for (auto& [serial, item] : items_)
        if (item->busName == busName && item->path == path) return;
    if (items_.size() >= kMaxItems) return;

    auto item = std::make_unique<Item>();
    item->serial = ++lastSerial_;
    item->busName = busName;
    item->path = path;
    item->lacksActivate = path.rfind(kAppIndicatorPaths, 0) == 0;
    void* userdata = userdataOf(item->serial);
    sd_bus_match_signal(bus_, &item->itemMatch, busName.c_str(), path.c_str(), nullptr, nullptr, onItemSignal, userdata);
    Item& added = *item;
    items_[added.serial] = std::move(item);
    emit("StatusNotifierItemRegistered", added.key());
    fetch(added);
}

void Tray::onNameGone(const std::string& name) {
    std::vector<uint64_t> gone;
    for (auto& [serial, item] : items_)
        if (item->busName == name) gone.push_back(serial);
    for (uint64_t serial : gone) remove(serial);
}

void Tray::remove(uint64_t serial) {
    Item* item = find(serial);
    if (!item) return;
    compositor_.hide(serial);
    std::string key = item->key();
    sd_bus_slot_unref(item->itemMatch);
    sd_bus_slot_unref(item->menuMatch);
    items_.erase(serial);
    emit("StatusNotifierItemUnregistered", key);
}

void Tray::fetch(Item& item) {
    if (item.isFetching) {
        item.isDirty = true;
        return;
    }
    item.isFetching = true;
    item.isDirty = false;
    int r = sd_bus_call_method_async(bus_, nullptr, item.busName.c_str(), item.path.c_str(),
                                     "org.freedesktop.DBus.Properties", "GetAll", onPropertiesReply,
                                     userdataOf(item.serial), "s", item.interface.c_str());
    if (r < 0) item.isFetching = false;
}

void Tray::onProperties(Item& item, sd_bus_message* reply) {
    item.isFetching = false;
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        // A few apps name the interface after freedesktop.org.
        if (!item.hasProperties && item.interface == "org.kde.StatusNotifierItem") {
            item.interface = "org.freedesktop.StatusNotifierItem";
            fetch(item);
        }
        return;
    }
    std::string oldMenu = item.menuPath;
    if (sd_bus_message_enter_container(reply, 'a', "{sv}") < 0) return;
    while (sd_bus_message_enter_container(reply, 'e', "sv") > 0) {
        const char* key = nullptr;
        if (sd_bus_message_read(reply, "s", &key) < 0) break;
        auto it = propertyReaders().find(key ? key : "");
        if (it == propertyReaders().end()) {
            sd_bus_message_skip(reply, "v");
        } else {
            readVariant(reply, it->second.first, [&](sd_bus_message* m) { return it->second.second(m, item); });
        }
        sd_bus_message_exit_container(reply);
    }
    sd_bus_message_exit_container(reply);
    item.hasProperties = true;
    if (item.menuPath != oldMenu || !item.menuMatch) watchMenu(item);
    show(item);
    if (item.isDirty) fetch(item);
}

void Tray::watchMenu(Item& item) {
    if (item.matchedMenuPath == item.menuPath && item.menuMatch) return;
    sd_bus_slot_unref(item.menuMatch);
    item.menuMatch = nullptr;
    item.matchedMenuPath = item.menuPath;
    item.menu.clear();
    if (item.menuPath.empty() || item.menuPath == "/") return;
    sd_bus_match_signal(bus_, &item.menuMatch, item.busName.c_str(), item.menuPath.c_str(), "com.canonical.dbusmenu",
                        nullptr, onMenuSignal, userdataOf(item.serial));
    fetchMenu(item);
}

void Tray::showAll() {
    for (const auto& [serial, item] : items_) show(*item);
}

void Tray::show(const Item& item) {
    if (!item.hasProperties) return;
    ShownItem shown;
    shown.title = item.title.empty() ? item.id : item.title;
    shown.tooltip = item.tooltip;
    shown.status = item.status;
    shown.icon = resolveIcon(item);
    // A menu item without a menu would open an empty one: the click goes to the app instead.
    shown.isMenu = (item.isMenu || item.lacksActivate) && !item.menu.empty();
    shown.menu = item.menu;
    compositor_.show(item.serial, shown);
}

void Tray::onActivate(uint64_t serial) {
    const Item* item = find(serial);
    if (!item) return;
    sd_bus_call_method_async(bus_, nullptr, item->busName.c_str(), item->path.c_str(), item->interface.c_str(),
                             "Activate", onActivateReply, userdataOf(serial), "ii", 0, 0);
}

void Tray::onActivateMissing(Item& item) {
    item.lacksActivate = true;
    show(item);
}

void Tray::onSecondaryActivate(uint64_t serial) {
    const Item* item = find(serial);
    if (!item) return;
    sd_bus_call_method_async(bus_, nullptr, item->busName.c_str(), item->path.c_str(), item->interface.c_str(),
                             "SecondaryActivate", nullptr, nullptr, "ii", 0, 0);
}

void Tray::onContextMenu(uint64_t serial) {
    const Item* item = find(serial);
    if (!item) return;
    sd_bus_call_method_async(bus_, nullptr, item->busName.c_str(), item->path.c_str(), item->interface.c_str(),
                             "ContextMenu", nullptr, nullptr, "ii", 0, 0);
}

void Tray::onScroll(uint64_t serial, int32_t delta, bool isHorizontal) {
    const Item* item = find(serial);
    if (!item) return;
    sd_bus_call_method_async(bus_, nullptr, item->busName.c_str(), item->path.c_str(), item->interface.c_str(), "Scroll",
                             nullptr, nullptr, "is", delta, isHorizontal ? "horizontal" : "vertical");
}

}  // namespace pctray
