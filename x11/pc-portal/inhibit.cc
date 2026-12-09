// org.freedesktop.impl.portal.Inhibit: an app that blocks idle keeps Android's screen on, one that blocks
// suspend keeps the device awake (wake locks, "portal.inhibit"), until it closes the request. Logout and
// user switch have nothing to block here. The monitor reports a running session that never ends.
#include <map>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Inhibit";
constexpr char kSessionInterface[] = "org.freedesktop.impl.portal.Session";
constexpr uint32_t kInhibitSuspend = 4;
constexpr uint32_t kInhibitIdle = 8;
constexpr uint32_t kSessionRunning = 1;

struct Inhibitions {
    Portal& portal;
    std::map<uint64_t, std::string> lines;  // what Android holds, sent again after a reconnection
};

Inhibitions& inhibitionsOf(void* userdata) { return *static_cast<Inhibitions*>(userdata); }

int onInhibit(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& inhibitions = inhibitionsOf(userdata);
    const char *handle = nullptr, *appId = nullptr, *window = nullptr, *reason = "";
    uint32_t flags = 0;
    int r = sd_bus_message_read(m, "ossu", &handle, &appId, &window, &flags);
    if (r >= 0) r = readOptions(m, {{"reason", [&](sd_bus_message* v) { return readVariant(v, 's', &reason); }}});
    if (r < 0) return r;
    bool isIdle = flags & kInhibitIdle, isSuspend = flags & kInhibitSuspend;
    uint64_t id = inhibitions.portal.nextId();
    if (isIdle || isSuspend) {
        JsonObject line;
        line.text("type", "portal.inhibit").number("id", int64_t(id)).flag("idle", isIdle).flag("suspend", isSuspend);
        line.text("app_id", appId).text("reason", reason);
        inhibitions.lines[id] = line.line();
        inhibitions.portal.tell(inhibitions.lines[id]);
    }
    inhibitions.portal.exportRequest(handle, [&inhibitions, id] {
        if (!inhibitions.lines.erase(id)) return;
        inhibitions.portal.tell(JsonObject().text("type", "portal.uninhibit").number("id", int64_t(id)).line());
    });
    return sd_bus_reply_method_return(m, "");
}

void emitRunning(sd_bus* bus, const char* session) {
    sd_bus_message* signal = nullptr;
    int r = sd_bus_message_new_signal(bus, &signal, kObjectPath, kInterface, "StateChanged");
    if (r >= 0) r = sd_bus_message_append(signal, "o", session);
    if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "{sv}");
    if (r >= 0) r = appendEntry(signal, "screensaver-active", "b", 0);
    if (r >= 0) r = appendEntry(signal, "session-state", "u", kSessionRunning);
    if (r >= 0) r = sd_bus_message_close_container(signal);
    if (r >= 0) sd_bus_send(nullptr, signal, nullptr);
    sd_bus_message_unref(signal);
}

int onCreateMonitor(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& inhibitions = inhibitionsOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr, *window = nullptr;
    int r = sd_bus_message_read(m, "ooss", &handle, &session, &appId, &window);
    if (r < 0) return r;
    inhibitions.portal.exportRequest(session, [] {}, kSessionInterface);
    if ((r = sd_bus_reply_method_return(m, "u", kResponseOk)) < 0) return r;
    emitRunning(inhibitions.portal.bus(), session);
    return r;
}

int onQueryEndResponse(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, ""); }

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Inhibit", "ossua{sv}", "", onInhibit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CreateMonitor", "ooss", "u", onCreateMonitor, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("QueryEndResponse", "o", "", onQueryEndResponse, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("StateChanged", "oa{sv}", 0),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addInhibit(Portal& portal) {
    static Inhibitions inhibitions{portal, {}};
    portal.onAndroidReady([] {
        for (const auto& [id, line] : inhibitions.lines) inhibitions.portal.tell(line);
    });
    return portal.addInterface(kInterface, kVtable, &inhibitions);
}

}  // namespace pcportal
