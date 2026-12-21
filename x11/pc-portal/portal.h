// pc-portal: the container session's xdg-desktop-portal backend (org.freedesktop.impl.portal.desktop.capivaos
// on the session bus), chosen by the distro's xdg-desktop-portal through the bundle's capivaos.portal and
// capivaos-portals.conf (XDG_DESKTOP_PORTAL_DIR). What needs Android (the document picker, screenshots,
// screen casts, printing, keeping the screen on, global shortcuts, typing for an app, its look) goes over PcWayland's bridge, service "portal"
// (packages/apps/PcWayland/BRIDGE.md); notifications go to pc-notifications, links to xdg-open.
// pc-containerd starts it with the session (piece "portal").
#pragma once

#include <systemd/sd-bus.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "bridge.h"
#include "json.h"
#include "values.h"

namespace pcportal {

using pcnotify::Bridge;
using pcnotify::Fields;
using pcnotify::JsonObject;

constexpr char kBusName[] = "org.freedesktop.impl.portal.desktop.capivaos";
constexpr char kObjectPath[] = "/org/freedesktop/portal/desktop";
constexpr char kService[] = "portal";

// The portal spec's responses.
constexpr uint32_t kResponseOk = 0;
constexpr uint32_t kResponseCancelled = 1;
constexpr uint32_t kResponseFailed = 2;

// Writes a request's results (the reply's a{sv} entries) from Android's answer.
using ResultsWriter = std::function<int(sd_bus_message* reply, const Fields& answer)>;
// Takes Android's answer to `call` and replies to it, then or later (sd_bus_message_ref to keep it).
using AnswerHandler = std::function<void(sd_bus_message* call, uint32_t response, const Fields& answer)>;
using AndroidHandler = std::function<void(const Fields& fields)>;
using FdHandler = std::function<void(short revents)>;

std::string textOf(const Fields& fields, const char* key);

class Portal {
public:
    explicit Portal(sd_bus* bus);
    ~Portal();
    Portal(const Portal&) = delete;
    Portal& operator=(const Portal&) = delete;

    int start();  // < 0 when the name cannot be had
    sd_bus* bus() const { return bus_; }

    // The interfaces' share (one file each).
    int addInterface(const char* interface, const sd_bus_vtable* vtable, void* userdata);
    void onAndroid(const std::string& type, AndroidHandler handler) { handlers_[type] = std::move(handler); }
    // Run on every new hello: what Android forgot with the last connection goes again.
    void onAndroidReady(std::function<void()> handler) { readyHandlers_.push_back(std::move(handler)); }
    bool isAndroidReady() const;
    uint64_t nextId() { return ++lastId_; }

    // Sends `line` (with `fd`, when there is one) and answers `call` with (u response, a{sv} results)
    // once Android does: at once, response 2, when Android is not there. The request's `handle` serves
    // org.freedesktop.impl.portal.Request meanwhile; its Close answers 1.
    int ask(sd_bus_message* call, const char* handle, uint64_t id, const JsonObject& line, ResultsWriter writer,
            int fd = -1);
    // The same, with Android's answer handed to `then` instead of replying with it at once.
    int askThen(sd_bus_message* call, const char* handle, uint64_t id, const JsonObject& line, AnswerHandler then);
    // While an AnswerHandler runs: the answer's file `index`, now the caller's; -1 when there is none.
    int takeAnswerFd(size_t index) { return bridge_.takeLineFd(index); }
    // A line Android needs no answer to; false when it is not there.
    bool tell(const std::string& line);
    // Serves org.freedesktop.impl.portal.Request (or another interface whose only method is Close, as
    // Session) at `handle` until its Close, which runs `onClose`.
    int exportRequest(const char* handle, std::function<void()> onClose,
                      const char* interface = "org.freedesktop.impl.portal.Request");
    // Runs the handle's onClose once (as its Close would) and drops the object in tidy().
    void closeHandle(const std::string& handle);
    // More fds for the main loop's poll, each with what to do on its events.
    void watch(int fd, FdHandler handler) { watched_[fd] = std::move(handler); }
    void unwatch(int fd) { watched_.erase(fd); }
    static int replyNow(sd_bus_message* call, uint32_t response, const ResultsWriter& writer = nullptr,
                        const Fields& answer = {});

    // The main loop's share.
    void keepBridge();
    void tidy();
    int msUntilWork() const { return bridge_.msUntilRetry(); }
    int bridgeFd() const { return bridge_.fd(); }
    void onBridgeEvents(short revents) { bridge_.onEvents(revents); }
    std::vector<int> watchedFds() const;
    void onWatchedEvents(int fd, short revents);

private:
    struct Pending {
        sd_bus_message* call;
        std::string handle;
        ResultsWriter writer;
        uint64_t connection;
        AnswerHandler then;
    };
    struct Handle {
        sd_bus_slot* slot = nullptr;
        std::function<void()> onClose;
        bool isClosed = false;
    };

    static int onRequestClose(sd_bus_message* m, void* userdata, sd_bus_error* error);
    void onBridgeMessage(const Fields& fields);
    void onHello(const Fields& fields);
    void onResponse(const Fields& fields);
    void finish(uint64_t id, uint32_t response, const Fields& answer);
    void failStale();
    int send(sd_bus_message* call, const char* handle, uint64_t id, const JsonObject& line, Pending pending,
             const std::vector<int>& fds);

    sd_bus* bus_;
    std::vector<sd_bus_slot*> slots_;
    Bridge bridge_;
    uint64_t readyConnection_ = 0;
    uint64_t lastId_ = 0;
    std::map<std::string, AndroidHandler> handlers_;
    std::vector<std::function<void()>> readyHandlers_;
    std::map<uint64_t, Pending> pending_;
    std::map<std::string, Handle> handles_;
    std::map<int, FdHandler> watched_;
};

// Each interface of the backend; the order is the portal file's.
int addAccess(Portal& portal);
int addAppChooser(Portal& portal);
int addBackground(Portal& portal);
int addFileChooser(Portal& portal);
int addGlobalShortcuts(Portal& portal);
int addInhibit(Portal& portal);
int addNotification(Portal& portal);
int addPrint(Portal& portal);
int addRemoteDesktop(Portal& portal);
int addScreenCast(Portal& portal);
int addScreenshot(Portal& portal);
int addSettings(Portal& portal);

// a{sv} options: each key with a reader runs it (the message at the value's variant); the others are skipped.
using OptionReaders = std::map<std::string, std::function<int(sd_bus_message* m)>>;
int readOptions(sd_bus_message* m, const OptionReaders& readers);
// One variant of `type` holding a basic value.
int readVariant(sd_bus_message* m, char type, void* out);
int readStringArrayVariant(sd_bus_message* m, std::vector<std::string>& out);
// {sv} entries of the results.
int appendEntry(sd_bus_message* reply, const char* key, const char* type, ...);
int appendStringsEntry(sd_bus_message* reply, const char* key, const std::vector<std::string>& values);

}  // namespace pcportal
