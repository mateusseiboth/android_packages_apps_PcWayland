// org.freedesktop.impl.portal.Notification: a portal notification becomes a Desktop Notification of the
// session bus (pc-notifications shows it in Android); its clicks and buttons come back as the portal's
// ActionInvoked with the app's action and target.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <map>
#include <memory>
#include <utility>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Notification";
constexpr char kNotifications[] = "org.freedesktop.Notifications";
constexpr char kNotificationsPath[] = "/org/freedesktop/Notifications";
constexpr uint32_t kVersion = 2;
constexpr size_t kMaxIconBytes = 1 << 20;
constexpr char kDefaultKey[] = "default";

// A target variant kept for ActionInvoked: a sealed message holding it.
using Target = std::shared_ptr<sd_bus_message>;

struct Action {
    std::string name;
    Target target;
};

using Key = std::pair<std::string, std::string>;  // app id, the app's notification id

struct Entry {
    uint32_t serverId = 0;
    std::map<std::string, Action> actions;  // by the server's action key
    std::string iconPath;
};

struct Notifications {
    Portal& portal;
    std::map<Key, Entry> entries;
    std::map<uint32_t, Key> byServerId;
    uint64_t lastIcon = 0;
};

// What AddNotification gives, as Notify takes it.
struct Request {
    std::string title, body, markupBody, priority = "normal", category, themedIcon;
    std::string iconBytes;
    Action defaultAction;
    bool hasDefault = false;
    std::vector<std::pair<std::string, Action>> buttons;  // label, action
};

Target keepVariant(sd_bus* bus, sd_bus_message* m) {
    sd_bus_message* holder = nullptr;
    if (sd_bus_message_new_signal(bus, &holder, "/", kInterface, "Target") < 0) return nullptr;
    Target kept(holder, sd_bus_message_unref);
    if (sd_bus_message_copy(holder, m, false) < 0 || sd_bus_message_seal(holder, 0, 0) < 0) return nullptr;
    return kept;
}

std::string escaped(const std::string& text) {
    static const std::map<char, const char*> kEntities = {{'&', "&amp;"}, {'<', "&lt;"}, {'>', "&gt;"}};
    std::string out;
    for (char c : text) {
        auto entity = kEntities.find(c);
        out += entity == kEntities.end() ? std::string(1, c) : entity->second;
    }
    return out;
}

int readBytes(sd_bus_message* m, std::string& out) {
    const void* data = nullptr;
    size_t size = 0;
    int r = sd_bus_message_read_array(m, 'y', &data, &size);
    if (r >= 0 && size <= kMaxIconBytes) out.assign(static_cast<const char*>(data), size);
    return r;
}

int readFdBytes(sd_bus_message* m, std::string& out) {
    int fd = -1;
    int r = sd_bus_message_read(m, "h", &fd);
    if (r < 0) return r;
    char buffer[16384];
    for (off_t at = 0; out.size() < kMaxIconBytes;) {
        ssize_t n = pread(fd, buffer, sizeof buffer, at);
        if (n <= 0) break;
        out.append(buffer, size_t(n));
        at += n;
    }
    if (out.size() > kMaxIconBytes) out.clear();
    return 0;
}

// A serialized GIcon, (sv): "themed" (as), "bytes" (ay) or "file-descriptor" (h).
int readIcon(sd_bus_message* m, Request& request) {
    int r = sd_bus_message_enter_container(m, 'v', "(sv)");
    const char* kind = nullptr;
    if (r >= 0) r = sd_bus_message_enter_container(m, 'r', "sv");
    if (r >= 0) r = sd_bus_message_read(m, "s", &kind);
    if (r < 0) return r;
    std::vector<std::string> names;
    const std::map<std::string, std::function<int()>> kReaders = {
        {"themed", [&] { return readStringArrayVariant(m, names); }},
        {"bytes", [&] {
             int e = sd_bus_message_enter_container(m, 'v', "ay");
             if (e >= 0) e = readBytes(m, request.iconBytes);
             return e < 0 ? e : sd_bus_message_exit_container(m);
         }},
        {"file-descriptor", [&] {
             int e = sd_bus_message_enter_container(m, 'v', "h");
             if (e >= 0) e = readFdBytes(m, request.iconBytes);
             return e < 0 ? e : sd_bus_message_exit_container(m);
         }},
    };
    auto reader = kReaders.find(kind);
    r = reader == kReaders.end() ? sd_bus_message_skip(m, "v") : reader->second();
    if (r < 0) return r;
    if (!names.empty()) request.themedIcon = names.front();
    if ((r = sd_bus_message_exit_container(m)) < 0) return r;
    return sd_bus_message_exit_container(m);
}

int readButton(sd_bus* bus, sd_bus_message* m, Request& request) {
    Action action;
    const char *labelText = "", *actionName = "";
    int r = readOptions(m, {
        {"label", [&](sd_bus_message* v) { return readVariant(v, 's', &labelText); }},
        {"action", [&](sd_bus_message* v) { return readVariant(v, 's', &actionName); }},
        {"target", [&](sd_bus_message* v) {
             action.target = keepVariant(bus, v);
             return sd_bus_message_skip(v, "v");
         }},
    });
    if (r < 0) return r;
    action.name = actionName;
    if (*labelText && *actionName) request.buttons.emplace_back(labelText, action);
    return 0;
}

int readButtons(sd_bus* bus, sd_bus_message* m, Request& request) {
    int r = sd_bus_message_enter_container(m, 'v', "aa{sv}");
    if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "a{sv}");
    if (r < 0) return r;
    while ((r = sd_bus_message_at_end(m, false)) == 0) {
        if ((r = readButton(bus, m, request)) < 0) return r;
    }
    if (r < 0) return r;
    if ((r = sd_bus_message_exit_container(m)) < 0) return r;
    return sd_bus_message_exit_container(m);
}

int readRequest(sd_bus* bus, sd_bus_message* m, Request& request) {
    const char *title = "", *body = "", *markupBody = "", *priority = "normal", *category = "", *defaultAction = "";
    int r = readOptions(m, {
        {"title", [&](sd_bus_message* v) { return readVariant(v, 's', &title); }},
        {"body", [&](sd_bus_message* v) { return readVariant(v, 's', &body); }},
        {"markup-body", [&](sd_bus_message* v) { return readVariant(v, 's', &markupBody); }},
        {"priority", [&](sd_bus_message* v) { return readVariant(v, 's', &priority); }},
        {"category", [&](sd_bus_message* v) { return readVariant(v, 's', &category); }},
        {"default-action", [&](sd_bus_message* v) { return readVariant(v, 's', &defaultAction); }},
        {"default-action-target", [&](sd_bus_message* v) {
             request.defaultAction.target = keepVariant(bus, v);
             return sd_bus_message_skip(v, "v");
         }},
        {"icon", [&](sd_bus_message* v) { return readIcon(v, request); }},
        {"buttons", [&](sd_bus_message* v) { return readButtons(bus, v, request); }},
    });
    request.title = title;
    request.body = body;
    request.markupBody = markupBody;
    request.priority = priority;
    request.category = category;
    request.defaultAction.name = defaultAction;
    request.hasDefault = *defaultAction != 0;
    return r;
}

uint8_t urgencyOf(const std::string& priority) {
    static const std::map<std::string, uint8_t> kUrgencies = {{"low", 0}, {"normal", 1}, {"high", 1}, {"urgent", 2}};
    auto urgency = kUrgencies.find(priority);
    return urgency == kUrgencies.end() ? 1 : urgency->second;
}

// The icon's bytes in a file of the runtime folder, for the server's image-path; "" when there are none.
std::string saveIcon(Notifications& n, const Request& request, Entry& entry) {
    if (request.iconBytes.empty()) return "";
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime) return "";
    std::string folder = std::string(runtime) + "/pc-portal";
    mkdir(folder.c_str(), 0700);
    if (entry.iconPath.empty()) entry.iconPath = folder + "/icon-" + std::to_string(++n.lastIcon);
    int fd = open(entry.iconPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return "";
    bool isWritten = write(fd, request.iconBytes.data(), request.iconBytes.size()) == ssize_t(request.iconBytes.size());
    close(fd);
    return isWritten ? entry.iconPath : "";
}

int appendHints(sd_bus_message* call, const Key& key, const Request& request, const std::string& imagePath) {
    int r = sd_bus_message_open_container(call, 'a', "{sv}");
    if (r >= 0) r = appendEntry(call, "urgency", "y", urgencyOf(request.priority));
    if (r >= 0 && !key.first.empty()) r = appendEntry(call, "desktop-entry", "s", key.first.c_str());
    if (r >= 0 && !request.category.empty()) r = appendEntry(call, "category", "s", request.category.c_str());
    if (r >= 0 && !imagePath.empty()) r = appendEntry(call, "image-path", "s", imagePath.c_str());
    return r < 0 ? r : sd_bus_message_close_container(call);
}

int appendActions(sd_bus_message* call, const Request& request, Entry& entry) {
    entry.actions.clear();
    int r = sd_bus_message_open_container(call, 'a', "s");
    if (r >= 0 && request.hasDefault) {
        r = sd_bus_message_append(call, "ss", kDefaultKey, "");
        entry.actions[kDefaultKey] = request.defaultAction;
    }
    for (size_t i = 0; i < request.buttons.size() && r >= 0; i++) {
        std::string key = "button-" + std::to_string(i);
        r = sd_bus_message_append(call, "ss", key.c_str(), request.buttons[i].first.c_str());
        entry.actions[key] = request.buttons[i].second;
    }
    return r < 0 ? r : sd_bus_message_close_container(call);
}

struct Sent {
    Notifications* notifications;
    Key key;
};

int onNotified(sd_bus_message* reply, void* userdata, sd_bus_error*) {
    std::unique_ptr<Sent> sent(static_cast<Sent*>(userdata));
    uint32_t serverId = 0;
    if (sd_bus_message_is_method_error(reply, nullptr) || sd_bus_message_read(reply, "u", &serverId) < 0) return 0;
    Notifications& n = *sent->notifications;
    auto entry = n.entries.find(sent->key);
    if (entry == n.entries.end()) {
        sd_bus_call_method_async(n.portal.bus(), nullptr, kNotifications, kNotificationsPath, kNotifications,
                                 "CloseNotification", nullptr, nullptr, "u", serverId);
        return 0;
    }
    entry->second.serverId = serverId;
    n.byServerId[serverId] = sent->key;
    return 0;
}

int onAddNotification(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& n = *static_cast<Notifications*>(userdata);
    const char *appId = nullptr, *id = nullptr;
    Request request;
    int r = sd_bus_message_read(m, "ss", &appId, &id);
    if (r >= 0) r = readRequest(n.portal.bus(), m, request);
    if (r < 0) return r;
    Key key{appId, id};
    Entry& entry = n.entries[key];
    std::string body = request.markupBody.empty() ? escaped(request.body) : request.markupBody;
    std::string imagePath = saveIcon(n, request, entry);
    sd_bus_message* call = nullptr;
    r = sd_bus_message_new_method_call(n.portal.bus(), &call, kNotifications, kNotificationsPath, kNotifications, "Notify");
    if (r >= 0) r = sd_bus_message_append(call, "susss", appId, entry.serverId, request.themedIcon.c_str(),
                                          request.title.c_str(), body.c_str());
    if (r >= 0) r = appendActions(call, request, entry);
    if (r >= 0) r = appendHints(call, key, request, imagePath);
    if (r >= 0) r = sd_bus_message_append(call, "i", -1);
    auto* sent = new Sent{&n, key};
    if (r >= 0) r = sd_bus_call_async(n.portal.bus(), nullptr, call, onNotified, sent, 0);
    if (r < 0) delete sent;
    sd_bus_message_unref(call);
    return sd_bus_reply_method_return(m, "");
}

void forget(Notifications& n, const Key& key) {
    auto entry = n.entries.find(key);
    if (entry == n.entries.end()) return;
    if (!entry->second.iconPath.empty()) unlink(entry->second.iconPath.c_str());
    n.byServerId.erase(entry->second.serverId);
    n.entries.erase(entry);
}

int onRemoveNotification(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& n = *static_cast<Notifications*>(userdata);
    const char *appId = nullptr, *id = nullptr;
    int r = sd_bus_message_read(m, "ss", &appId, &id);
    if (r < 0) return r;
    auto entry = n.entries.find({appId, id});
    if (entry != n.entries.end() && entry->second.serverId) {
        sd_bus_call_method_async(n.portal.bus(), nullptr, kNotifications, kNotificationsPath, kNotifications,
                                 "CloseNotification", nullptr, nullptr, "u", entry->second.serverId);
    }
    forget(n, {appId, id});
    return sd_bus_reply_method_return(m, "");
}

int emitActionInvoked(Notifications& n, const Key& key, const Action& action) {
    sd_bus_message* signal = nullptr;
    int r = sd_bus_message_new_signal(n.portal.bus(), &signal, kObjectPath, kInterface, "ActionInvoked");
    if (r >= 0) r = sd_bus_message_append(signal, "sss", key.first.c_str(), key.second.c_str(), action.name.c_str());
    if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "v");
    if (r >= 0 && action.target && sd_bus_message_rewind(action.target.get(), true) >= 0)
        r = sd_bus_message_copy(signal, action.target.get(), false);
    if (r >= 0) r = sd_bus_message_close_container(signal);
    if (r >= 0) r = sd_bus_send(nullptr, signal, nullptr);
    sd_bus_message_unref(signal);
    return r;
}

int onServerAction(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& n = *static_cast<Notifications*>(userdata);
    uint32_t serverId = 0;
    const char* actionKey = nullptr;
    if (sd_bus_message_read(m, "us", &serverId, &actionKey) < 0) return 0;
    auto key = n.byServerId.find(serverId);
    if (key == n.byServerId.end()) return 0;
    const Entry& entry = n.entries[key->second];
    auto action = entry.actions.find(actionKey);
    if (action != entry.actions.end()) emitActionInvoked(n, key->second, action->second);
    return 0;
}

int onServerClosed(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& n = *static_cast<Notifications*>(userdata);
    uint32_t serverId = 0, reason = 0;
    if (sd_bus_message_read(m, "uu", &serverId, &reason) < 0) return 0;
    auto key = n.byServerId.find(serverId);
    if (key != n.byServerId.end()) forget(n, Key(key->second));
    return 0;
}

int onVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kVersion);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("AddNotification", "ssa{sv}", "", onAddNotification, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RemoveNotification", "ss", "", onRemoveNotification, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("ActionInvoked", "sssav", 0),
    SD_BUS_PROPERTY("version", "u", onVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addNotification(Portal& portal) {
    static Notifications notifications{portal, {}, {}, 0};
    int r = sd_bus_match_signal(portal.bus(), nullptr, kNotifications, kNotificationsPath, kNotifications,
                                "ActionInvoked", onServerAction, &notifications);
    if (r >= 0) r = sd_bus_match_signal(portal.bus(), nullptr, kNotifications, kNotificationsPath, kNotifications,
                                        "NotificationClosed", onServerClosed, &notifications);
    if (r < 0) return r;
    return portal.addInterface(kInterface, kVtable, &notifications);
}

}  // namespace pcportal
