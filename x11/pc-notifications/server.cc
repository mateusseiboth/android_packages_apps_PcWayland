// The server's D-Bus side and the notifications' lifetime; Android shows them (bridge messages in
// packages/apps/PcWayland/BRIDGE.md, "notifications").
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <functional>

#include "notifications.h"
#include "sealed_fd.h"

namespace pcnotify {
namespace {

constexpr char kPath[] = "/org/freedesktop/Notifications";
constexpr char kInterface[] = "org.freedesktop.Notifications";
constexpr char kService[] = "notifications";

// body-markup: Android draws b, i, u and a; img is dropped there. No body-hyperlinks: the links in a
// notification cannot be clicked.
const char* const kCapabilities[] = {"actions", "body", "body-markup", "icon-static", "persistence", nullptr};

int onNotify(sd_bus_message* m, void* userdata, sd_bus_error*) {
    Notification n;
    uint32_t replacesId = 0;
    const char *appName = nullptr, *appIcon = nullptr, *summary = nullptr, *body = nullptr;
    int r = sd_bus_message_read(m, "susss", &appName, &replacesId, &appIcon, &summary, &body);
    if (r < 0) return r;
    n.appName = clipped(appName ? appName : "", kMaxTextBytes);
    n.appIcon = clipped(appIcon ? appIcon : "", kMaxTextBytes);
    n.summary = clipped(summary ? summary : "", kMaxSummaryBytes);
    n.body = clipped(body ? body : "", kMaxBodyBytes);
    if ((r = readActions(m, n.actions)) < 0 || (r = readHints(m, n)) < 0) return r;
    if ((r = sd_bus_message_read(m, "i", &n.expireMs)) < 0) return r;
    uint32_t id = static_cast<Server*>(userdata)->notify(std::move(n), replacesId);
    return sd_bus_reply_method_return(m, "u", id);
}

// The spec has no error for an id that is gone: the reply is the same.
int onCloseNotification(sd_bus_message* m, void* userdata, sd_bus_error*) {
    uint32_t id = 0;
    int r = sd_bus_message_read(m, "u", &id);
    if (r < 0) return r;
    static_cast<Server*>(userdata)->close(id, kClosedByCall);
    return sd_bus_reply_method_return(m, "");
}

int onGetCapabilities(sd_bus_message* m, void*, sd_bus_error*) {
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_append_strv(reply, const_cast<char**>(kCapabilities));
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int onGetServerInformation(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "ssss", "pc-notifications", "LineageOS for PCs", "1.0", "1.2");
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", onNotify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", onCloseNotification, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", onGetCapabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", onGetServerInformation, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_SIGNAL("ActivationToken", "us", 0),
    SD_BUS_VTABLE_END,
};

std::string helloLine() {
    return JsonObject().text("type", "hello").number("version", 1).raw("services", "[\"notifications\"]").line();
}

uint32_t idOf(const Fields& fields) {
    auto id = fields.find("id");
    return id == fields.end() ? 0 : uint32_t(std::strtoul(id->second.c_str(), nullptr, 10));
}

std::string textOf(const Fields& fields, const char* key) {
    auto value = fields.find(key);
    return value == fields.end() ? std::string() : value->second;
}

std::string actionsJsonOf(const Notification& n) {
    std::string json = "[";
    for (const Action& action : n.actions) {
        if (action.key == kDefaultAction) continue;
        if (json.size() > 1) json += ',';
        json += JsonObject().text("key", action.key).text("label", action.label).object();
    }
    return json + "]";
}

// A picture goes as a memfd; the line names its place among the line's fds.
void addPicture(JsonObject& line, const char* key, const Icon& icon, std::vector<int>& fds) {
    const char* format = formatNameOf(icon);
    if (!format || icon.bytes.empty()) return;
    int fd = pctray::sealedFdOf("pc-notifications", icon.bytes);
    if (fd < 0) return;
    JsonObject picture;
    picture.text("format", format).number("fd", int64_t(fds.size()));
    if (icon.format == pctray::kIconArgb32) picture.number("width", icon.width).number("height", icon.height);
    line.raw(key, picture.object());
    fds.push_back(fd);
}

// Critical ones stay (the spec); a transient one without a timeout of its own goes away by itself.
uint64_t expiryOf(const Notification& n) {
    if (n.urgency == kUrgencyCritical || n.expireMs == 0) return 0;
    if (n.expireMs > 0) return nowMs() + uint64_t(n.expireMs);
    return n.isTransient ? nowMs() + kTransientMs : 0;
}

}  // namespace

Server::Server(sd_bus* bus) : bus_(bus), bridge_([this](const Fields& fields) { onBridgeMessage(fields); }) {}

Server::~Server() { sd_bus_slot_unref(slot_); }

// Queued behind a server that runs already (a distro's daemon that D-Bus started first), taking over when
// it allows it or once it ends.
int Server::start() {
    int r = sd_bus_add_object_vtable(bus_, &slot_, kPath, kInterface, kVtable, this);
    if (r < 0) return r;
    return sd_bus_request_name(bus_, kInterface, SD_BUS_NAME_REPLACE_EXISTING | SD_BUS_NAME_QUEUE);
}

uint32_t Server::nextId() {
    do lastId_++;
    while (lastId_ == 0 || notifications_.count(lastId_));
    return lastId_;
}

void Server::dropOldest() {
    auto oldest = std::min_element(notifications_.begin(), notifications_.end(),
                                   [](const auto& a, const auto& b) { return a.second.order < b.second.order; });
    if (oldest != notifications_.end()) close(oldest->first, kClosedExpired);
}

// The spec: a replaces_id that is not 0 is the id of the result, whether or not it is still shown.
uint32_t Server::notify(Notification n, uint32_t replacesId) {
    n.id = replacesId ? replacesId : nextId();
    if (!notifications_.count(n.id) && notifications_.size() >= kMaxNotifications) dropOldest();
    n.expiresAtMs = expiryOf(n);
    n.order = ++lastOrder_;
    uint32_t id = n.id;
    notifications_[id] = std::move(n);
    show(notifications_[id], false);
    return id;
}

bool Server::close(uint32_t id, uint32_t reason) {
    if (!notifications_.erase(id)) return false;
    sd_bus_emit_signal(bus_, kPath, kInterface, "NotificationClosed", "uu", id, reason);
    hide(id);
    return true;
}

bool Server::isBridgeReady() const { return bridge_.isConnected() && readyConnection_ == bridge_.connection(); }

void Server::show(const Notification& n, bool isReplay) {
    if (!isBridgeReady()) return;
    std::vector<int> fds;
    JsonObject line;
    line.text("type", "notifications.notify").number("id", n.id);
    line.text("app_name", n.appName).text("desktop_entry", n.desktopEntry);
    line.text("summary", n.summary).text("body", n.body);
    line.raw("actions", actionsJsonOf(n)).flag("default", n.hasAction(kDefaultAction));
    line.number("urgency", n.urgency).text("category", n.category);
    line.flag("transient", n.isTransient).flag("resident", n.isResident);
    line.flag("silent", n.isSilent || n.urgency == kUrgencyLow).flag("replay", isReplay);
    line.number("progress", n.progress);
    addPicture(line, "icon", iconOf(n.appIcon), fds);
    addPicture(line, "image", imageOf(n), fds);
    line.number("fds", int64_t(fds.size()));
    bridge_.send(line.line(), fds);
    for (int fd : fds) ::close(fd);
}

void Server::hide(uint32_t id) {
    if (isBridgeReady()) bridge_.send(JsonObject().text("type", "notifications.close").number("id", id).line());
}

void Server::onBridgeMessage(const Fields& fields) {
    static const std::map<std::string, void (Server::*)(const Fields&)> kHandlers = {
        {"hello", &Server::onHello},
        {"notifications.action", &Server::onAction},
        {"notifications.closed", &Server::onDismissed},
    };
    auto handler = kHandlers.find(textOf(fields, "type"));
    if (handler != kHandlers.end()) (this->*handler->second)(fields);
}

// Android takes our notifications from here on: it cleared what a previous connection showed, so every
// one still open goes again, oldest first and without a sound.
void Server::onHello(const Fields& fields) {
    if (textOf(fields, "services").find(std::string("\"") + kService + "\"") == std::string::npos) return;
    readyConnection_ = bridge_.connection();
    std::vector<const Notification*> open;
    for (const auto& [id, n] : notifications_) open.push_back(&n);
    std::sort(open.begin(), open.end(), [](const Notification* a, const Notification* b) { return a->order < b->order; });
    for (const Notification* n : open) show(*n, true);
}

// A click (key "default") or a button. The token, when Android made one, lets the app raise its window
// (xdg-activation); a notification that is not resident then goes away.
void Server::onAction(const Fields& fields) {
    uint32_t id = idOf(fields);
    auto found = notifications_.find(id);
    if (found == notifications_.end()) return;
    std::string key = textOf(fields, "key");
    std::string token = textOf(fields, "token");
    bool isResident = found->second.isResident;
    if (found->second.hasAction(key)) {
        if (!token.empty()) sd_bus_emit_signal(bus_, kPath, kInterface, "ActivationToken", "us", id, token.c_str());
        sd_bus_emit_signal(bus_, kPath, kInterface, "ActionInvoked", "us", id, key.c_str());
    }
    if (!isResident) close(id, kClosedDismissed);
}

void Server::onDismissed(const Fields& fields) { close(idOf(fields), kClosedDismissed); }

void Server::keepBridge() { bridge_.keepConnected(helloLine()); }

void Server::expire() {
    uint64_t now = nowMs();
    std::vector<uint32_t> due;
    for (const auto& [id, n] : notifications_)
        if (n.expiresAtMs && n.expiresAtMs <= now) due.push_back(id);
    for (uint32_t id : due) close(id, kClosedExpired);
}

int Server::msUntilWork() const {
    uint64_t now = nowMs();
    int64_t wait = bridge_.msUntilRetry();
    for (const auto& [id, n] : notifications_) {
        if (!n.expiresAtMs) continue;
        int64_t left = n.expiresAtMs > now ? int64_t(n.expiresAtMs - now) : 0;
        wait = wait < 0 || left < wait ? left : wait;
    }
    return int(std::min<int64_t>(wait, 24 * 3600 * 1000));
}

}  // namespace pcnotify
