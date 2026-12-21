// The backend's object, its requests and the bridge to Android (BRIDGE.md, service "portal").
#include "portal.h"

#include <cstdlib>

namespace pcportal {
namespace {

std::string helloLine() {
    return JsonObject().text("type", "hello").number("version", 1).raw("services", "[\"portal\"]").line();
}

}  // namespace

std::string textOf(const Fields& fields, const char* key) {
    auto value = fields.find(key);
    return value == fields.end() ? std::string() : value->second;
}

Portal::Portal(sd_bus* bus) : bus_(bus), bridge_([this](const Fields& fields) { onBridgeMessage(fields); }) {}

Portal::~Portal() {
    for (auto& [id, pending] : pending_) sd_bus_message_unref(pending.call);
    for (auto& [path, handle] : handles_) sd_bus_slot_unref(handle.slot);
    for (sd_bus_slot* slot : slots_) sd_bus_slot_unref(slot);
}

// The object first, then the name: xdg-desktop-portal calls as soon as the name is there. Another
// pc-portal that has it already (D-Bus activation and the session racing) keeps it.
int Portal::start() {
    using Adder = int (*)(Portal&);
    static const Adder kInterfaces[] = {addAccess,     addAppChooser,   addBackground,    addFileChooser,
                                        addGlobalShortcuts, addInhibit, addNotification, addPrint,
                                        addRemoteDesktop, addScreenCast, addScreenshot,  addSettings};
    for (Adder add : kInterfaces) {
        int r = add(*this);
        if (r < 0) return r;
    }
    return sd_bus_request_name(bus_, kBusName, 0);
}

int Portal::addInterface(const char* interface, const sd_bus_vtable* vtable, void* userdata) {
    sd_bus_slot* slot = nullptr;
    int r = sd_bus_add_object_vtable(bus_, &slot, kObjectPath, interface, vtable, userdata);
    if (r >= 0) slots_.push_back(slot);
    return r;
}

bool Portal::isAndroidReady() const { return bridge_.isConnected() && readyConnection_ == bridge_.connection(); }

bool Portal::tell(const std::string& line) { return isAndroidReady() && bridge_.send(line); }

int Portal::replyNow(sd_bus_message* call, uint32_t response, const ResultsWriter& writer, const Fields& answer) {
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(call, &reply);
    if (r >= 0) r = sd_bus_message_append(reply, "u", response);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r >= 0 && writer && response == kResponseOk) r = writer(reply, answer);
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int Portal::ask(sd_bus_message* call, const char* handle, uint64_t id, const JsonObject& line, ResultsWriter writer,
                int fd) {
    std::vector<int> fds;
    if (fd >= 0) fds.push_back(fd);
    return send(call, handle, id, line, {nullptr, handle, std::move(writer), 0, nullptr}, fds);
}

int Portal::askThen(sd_bus_message* call, const char* handle, uint64_t id, const JsonObject& line,
                    AnswerHandler then) {
    return send(call, handle, id, line, {nullptr, handle, nullptr, 0, std::move(then)}, {});
}

int Portal::send(sd_bus_message* call, const char* handle, uint64_t id, const JsonObject& line, Pending pending,
                 const std::vector<int>& fds) {
    if (!isAndroidReady() || !bridge_.send(line.line(), fds)) return replyNow(call, kResponseFailed);
    pending.call = sd_bus_message_ref(call);
    pending.connection = bridge_.connection();
    pending_[id] = std::move(pending);
    // A request object that cannot be served only loses Close: the answer still comes.
    exportRequest(handle, [this, id] { finish(id, kResponseCancelled, {}); });
    return 1;
}

int Portal::exportRequest(const char* handle, std::function<void()> onClose, const char* interface) {
    static const sd_bus_vtable kVtable[] = {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("Close", "", "", onRequestClose, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_VTABLE_END,
    };
    Handle& entry = handles_[handle];
    sd_bus_slot_unref(entry.slot);
    entry = Handle{nullptr, std::move(onClose), false};
    return sd_bus_add_object_vtable(bus_, &entry.slot, handle, interface, kVtable, this);
}

// The handle is the object's path; the slot goes in tidy(), outside its own call.
int Portal::onRequestClose(sd_bus_message* m, void* userdata, sd_bus_error*) {
    static_cast<Portal*>(userdata)->closeHandle(sd_bus_message_get_path(m));
    return sd_bus_reply_method_return(m, "");
}

void Portal::closeHandle(const std::string& path) {
    auto found = handles_.find(path);
    if (found == handles_.end() || found->second.isClosed) return;
    found->second.isClosed = true;
    if (found->second.onClose) found->second.onClose();
}

void Portal::finish(uint64_t id, uint32_t response, const Fields& answer) {
    auto found = pending_.find(id);
    if (found == pending_.end()) return;
    Pending pending = std::move(found->second);
    pending_.erase(found);
    AnswerHandler then = pending.then ? pending.then
                                      : AnswerHandler([&pending](sd_bus_message* call, uint32_t r, const Fields& a) {
                                            replyNow(call, r, pending.writer, a);
                                        });
    then(pending.call, response, answer);
    sd_bus_message_unref(pending.call);
    auto handle = handles_.find(pending.handle);
    if (handle != handles_.end()) handle->second.isClosed = true;
}

void Portal::onBridgeMessage(const Fields& fields) {
    std::string type = textOf(fields, "type");
    if (type == "hello") return onHello(fields);
    if (type == "portal.response") return onResponse(fields);
    auto handler = handlers_.find(type);
    if (handler != handlers_.end()) handler->second(fields);
}

void Portal::onHello(const Fields& fields) {
    if (textOf(fields, "services").find(std::string("\"") + kService + "\"") == std::string::npos) return;
    readyConnection_ = bridge_.connection();
    for (auto& handler : readyHandlers_) handler();
}

void Portal::onResponse(const Fields& fields) {
    uint64_t id = std::strtoull(textOf(fields, "id").c_str(), nullptr, 10);
    uint32_t response = uint32_t(std::strtoul(textOf(fields, "response").c_str(), nullptr, 10));
    finish(id, response, fields);
}

// Requests sent on a connection that ended get no answer from Android any more.
void Portal::failStale() {
    std::vector<uint64_t> stale;
    for (const auto& [id, pending] : pending_)
        if (!isAndroidReady() || pending.connection != bridge_.connection()) stale.push_back(id);
    for (uint64_t id : stale) finish(id, kResponseFailed, {});
}

void Portal::keepBridge() {
    bridge_.keepConnected(helloLine());
    failStale();
}

std::vector<int> Portal::watchedFds() const {
    std::vector<int> fds;
    for (const auto& [fd, handler] : watched_) fds.push_back(fd);
    return fds;
}

// The handler may unwatch its own fd (or another): it runs from a copy.
void Portal::onWatchedEvents(int fd, short revents) {
    auto found = watched_.find(fd);
    if (found == watched_.end()) return;
    FdHandler handler = found->second;
    handler(revents);
}

void Portal::tidy() {
    for (auto it = handles_.begin(); it != handles_.end();) {
        if (!it->second.isClosed) {
            ++it;
            continue;
        }
        sd_bus_slot_unref(it->second.slot);
        it = handles_.erase(it);
    }
}

}  // namespace pcportal
