// org.freedesktop.impl.portal.GlobalShortcuts (version 2): an app's keys that work wherever the focus is. Android
// keeps the bindings: BindShortcuts asks it ("portal.shortcuts_bind"), which asks the person once for the
// shortcuts it does not know yet and answers with the ones bound and their keys. While a session holds them, pc-portal
// says so ("portal.shortcuts_active"): Android takes those keys from every window then (a custom input gesture,
// KEY_GESTURE_TYPE_PC_LINUX_SHORTCUT) and sends each press and release ("portal.shortcut"), which become Activated
// and Deactivated on the sessions of that app. A binding the person removes in Android comes back as
// "portal.shortcuts_changed" (ShortcutsChanged). Bindings are by app id and shortcut id; outside Flatpak the app id is
// usually empty, so the shortcut ids tell the apps apart.
#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <utility>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.GlobalShortcuts";
constexpr char kSessionInterface[] = "org.freedesktop.impl.portal.Session";
constexpr uint32_t kVersion = 2;

struct Shortcut {
    std::string description;
    std::string trigger;  // as the person reads it, "Alt+Space"
};
using ShortcutList = std::vector<std::pair<std::string, Shortcut>>;  // by shortcut id, in the app's order

struct Session {
    std::string appId;
    bool hasBound = false;  // BindShortcuts answered: `bound` is the session's own list
    ShortcutList bound;
};

struct Shortcuts {
    Portal& portal;
    std::map<std::string, Session> sessions;          // by session handle
    std::map<std::string, std::vector<std::string>> active;  // by app id: what Android was told is held
};

Shortcuts& shortcutsOf(void* userdata) { return *static_cast<Shortcuts*>(userdata); }

// a(sa{sv}): each shortcut's id with its description and trigger_description.
int appendShortcuts(sd_bus_message* m, const ShortcutList& list) {
    int r = sd_bus_message_open_container(m, 'a', "(sa{sv})");
    for (const auto& [id, shortcut] : list) {
        if (r >= 0) r = sd_bus_message_open_container(m, 'r', "sa{sv}");
        if (r >= 0) r = sd_bus_message_append(m, "s", id.c_str());
        if (r >= 0) r = sd_bus_message_open_container(m, 'a', "{sv}");
        if (r >= 0) r = appendEntry(m, "description", "s", shortcut.description.c_str());
        if (r >= 0) r = appendEntry(m, "trigger_description", "s", shortcut.trigger.c_str());
        if (r >= 0) r = sd_bus_message_close_container(m);
        if (r >= 0) r = sd_bus_message_close_container(m);
    }
    if (r >= 0) r = sd_bus_message_close_container(m);
    return r;
}

int appendShortcutsEntry(sd_bus_message* reply, const ShortcutList& list) {
    int r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r >= 0) r = sd_bus_message_append(reply, "s", "shortcuts");
    if (r >= 0) r = sd_bus_message_open_container(reply, 'v', "a(sa{sv})");
    if (r >= 0) r = appendShortcuts(reply, list);
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_message_close_container(reply);
    return r;
}

// Android's answer to a bind or a list: "ids", "descriptions" and "triggers", one entry each per shortcut.
ShortcutList shortcutsOfAnswer(const Fields& answer) {
    std::vector<std::string> ids = parseStringList(textOf(answer, "ids"));
    std::vector<std::string> descriptions = parseStringList(textOf(answer, "descriptions"));
    std::vector<std::string> triggers = parseStringList(textOf(answer, "triggers"));
    ShortcutList list;
    for (size_t i = 0; i < ids.size(); i++) {
        list.push_back({ids[i], {i < descriptions.size() ? descriptions[i] : "", i < triggers.size() ? triggers[i] : ""}});
    }
    return list;
}

// The ids the app's sessions hold now, told to Android when they change (none: Android lets the keys go).
void sendActive(Shortcuts& shortcuts, const std::string& appId) {
    std::set<std::string> held;
    for (const auto& [handle, session] : shortcuts.sessions) {
        if (session.appId != appId) continue;
        for (const auto& [id, shortcut] : session.bound) held.insert(id);
    }
    std::vector<std::string> ids(held.begin(), held.end());
    auto known = shortcuts.active.find(appId);
    if (known != shortcuts.active.end() && known->second == ids) return;
    if (known == shortcuts.active.end() && ids.empty()) return;
    JsonObject line;
    line.text("type", "portal.shortcuts_active").number("id", int64_t(shortcuts.portal.nextId())).text("app_id", appId);
    line.raw("ids", writeStringList(ids));
    shortcuts.portal.tell(line.line());
    if (ids.empty()) shortcuts.active.erase(appId);
    if (!ids.empty()) shortcuts.active[appId] = std::move(ids);
}

void emitShortcutsChanged(sd_bus* bus, const std::string& handle, const ShortcutList& list) {
    sd_bus_message* signal = nullptr;
    int r = sd_bus_message_new_signal(bus, &signal, kObjectPath, kInterface, "ShortcutsChanged");
    if (r >= 0) r = sd_bus_message_append(signal, "o", handle.c_str());
    if (r >= 0) r = appendShortcuts(signal, list);
    if (r >= 0) sd_bus_send(nullptr, signal, nullptr);
    sd_bus_message_unref(signal);
}

int onCreateSession(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& shortcuts = shortcutsOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr;
    int r = sd_bus_message_read(m, "oos", &handle, &session, &appId);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    shortcuts.sessions[session] = Session{appId, false, {}};
    std::string path = session, app = appId;
    shortcuts.portal.exportRequest(session, [&shortcuts, path, app] {
        shortcuts.sessions.erase(path);
        sendActive(shortcuts, app);
    }, kSessionInterface);
    return Portal::replyNow(m, kResponseOk);
}

// a(sa{sv}) of the app: each id with its description and preferred_trigger (the shortcuts spec's "CTRL+ALT+a").
int readWishes(sd_bus_message* m, std::vector<std::string>& ids, std::vector<std::string>& descriptions,
               std::vector<std::string>& triggers) {
    int r = sd_bus_message_enter_container(m, 'a', "(sa{sv})");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'r', "sa{sv}")) > 0) {
        const char *id = nullptr, *description = "", *trigger = "";
        if ((r = sd_bus_message_read(m, "s", &id)) < 0) return r;
        r = readOptions(m, {
            {"description", [&](sd_bus_message* v) { return readVariant(v, 's', &description); }},
            {"preferred_trigger", [&](sd_bus_message* v) { return readVariant(v, 's', &trigger); }},
        });
        if (r < 0) return r;
        ids.emplace_back(id);
        descriptions.emplace_back(description);
        triggers.emplace_back(trigger);
        if ((r = sd_bus_message_exit_container(m)) < 0) return r;
    }
    if (r < 0) return r;
    return sd_bus_message_exit_container(m);
}

void onBound(Shortcuts& shortcuts, const std::string& handle, sd_bus_message* call, uint32_t response,
             const Fields& answer) {
    auto found = shortcuts.sessions.find(handle);
    if (found == shortcuts.sessions.end() || response != kResponseOk) {
        Portal::replyNow(call, found == shortcuts.sessions.end() ? kResponseFailed : response);
        return;
    }
    found->second.hasBound = true;
    found->second.bound = shortcutsOfAnswer(answer);
    ShortcutList bound = found->second.bound;
    Portal::replyNow(call, kResponseOk, [&bound](sd_bus_message* reply, const Fields&) {
        return appendShortcutsEntry(reply, bound);
    });
    sendActive(shortcuts, found->second.appId);
}

int onBindShortcuts(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& shortcuts = shortcutsOf(userdata);
    const char *handle = nullptr, *session = nullptr, *parent = nullptr;
    std::vector<std::string> ids, descriptions, triggers;
    int r = sd_bus_message_read(m, "oo", &handle, &session);
    if (r >= 0) r = readWishes(m, ids, descriptions, triggers);
    if (r >= 0) r = sd_bus_message_read(m, "s", &parent);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    auto found = shortcuts.sessions.find(session);
    if (found == shortcuts.sessions.end()) return Portal::replyNow(m, kResponseFailed);
    uint64_t id = shortcuts.portal.nextId();
    JsonObject line;
    line.text("type", "portal.shortcuts_bind").number("id", int64_t(id)).text("app_id", found->second.appId);
    line.raw("ids", writeStringList(ids)).raw("descriptions", writeStringList(descriptions));
    line.raw("triggers", writeStringList(triggers));
    std::string path = session;
    return shortcuts.portal.askThen(m, handle, id, line, [&shortcuts, path](sd_bus_message* call, uint32_t response,
                                                                             const Fields& answer) {
        onBound(shortcuts, path, call, response, answer);
    });
}

// The session's own list once it bound; before that, what Android keeps from earlier sessions of the app.
int onListShortcuts(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& shortcuts = shortcutsOf(userdata);
    const char *handle = nullptr, *session = nullptr;
    int r = sd_bus_message_read(m, "oo", &handle, &session);
    if (r < 0) return r;
    auto found = shortcuts.sessions.find(session);
    if (found == shortcuts.sessions.end()) return Portal::replyNow(m, kResponseFailed);
    if (found->second.hasBound) {
        ShortcutList bound = found->second.bound;
        return Portal::replyNow(m, kResponseOk, [&bound](sd_bus_message* reply, const Fields&) {
            return appendShortcutsEntry(reply, bound);
        });
    }
    uint64_t id = shortcuts.portal.nextId();
    JsonObject line;
    line.text("type", "portal.shortcuts_list").number("id", int64_t(id)).text("app_id", found->second.appId);
    return shortcuts.portal.askThen(m, handle, id, line, [](sd_bus_message* call, uint32_t response, const Fields& answer) {
        ShortcutList listed = shortcutsOfAnswer(answer);
        Portal::replyNow(call, response, [&listed](sd_bus_message* reply, const Fields&) {
            return appendShortcutsEntry(reply, listed);
        });
    });
}

// Android shows the app's bindings, where the person can remove them.
int onConfigureShortcuts(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& shortcuts = shortcutsOf(userdata);
    const char *session = nullptr, *parent = nullptr;
    int r = sd_bus_message_read(m, "os", &session, &parent);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    auto found = shortcuts.sessions.find(session);
    if (found != shortcuts.sessions.end()) {
        JsonObject line;
        line.text("type", "portal.shortcuts_configure").number("id", int64_t(shortcuts.portal.nextId()));
        shortcuts.portal.tell(line.text("app_id", found->second.appId).line());
    }
    return sd_bus_reply_method_return(m, "");
}

// A press ("activated": true) or the release of a held shortcut: every session of the app that bound it hears it.
void onShortcut(Shortcuts& shortcuts, const Fields& fields) {
    std::string appId = textOf(fields, "app_id"), id = textOf(fields, "shortcut");
    const char* name = textOf(fields, "activated") == "true" ? "Activated" : "Deactivated";
    uint64_t timestamp = pcnotify::nowMs();
    for (const auto& [handle, session] : shortcuts.sessions) {
        if (session.appId != appId) continue;
        bool isBound = std::any_of(session.bound.begin(), session.bound.end(), [&id](const auto& s) { return s.first == id; });
        if (!isBound) continue;
        sd_bus_emit_signal(shortcuts.portal.bus(), kObjectPath, kInterface, name, "osta{sv}", handle.c_str(), id.c_str(),
                           timestamp, 0u);
    }
}

// The person removed bindings of the app in Android: what remains is the list; each session keeps its part of it.
void onShortcutsChanged(Shortcuts& shortcuts, const Fields& fields) {
    std::string appId = textOf(fields, "app_id");
    ShortcutList remaining = shortcutsOfAnswer(fields);
    for (auto& [handle, session] : shortcuts.sessions) {
        if (session.appId != appId || !session.hasBound) continue;
        ShortcutList kept;
        for (const auto& [id, shortcut] : session.bound) {
            auto now = std::find_if(remaining.begin(), remaining.end(), [&id](const auto& s) { return s.first == id; });
            if (now != remaining.end()) kept.push_back(*now);
        }
        if (kept.size() == session.bound.size()) continue;
        session.bound = std::move(kept);
        emitShortcutsChanged(shortcuts.portal.bus(), handle, session.bound);
    }
    sendActive(shortcuts, appId);
}

int onVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kVersion);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("CreateSession", "oosa{sv}", "ua{sv}", onCreateSession, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("BindShortcuts", "ooa(sa{sv})sa{sv}", "ua{sv}", onBindShortcuts, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ListShortcuts", "oo", "ua{sv}", onListShortcuts, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ConfigureShortcuts", "osa{sv}", "", onConfigureShortcuts, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("Activated", "osta{sv}", 0),
    SD_BUS_SIGNAL("Deactivated", "osta{sv}", 0),
    SD_BUS_SIGNAL("ShortcutsChanged", "oa(sa{sv})", 0),
    SD_BUS_PROPERTY("version", "u", onVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END,
};

}  // namespace

// Android forgets what was held with the connection: the next hello hears it again.
int addGlobalShortcuts(Portal& portal) {
    static Shortcuts shortcuts{portal, {}, {}};
    portal.onAndroid("portal.shortcut", [](const Fields& fields) { onShortcut(shortcuts, fields); });
    portal.onAndroid("portal.shortcuts_changed", [](const Fields& fields) { onShortcutsChanged(shortcuts, fields); });
    portal.onAndroidReady([] {
        std::map<std::string, std::vector<std::string>> held = std::move(shortcuts.active);
        shortcuts.active.clear();
        for (const auto& [appId, ids] : held) sendActive(shortcuts, appId);
    });
    return portal.addInterface(kInterface, kVtable, &shortcuts);
}

}  // namespace pcportal
