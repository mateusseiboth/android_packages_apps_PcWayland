// org.freedesktop.impl.portal.RemoteDesktop (version 1): an app types into the focused Linux window (dictation,
// paste, automation). Keyboard only: AvailableDeviceTypes is 1. Start asks Android ("portal.remote_start"), which
// shows its consent dialog and a notification with Stop while the session runs; each key then goes to Android
// ("portal.remote_key"), and the compositor hands it to the focused Linux window when that window is of this
// container. Nothing reaches Android apps. Android's Stop comes back as "portal.remote_stopped" and closes the
// session. No screen cast rides on these sessions and nothing is persisted (restore_data is not returned).
#include <cstdlib>
#include <map>
#include <string>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.RemoteDesktop";
constexpr char kSessionInterface[] = "org.freedesktop.impl.portal.Session";
constexpr uint32_t kVersion = 1;
constexpr uint32_t kDeviceKeyboard = 1;
constexpr uint32_t kKeyPressed = 1;

struct Remote {
    std::string appId;
    uint32_t devices = 0;  // chosen in SelectDevices
    uint64_t id = 0;       // the Start request's: Android's name for the session
    bool isStarted = false;
};

struct Remotes {
    Portal& portal;
    std::map<std::string, Remote> sessions;  // by session handle
};

Remotes& remotesOf(void* userdata) { return *static_cast<Remotes*>(userdata); }

// The session is over (the app closed it, Android stopped it, or the connection ended): Android lets its keys go.
void endRemote(Remotes& remotes, const std::string& session) {
    auto found = remotes.sessions.find(session);
    if (found == remotes.sessions.end()) return;
    uint64_t id = found->second.id;
    remotes.sessions.erase(found);
    if (id) remotes.portal.tell(JsonObject().text("type", "portal.remote_stop").number("id", int64_t(id)).line());
}

// Ended by Android: the app learns that the session closed.
void closeRemote(Remotes& remotes, const std::string& session) {
    endRemote(remotes, session);
    sd_bus_emit_signal(remotes.portal.bus(), session.c_str(), kSessionInterface, "Closed", nullptr);
    remotes.portal.closeHandle(session);
}

int onCreateSession(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& remotes = remotesOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr;
    int r = sd_bus_message_read(m, "oos", &handle, &session, &appId);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    remotes.sessions[session] = Remote{appId, 0, 0, false};
    std::string path = session;
    remotes.portal.exportRequest(session, [&remotes, path] { endRemote(remotes, path); }, kSessionInterface);
    return Portal::replyNow(m, kResponseOk);
}

// "types" absent means every type there is: the keyboard.
int onSelectDevices(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& remotes = remotesOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr;
    uint32_t types = kDeviceKeyboard;
    int r = sd_bus_message_read(m, "oos", &handle, &session, &appId);
    if (r >= 0) r = readOptions(m, {{"types", [&](sd_bus_message* v) { return readVariant(v, 'u', &types); }}});
    if (r < 0) return r;
    auto found = remotes.sessions.find(session);
    if (found == remotes.sessions.end() || found->second.isStarted || !(types & kDeviceKeyboard)) {
        return Portal::replyNow(m, kResponseFailed);
    }
    found->second.devices = kDeviceKeyboard;
    return Portal::replyNow(m, kResponseOk);
}

void onStarted(Remotes& remotes, const std::string& session, sd_bus_message* call, uint32_t response) {
    auto found = remotes.sessions.find(session);
    if (found == remotes.sessions.end() || response != kResponseOk) {
        Portal::replyNow(call, found == remotes.sessions.end() ? kResponseFailed : response);
        return endRemote(remotes, session);
    }
    found->second.isStarted = true;
    uint32_t devices = found->second.devices;
    Portal::replyNow(call, kResponseOk, [devices](sd_bus_message* reply, const Fields&) {
        return appendEntry(reply, "devices", "u", devices);
    });
}

int onStart(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& remotes = remotesOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr, *parent = nullptr;
    int r = sd_bus_message_read(m, "ooss", &handle, &session, &appId, &parent);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    auto found = remotes.sessions.find(session);
    if (found == remotes.sessions.end() || found->second.id || !found->second.devices) {
        return Portal::replyNow(m, kResponseFailed);
    }
    uint64_t id = remotes.portal.nextId();
    found->second.id = id;
    JsonObject line;
    line.text("type", "portal.remote_start").number("id", int64_t(id)).text("app_id", found->second.appId);
    line.flag("keyboard", true);
    std::string path = session;
    return remotes.portal.askThen(m, handle, id, line, [&remotes, path](sd_bus_message* call, uint32_t response,
                                                                         const Fields&) {
        onStarted(remotes, path, call, response);
    });
}

// One key of a started keyboard session; `member` is "keycode" (evdev) or "keysym". Others are dropped.
int sendKey(sd_bus_message* m, Remotes& remotes, const char* member) {
    const char* session = nullptr;
    int32_t value = 0;
    uint32_t state = 0;
    int r = sd_bus_message_read(m, "o", &session);
    if (r >= 0) r = readOptions(m, {});
    if (r >= 0) r = sd_bus_message_read(m, "iu", &value, &state);
    if (r < 0) return r;
    auto found = remotes.sessions.find(session);
    bool isLive = found != remotes.sessions.end() && found->second.isStarted && (found->second.devices & kDeviceKeyboard);
    if (isLive) {
        JsonObject line;
        line.text("type", "portal.remote_key").number("id", int64_t(found->second.id)).number(member, value);
        remotes.portal.tell(line.flag("pressed", state == kKeyPressed).line());
    }
    return sd_bus_reply_method_return(m, "");
}

int onKeycode(sd_bus_message* m, void* userdata, sd_bus_error*) { return sendKey(m, remotesOf(userdata), "keycode"); }

int onKeysym(sd_bus_message* m, void* userdata, sd_bus_error*) { return sendKey(m, remotesOf(userdata), "keysym"); }

// Pointer and touch are not offered (AvailableDeviceTypes); the frontend never forwards them, and a stray call does
// nothing.
int onIgnored(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, ""); }

int onDeviceTypes(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kDeviceKeyboard);
}

int onVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kVersion);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("CreateSession", "oosa{sv}", "ua{sv}", onCreateSession, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SelectDevices", "oosa{sv}", "ua{sv}", onSelectDevices, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Start", "oossa{sv}", "ua{sv}", onStart, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyKeyboardKeycode", "oa{sv}iu", "", onKeycode, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyKeyboardKeysym", "oa{sv}iu", "", onKeysym, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyPointerMotion", "oa{sv}dd", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyPointerMotionAbsolute", "oa{sv}udd", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyPointerButton", "oa{sv}iu", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyPointerAxis", "oa{sv}dd", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyPointerAxisDiscrete", "oa{sv}ui", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyTouchDown", "oa{sv}uudd", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyTouchMotion", "oa{sv}uudd", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyTouchUp", "oa{sv}u", "", onIgnored, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("AvailableDeviceTypes", "u", onDeviceTypes, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("version", "u", onVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END,
};

}  // namespace

// Android ends every session of a connection with it: a new hello means the started ones are gone.
int addRemoteDesktop(Portal& portal) {
    static Remotes remotes{portal, {}};
    portal.onAndroid("portal.remote_stopped", [](const Fields& fields) {
        uint64_t id = std::strtoull(textOf(fields, "id").c_str(), nullptr, 10);
        for (const auto& [session, remote] : remotes.sessions) {
            if (remote.id != id || !remote.isStarted) continue;
            std::string ended = session;  // the entry goes with it
            return closeRemote(remotes, ended);
        }
    });
    portal.onAndroidReady([] {
        std::vector<std::string> started;
        for (const auto& [session, remote] : remotes.sessions) {
            if (remote.isStarted) started.push_back(session);
        }
        for (const std::string& session : started) closeRemote(remotes, session);
    });
    return portal.addInterface(kInterface, kVtable, &remotes);
}

}  // namespace pcportal
