// pc-notifications: the container session's notification server (org.freedesktop.Notifications, Desktop
// Notifications 1.2 on the session bus). It keeps each notification (its id, actions and expiry) and shows
// it in Android through PcWayland's bridge, where each Linux app has its own channel; clicks, buttons and
// dismissals come back as the spec's signals. pc-containerd starts it with the session (piece
// "notifications").
#pragma once

#include <systemd/sd-bus.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "bridge.h"
#include "compositor.h"

namespace pcnotify {

using pctray::Icon;

// The spec's reasons in NotificationClosed.
constexpr uint32_t kClosedExpired = 1;
constexpr uint32_t kClosedDismissed = 2;
constexpr uint32_t kClosedByCall = 3;

constexpr uint8_t kUrgencyLow = 0;
constexpr uint8_t kUrgencyNormal = 1;
constexpr uint8_t kUrgencyCritical = 2;

constexpr char kDefaultAction[] = "default";

// Caps, so one app cannot make the server or a bridge line grow without end.
constexpr size_t kMaxNotifications = 128;
constexpr size_t kMaxActions = 8;
constexpr size_t kMaxSummaryBytes = 1024;
constexpr size_t kMaxBodyBytes = 16 * 1024;
constexpr size_t kMaxTextBytes = 256;  // app names, action labels, hints
constexpr int32_t kMaxImageSide = 256;
// A transient notification without a timeout of its own goes away after this.
constexpr int32_t kTransientMs = 8000;

struct Action {
    std::string key;
    std::string label;
};

struct Notification {
    uint32_t id = 0;
    std::string appName;
    std::string appIcon;  // a theme name, a path or a file:// URI
    std::string summary;
    std::string body;     // the spec's markup (b, i, u, a, img)
    std::vector<Action> actions;
    std::string desktopEntry;
    std::string category;
    std::string imagePath;  // image-path: a theme name, a path or a file:// URI
    Icon image;             // image-data, as ARGB32
    uint8_t urgency = kUrgencyNormal;
    bool isTransient = false;
    bool isResident = false;
    bool isSilent = false;
    int32_t progress = -1;  // the "value" hint, 0 to 100
    int32_t expireMs = -1;
    uint64_t expiresAtMs = 0;  // 0: until it is closed
    uint64_t order = 0;        // the oldest goes first when there are too many

    bool hasAction(const std::string& key) const;
};

// Reads Notify's actions and hints (hints.cc).
int readActions(sd_bus_message* m, std::vector<Action>& out);
int readHints(sd_bus_message* m, Notification& n);
std::string clipped(std::string text, size_t maxBytes);

// The pictures that travel with a notification (pictures.cc): the app's icon and the image.
Icon iconOf(const std::string& nameOrUri);
Icon imageOf(const Notification& n);
const char* formatNameOf(const Icon& icon);

class Server {
public:
    explicit Server(sd_bus* bus);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    int start();  // < 0 when the object cannot be served
    uint32_t notify(Notification n, uint32_t replacesId);
    bool close(uint32_t id, uint32_t reason);

    // The main loop's share: the bridge, the expiries, and how long poll may wait for them (-1: forever).
    void keepBridge();
    void expire();
    int msUntilWork() const;
    int bridgeFd() const { return bridge_.fd(); }
    void onBridgeEvents(short revents) { bridge_.onEvents(revents); }

private:
    void onBridgeMessage(const Fields& fields);
    void onHello(const Fields& fields);
    void onAction(const Fields& fields);
    void onDismissed(const Fields& fields);
    bool isBridgeReady() const;
    void show(const Notification& n, bool isReplay);
    void hide(uint32_t id);
    uint32_t nextId();
    void dropOldest();

    sd_bus* bus_;
    sd_bus_slot* slot_ = nullptr;
    Bridge bridge_;
    uint64_t readyConnection_ = 0;  // the bridge connection Android said hello on
    std::map<uint32_t, Notification> notifications_;
    uint32_t lastId_ = 0;
    uint64_t lastOrder_ = 0;
};

}  // namespace pcnotify
