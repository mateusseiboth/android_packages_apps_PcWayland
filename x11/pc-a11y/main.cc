// pc-a11y: the container session's org.freedesktop.a11y.KeyboardMonitor (on org.freedesktop.a11y.Manager, the
// session bus), which a Linux screen reader (Orca) uses to see keys before the focused app. What it grabs goes to
// PcWayland over the bridge, service "a11y" (packages/apps/PcWayland/BRIDGE.md); the compositor takes those keys
// from the app and they come back here, as the interface's KeyEvent. D-Bus starts it when Orca asks for the name
// (the bundle's service file); it waits for the bus, and for Android whenever it is not there.
#include <poll.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <utility>

#include "bridge.h"
#include "json.h"

using pcnotify::Bridge;
using pcnotify::Fields;
using pcnotify::JsonObject;

namespace {

constexpr char kBusName[] = "org.freedesktop.a11y.Manager";
constexpr char kObjectPath[] = "/org/freedesktop/a11y/Manager";
constexpr char kInterface[] = "org.freedesktop.a11y.KeyboardMonitor";
constexpr char kService[] = "a11y";
constexpr int kBusWaitSeconds = 60;

// What the screen reader grabbed, and who it is (its unique name on the bus: its grabs end with it).
class Monitor {
public:
    explicit Monitor(sd_bus* bus) : bus_(bus), bridge_([this](const Fields& fields) { onBridgeMessage(fields); }) {}
    ~Monitor() {
        sd_bus_slot_unref(objectSlot_);
        sd_bus_slot_unref(ownerSlot_);
    }
    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;

    int start();
    void keepBridge() { bridge_.keepConnected(helloLine()); }
    int msUntilWork() const { return bridge_.msUntilRetry(); }
    int bridgeFd() const { return bridge_.fd(); }
    void onBridgeEvents(short revents) { bridge_.onEvents(revents); }

public:
    static int onGrabKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*);
    static int onUngrabKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*);
    static int onWatchKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*);
    static int onUnwatchKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*);
    static int onSetKeyGrabs(sd_bus_message* m, void* userdata, sd_bus_error*);
    static int onOwnerChanged(sd_bus_message* m, void* userdata, sd_bus_error*);

    static std::string helloLine() {
        return JsonObject().text("type", "hello").number("version", 1).raw("services", "[\"a11y\"]").line();
    }

    void take(sd_bus_message* caller) {
        const char* sender = sd_bus_message_get_sender(caller);
        owner_ = sender ? sender : "";
    }
    void clear();
    void sendGrabs();
    void onBridgeMessage(const Fields& fields);
    void emitKey(const Fields& fields);

    sd_bus* bus_;
    sd_bus_slot* objectSlot_ = nullptr;
    sd_bus_slot* ownerSlot_ = nullptr;
    Bridge bridge_;
    uint64_t readyConnection_ = 0;
    std::string owner_;
    bool isAllKeys_ = false;
    bool isWatching_ = false;
    std::set<uint32_t> modifiers_;
    std::set<std::pair<uint32_t, uint32_t>> keystrokes_;
};

uint64_t numberOf(const Fields& fields, const char* key) {
    auto value = fields.find(key);
    return value == fields.end() ? 0 : std::strtoull(value->second.c_str(), nullptr, 10);
}

// Told to Android whole each time: it keeps no state of its own about the monitor.
void Monitor::sendGrabs() {
    if (!bridge_.isConnected() || readyConnection_ != bridge_.connection()) return;
    std::string modifiers = "[";
    for (uint32_t keysym : modifiers_) modifiers += (modifiers.size() > 1 ? "," : "") + std::to_string(keysym);
    std::string keystrokes = "[";
    for (const auto& [keysym, mods] : keystrokes_) {
        keystrokes += (keystrokes.size() > 1 ? "," : "") + std::string("[") + std::to_string(keysym) + "," +
                      std::to_string(mods) + "]";
    }
    bridge_.send(JsonObject().text("type", "a11y.grabs").flag("all", isAllKeys_).flag("watch", isWatching_).raw("modifiers", modifiers + "]")
                     .raw("keystrokes", keystrokes + "]").line());
}

void Monitor::clear() {
    isAllKeys_ = false;
    isWatching_ = false;
    modifiers_.clear();
    keystrokes_.clear();
    owner_.clear();
    sendGrabs();
}

int Monitor::onGrabKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* self = static_cast<Monitor*>(userdata);
    self->take(m);
    self->isAllKeys_ = true;
    self->sendGrabs();
    return sd_bus_reply_method_return(m, nullptr);
}

// libatspi calls it when its device is made: every key is reported, none is taken.
int Monitor::onWatchKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* self = static_cast<Monitor*>(userdata);
    self->take(m);
    self->isWatching_ = true;
    self->sendGrabs();
    return sd_bus_reply_method_return(m, nullptr);
}

int Monitor::onUnwatchKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* self = static_cast<Monitor*>(userdata);
    self->isWatching_ = false;
    self->sendGrabs();
    return sd_bus_reply_method_return(m, nullptr);
}

int Monitor::onUngrabKeyboard(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* self = static_cast<Monitor*>(userdata);
    self->isAllKeys_ = false;
    self->sendGrabs();
    return sd_bus_reply_method_return(m, nullptr);
}

// aua(uu): the keysyms the screen reader uses as modifiers, then the (keysym, modifiers) it wants for itself.
int Monitor::onSetKeyGrabs(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* self = static_cast<Monitor*>(userdata);
    const void* raw = nullptr;
    size_t size = 0;
    int r = sd_bus_message_read_array(m, 'u', &raw, &size);
    if (r < 0) return r;
    std::set<uint32_t> modifiers;
    const uint32_t* keysyms = static_cast<const uint32_t*>(raw);
    for (size_t i = 0; i < size / sizeof(uint32_t); i++) modifiers.insert(keysyms[i]);
    r = sd_bus_message_enter_container(m, 'a', "(uu)");
    if (r < 0) return r;
    std::set<std::pair<uint32_t, uint32_t>> keystrokes;
    uint32_t keysym = 0;
    uint32_t mods = 0;
    while ((r = sd_bus_message_read(m, "(uu)", &keysym, &mods)) > 0) keystrokes.insert({keysym, mods});
    if (r < 0) return r;
    sd_bus_message_exit_container(m);
    self->take(m);
    self->modifiers_ = std::move(modifiers);
    self->keystrokes_ = std::move(keystrokes);
    self->sendGrabs();
    return sd_bus_reply_method_return(m, nullptr);
}

// The screen reader went away: its keys are the apps' again.
int Monitor::onOwnerChanged(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* self = static_cast<Monitor*>(userdata);
    const char* name = nullptr;
    const char* oldOwner = nullptr;
    const char* newOwner = nullptr;
    if (sd_bus_message_read(m, "sss", &name, &oldOwner, &newOwner) < 0) return 0;
    if (!self->owner_.empty() && self->owner_ == name && !*newOwner) self->clear();
    return 0;
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GrabKeyboard", "", "", Monitor::onGrabKeyboard, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("UngrabKeyboard", "", "", Monitor::onUngrabKeyboard, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("WatchKeyboard", "", "", Monitor::onWatchKeyboard, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("UnwatchKeyboard", "", "", Monitor::onUnwatchKeyboard, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SetKeyGrabs", "aua(uu)", "", Monitor::onSetKeyGrabs, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("KeyEvent", "buuuq", 0),
    SD_BUS_VTABLE_END,
};

// The object first, then the name: Orca calls as soon as the name is there. A pc-a11y that has it already
// (D-Bus activation and the session racing) keeps it.
int Monitor::start() {
    int r = sd_bus_add_object_vtable(bus_, &objectSlot_, kObjectPath, kInterface, kVtable, this);
    if (r < 0) return r;
    r = sd_bus_match_signal(bus_, &ownerSlot_, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                            "NameOwnerChanged", onOwnerChanged, this);
    if (r < 0) return r;
    return sd_bus_request_name(bus_, kBusName, 0);
}

void Monitor::onBridgeMessage(const Fields& fields) {
    auto type = fields.find("type");
    if (type == fields.end()) return;
    if (type->second == "a11y.key") return emitKey(fields);
    if (type->second != "hello") return;
    auto services = fields.find("services");
    if (services == fields.end() || services->second.find(std::string("\"") + kService + "\"") == std::string::npos) return;
    readyConnection_ = bridge_.connection();
    sendGrabs();  // what Android forgot with the last connection goes again
}

// A key the compositor took from the app (or any key, while watched): the screen reader hears it as the interface's KeyEvent.
void Monitor::emitKey(const Fields& fields) {
    auto released = fields.find("released");
    int isReleased = released != fields.end() && released->second == "true";
    if (owner_.empty()) return;
    // Unicast to the client that grabbed or watches, as Mutter does.
    sd_bus_message* signal = nullptr;
    if (sd_bus_message_new_signal(bus_, &signal, kObjectPath, kInterface, "KeyEvent") < 0) return;
    if (sd_bus_message_set_destination(signal, owner_.c_str()) >= 0 &&
        sd_bus_message_append(signal, "buuuq", isReleased, uint32_t(numberOf(fields, "state")),
                              uint32_t(numberOf(fields, "keysym")), uint32_t(numberOf(fields, "unichar")),
                              uint16_t(numberOf(fields, "keycode"))) >= 0) {
        sd_bus_send(bus_, signal, nullptr);
    }
    sd_bus_message_unref(signal);
}

sd_bus* openBus() {
    for (int i = 0; i < kBusWaitSeconds; i++) {
        sd_bus* bus = nullptr;
        if (sd_bus_open_user(&bus) >= 0) return bus;
        sleep(1);
    }
    return nullptr;
}

int sooner(int a, int b) { return a < 0 ? b : b < 0 || a < b ? a : b; }

int msUntilBusTimeout(sd_bus* bus) {
    uint64_t busTimeout = 0;
    if (sd_bus_get_timeout(bus, &busTimeout) < 0 || busTimeout == UINT64_MAX) return -1;
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = uint64_t(ts.tv_sec) * 1000000 + uint64_t(ts.tv_nsec) / 1000;
    return busTimeout > now ? int((busTimeout - now + 999) / 1000) : 0;
}

}  // namespace

int main() {
    sd_bus* bus = openBus();
    if (!bus) {
        std::fprintf(stderr, "pc-a11y: no session bus\n");
        return 1;
    }
    Monitor monitor(bus);
    int r = monitor.start();
    // Another pc-a11y serves the session already.
    if (r == -EEXIST || r == -EALREADY) return 0;
    if (r < 0) {
        std::fprintf(stderr, "pc-a11y: cannot serve %s (%s)\n", kBusName, std::strerror(-r));
        return 1;
    }
    for (;;) {
        for (int processed = 1; processed > 0;) {
            processed = sd_bus_process(bus, nullptr);
            if (processed < 0) {
                std::fprintf(stderr, "pc-a11y: session bus lost (%s)\n", std::strerror(-processed));
                return 1;
            }
        }
        monitor.keepBridge();
        pollfd fds[2] = {{sd_bus_get_fd(bus), short(sd_bus_get_events(bus)), 0}, {monitor.bridgeFd(), POLLIN, 0}};
        int timeoutMs = sooner(monitor.msUntilWork(), msUntilBusTimeout(bus));
        if (poll(fds, 2, timeoutMs) < 0 && errno != EINTR) break;
        if (fds[1].revents) monitor.onBridgeEvents(fds[1].revents);
    }
    sd_bus_flush_close_unref(bus);
    return 1;
}
