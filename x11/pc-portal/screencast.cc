// org.freedesktop.impl.portal.ScreenCast: the whole Android screen as a PipeWire video source (OBS's "Screen
// Capture (PipeWire)", browsers' screen sharing). Start asks Android ("portal.screencast_start"), which shows its
// consent dialog, mirrors display 0 and answers with its size and one end of a socketpair; pc-screencast (the
// bundle's producer) takes that end, publishes the frames as a Video/Source node and prints its id, which Start
// returns. The app reaches the node through xdg-desktop-portal's OpenPipeWireRemote. One monitor, no cursor
// metadata, nothing persisted: persist_mode and restore_data are ignored.
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.ScreenCast";
constexpr char kSessionInterface[] = "org.freedesktop.impl.portal.Session";
constexpr char kProducer[] = "/run/pc-x11/bin/pc-screencast";
// Where the producer finds its end of the socketpair (its only argument names it).
constexpr int kProducerSocketFd = 3;
constexpr char kNodePrefix[] = "node ";
constexpr uint32_t kVersion = 4;
constexpr uint32_t kSourceMonitor = 1;
constexpr uint32_t kCursorHidden = 1;

struct Cast {
    uint64_t id = 0;                  // the Start request's: Android's name for the cast
    sd_bus_message* call = nullptr;   // Start, until the producer gives its node
    pid_t pid = -1;
    int output = -1;                  // the producer's stdout
    std::string text;
    int32_t width = 0;
    int32_t height = 0;
};

struct ScreenCasts {
    Portal& portal;
    std::map<std::string, Cast> casts;  // by session handle; a session without a cast has an empty one
};

ScreenCasts& castsOf(void* userdata) { return *static_cast<ScreenCasts*>(userdata); }

int replySession(sd_bus_message* call, const char* session) {
    return Portal::replyNow(call, kResponseOk, [session](sd_bus_message* reply, const Fields&) {
        return appendEntry(reply, "session_id", "s", session);
    });
}

// streams: a(ua{sv}), the one monitor at the origin.
int appendStreams(sd_bus_message* reply, uint32_t node, int32_t width, int32_t height) {
    int r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r >= 0) r = sd_bus_message_append(reply, "s", "streams");
    if (r >= 0) r = sd_bus_message_open_container(reply, 'v', "a(ua{sv})");
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "(ua{sv})");
    if (r >= 0) r = sd_bus_message_open_container(reply, 'r', "ua{sv}");
    if (r >= 0) r = sd_bus_message_append(reply, "u", node);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r >= 0) r = appendEntry(reply, "source_type", "u", kSourceMonitor);
    if (r >= 0) r = appendEntry(reply, "size", "(ii)", width, height);
    if (r >= 0) r = appendEntry(reply, "position", "(ii)", 0, 0);
    for (int i = 0; i < 5 && r >= 0; i++) r = sd_bus_message_close_container(reply);
    return r;
}

// The producer gets the socket as fd 3 and writes its node id on the pipe; nothing else of pc-portal.
pid_t spawnProducer(int socket, int* output) {
    int pipeFds[2];
    if (pipe2(pipeFds, O_CLOEXEC) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGCHLD, SIG_DFL);
        int moved = fcntl(socket, F_DUPFD, 10);
        if (moved < 0 || dup2(pipeFds[1], STDOUT_FILENO) < 0 || dup2(moved, kProducerSocketFd) < 0) _exit(127);
        char fdText[16];
        std::snprintf(fdText, sizeof fdText, "%d", kProducerSocketFd);
        execl(kProducer, kProducer, fdText, static_cast<char*>(nullptr));
        _exit(127);
    }
    close(pipeFds[1]);
    if (pid < 0) {
        close(pipeFds[0]);
        return -1;
    }
    *output = pipeFds[0];
    return pid;
}

// The cast is over (the session closed, Android stopped it, or the producer failed): everything it held goes.
// Start, when it still waits, gets `response`.
void endCast(ScreenCasts& casts, const std::string& session, uint32_t response) {
    auto found = casts.casts.find(session);
    if (found == casts.casts.end()) return;
    Cast cast = std::move(found->second);
    casts.casts.erase(found);
    if (cast.call) Portal::replyNow(cast.call, response);
    sd_bus_message_unref(cast.call);
    if (cast.pid > 0) kill(cast.pid, SIGTERM);
    if (cast.output >= 0) {
        casts.portal.unwatch(cast.output);
        close(cast.output);
    }
    if (cast.id) {
        casts.portal.tell(JsonObject().text("type", "portal.screencast_stop").number("id", int64_t(cast.id)).line());
    }
}

// The producer ended by itself (Android's Stop closes the socket): the app learns that the session closed.
// Its pid is not signalled: the kernel reaped it (SIGCHLD is ignored) and may have given the number to another.
void onProducerGone(ScreenCasts& casts, const std::string& session) {
    auto found = casts.casts.find(session);
    if (found == casts.casts.end()) return;
    bool isStarted = !found->second.call;
    found->second.pid = -1;
    endCast(casts, session, kResponseFailed);
    if (isStarted) sd_bus_emit_signal(casts.portal.bus(), session.c_str(), kSessionInterface, "Closed", nullptr);
    casts.portal.closeHandle(session);
}

// "node <id>" answers Start: the app connects to that node.
void readNode(ScreenCasts& casts, const std::string& session, Cast& cast) {
    size_t end = cast.text.find('\n');
    if (end == std::string::npos || !cast.call) return;
    std::string line = cast.text.substr(0, end);
    cast.text.erase(0, end + 1);
    if (line.rfind(kNodePrefix, 0) != 0) return readNode(casts, session, cast);
    uint32_t node = uint32_t(std::strtoul(line.c_str() + std::strlen(kNodePrefix), nullptr, 10));
    int32_t width = cast.width, height = cast.height;
    Portal::replyNow(cast.call, kResponseOk, [node, width, height](sd_bus_message* reply, const Fields&) {
        return appendStreams(reply, node, width, height);
    });
    sd_bus_message_unref(cast.call);
    cast.call = nullptr;
}

void onProducerOutput(ScreenCasts& casts, const std::string& session, short revents) {
    auto found = casts.casts.find(session);
    if (found == casts.casts.end()) return;
    Cast& cast = found->second;
    char buffer[256];
    ssize_t n = (revents & POLLIN) ? read(cast.output, buffer, sizeof buffer) : 0;
    if (n < 0 && errno == EINTR) return;
    if (n <= 0) return onProducerGone(casts, session);
    cast.text.append(buffer, size_t(n));
    readNode(casts, session, cast);
}

// Android's answer: its size and the socket, for a producer of our own. A cast Android started without a socket
// we can use ends at once (closing the socket ends it on Android's side too).
void onStarted(ScreenCasts& casts, const std::string& session, sd_bus_message* call, uint32_t response,
               const Fields& answer) {
    int socket = casts.portal.takeAnswerFd(0);
    auto found = casts.casts.find(session);
    if (found == casts.casts.end() || response != kResponseOk || socket < 0) {
        if (socket >= 0) close(socket);
        Portal::replyNow(call, response == kResponseOk ? kResponseFailed : response);
        return endCast(casts, session, kResponseFailed);
    }
    Cast& cast = found->second;
    cast.width = int32_t(std::strtol(textOf(answer, "width").c_str(), nullptr, 10));
    cast.height = int32_t(std::strtol(textOf(answer, "height").c_str(), nullptr, 10));
    cast.pid = spawnProducer(socket, &cast.output);
    int error = errno;
    close(socket);
    if (cast.pid < 0) {
        std::fprintf(stderr, "pc-portal: cannot start %s (%s)\n", kProducer, std::strerror(error));
        Portal::replyNow(call, kResponseFailed);
        return endCast(casts, session, kResponseFailed);
    }
    cast.call = sd_bus_message_ref(call);
    casts.portal.watch(cast.output, [&casts, session](short revents) { onProducerOutput(casts, session, revents); });
}

int onCreateSession(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& casts = castsOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr;
    int r = sd_bus_message_read(m, "oos", &handle, &session, &appId);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    casts.casts[session] = Cast{};
    std::string path = session;
    casts.portal.exportRequest(session, [&casts, path] { endCast(casts, path, kResponseCancelled); }, kSessionInterface);
    return replySession(m, session);
}

// Only the monitor is offered (AvailableSourceTypes), so there is nothing to choose: Start shows the dialog.
int onSelectSources(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& casts = castsOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr;
    int r = sd_bus_message_read(m, "oos", &handle, &session, &appId);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    return Portal::replyNow(m, casts.casts.count(session) ? kResponseOk : kResponseFailed);
}

int onStart(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& casts = castsOf(userdata);
    const char *handle = nullptr, *session = nullptr, *appId = nullptr, *parent = nullptr;
    int r = sd_bus_message_read(m, "ooss", &handle, &session, &appId, &parent);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    auto found = casts.casts.find(session);
    if (found == casts.casts.end() || found->second.id) return Portal::replyNow(m, kResponseFailed);
    uint64_t id = casts.portal.nextId();
    found->second.id = id;
    JsonObject line;
    line.text("type", "portal.screencast_start").number("id", int64_t(id)).text("app_id", appId).number("display", 0);
    std::string path = session;
    return casts.portal.askThen(m, handle, id, line, [&casts, path](sd_bus_message* call, uint32_t response,
                                                                     const Fields& answer) {
        onStarted(casts, path, call, response, answer);
    });
}

int onSourceTypes(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kSourceMonitor);
}

int onCursorModes(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kCursorHidden);
}

int onVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kVersion);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("CreateSession", "oosa{sv}", "ua{sv}", onCreateSession, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SelectSources", "oosa{sv}", "ua{sv}", onSelectSources, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Start", "oossa{sv}", "ua{sv}", onStart, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("AvailableSourceTypes", "u", onSourceTypes, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AvailableCursorModes", "u", onCursorModes, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("version", "u", onVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END,
};

}  // namespace

// Android forgets its casts with the connection (its socketpairs close, so the producers end by themselves).
int addScreenCast(Portal& portal) {
    static ScreenCasts casts{portal, {}};
    return portal.addInterface(kInterface, kVtable, &casts);
}

}  // namespace pcportal
