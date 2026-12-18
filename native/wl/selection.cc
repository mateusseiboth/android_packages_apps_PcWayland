#include "wl/selection.h"

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <wayland-server-protocol.h>

#include <algorithm>
#include <cerrno>

#include "wl/dnd.h"
#include "wl/primary_selection.h"
#include "wl/server.h"

namespace pcwl {
namespace {

constexpr uint32_t kDataDeviceVersion = 3;
constexpr int kReadTimeoutMs = 5000;
constexpr size_t kChunkBytes = 64 * 1024;

wl_resource* createResource(wl_client* client, const wl_interface* interface, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, interface, int(version), id);
    if (!resource) wl_client_post_no_memory(client);
    return resource;
}

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

struct SourceData {
    Selection* selection = nullptr;
    std::vector<std::string> mimes;
    uint32_t actions = 0;
};

struct OfferData {
    Selection* selection = nullptr;
    uint64_t generation = 0;
};

// ---- wl_data_source ----

SourceData& sourceOf(wl_resource* r) { return *static_cast<SourceData*>(wl_resource_get_user_data(r)); }

void sourceOffer(wl_client*, wl_resource* r, const char* mime) { sourceOf(r).mimes.push_back(mime); }
void sourceSetActions(wl_client*, wl_resource* r, uint32_t actions) { sourceOf(r).actions = actions; }

const struct wl_data_source_interface kDataSourceImpl = {sourceOffer, destroyRequest, sourceSetActions};

// ---- wl_data_offer ----

OfferData& offerOf(wl_resource* r) { return *static_cast<OfferData*>(wl_resource_get_user_data(r)); }

void offerAccept(wl_client*, wl_resource*, uint32_t, const char*) {}

void offerReceive(wl_client*, wl_resource* r, const char* mime, int32_t fd) {
    OfferData& offer = offerOf(r);
    offer.selection->receive(offer.generation, mime, fd);
}

void offerFinish(wl_client*, wl_resource*) {}
void offerSetActions(wl_client*, wl_resource*, uint32_t, uint32_t) {}

const struct wl_data_offer_interface kDataOfferImpl = {offerAccept, offerReceive, destroyRequest, offerFinish,
                                                       offerSetActions};

// ---- wl_data_device ----

Selection& selectionOf(wl_resource* r) { return *static_cast<Selection*>(wl_resource_get_user_data(r)); }

void deviceStartDrag(wl_client* client, wl_resource* r, wl_resource* source, wl_resource* origin,
                     wl_resource* icon, uint32_t serial) {
    selectionOf(r).server().dnd().startDrag(client, r, source, origin, icon, serial);
}

void deviceSetSelection(wl_client* client, wl_resource* r, wl_resource* source, uint32_t) {
    selectionOf(r).setSelection(client, source);
}

const struct wl_data_device_interface kDataDeviceImpl = {deviceStartDrag, deviceSetSelection, destroyRequest};

// ---- wl_data_device_manager ----

void managerCreateSource(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource =
        createResource(client, &wl_data_source_interface, uint32_t(wl_resource_get_version(r)), id);
    if (!resource) return;
    auto* data = new SourceData{&selectionOf(r), {}};
    wl_resource_set_implementation(resource, &kDataSourceImpl, data, [](wl_resource* source) {
        SourceData* gone = &sourceOf(source);
        gone->selection->server().dnd().onSourceDestroyed(source);
        gone->selection->onSourceDestroyed(source);
        delete gone;
    });
}

void managerGetDevice(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    wl_resource* resource =
        createResource(client, &wl_data_device_interface, uint32_t(wl_resource_get_version(r)), id);
    if (!resource) return;
    Selection& selection = selectionOf(r);
    wl_resource_set_implementation(resource, &kDataDeviceImpl, &selection,
                                   [](wl_resource* device) { selectionOf(device).removeDevice(device); });
    selection.addDevice(resource);
}

const struct wl_data_device_manager_interface kDataDeviceManagerImpl = {managerCreateSource, managerGetDevice};

void bindDataDeviceManager(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = createResource(client, &wl_data_device_manager_interface, version, id);
    if (resource) wl_resource_set_implementation(resource, &kDataDeviceManagerImpl, data, nullptr);
}

void setNonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

}  // namespace

// What a Linux app's selection says, read through a pipe: the read end is ours, the write end went to the app.
struct Selection::Reader {
    Selection* owner = nullptr;
    wl_resource* source = nullptr;
    ClipFormat format{};
    int fd = -1;
    wl_event_source* io = nullptr;
    wl_event_source* timer = nullptr;
    std::vector<uint8_t> data;

    ~Reader() {
        if (io) wl_event_source_remove(io);
        if (timer) wl_event_source_remove(timer);
        if (fd >= 0) close(fd);
    }

    static int onReadable(int, uint32_t, void* userData) {
        auto* reader = static_cast<Reader*>(userData);
        reader->readAvailable();
        return 0;
    }

    static int onTimeout(void* userData) {
        auto* reader = static_cast<Reader*>(userData);
        reader->owner->finishRead(reader, false);
        return 0;
    }

    void readAvailable() {
        uint8_t chunk[kChunkBytes];
        size_t limit = maxClipBytes(format.kind);
        for (;;) {
            ssize_t n = read(fd, chunk, sizeof chunk);
            if (n == 0) return owner->finishRead(this, true);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN) return;
                return owner->finishRead(this, false);
            }
            data.insert(data.end(), chunk, chunk + n);
            if (data.size() > limit) return owner->finishRead(this, false);
        }
    }
};

// A pasted clip going into the app's pipe.
struct Selection::Writer {
    Selection* owner = nullptr;
    std::shared_ptr<const std::vector<uint8_t>> bytes;
    size_t offset = 0;
    int fd = -1;
    wl_event_source* io = nullptr;

    ~Writer() {
        if (io) wl_event_source_remove(io);
        if (fd >= 0) close(fd);
    }

    static int onWritable(int, uint32_t, void* userData) {
        auto* writer = static_cast<Writer*>(userData);
        writer->writeAvailable();
        return 0;
    }

    void writeAvailable() {
        while (offset < bytes->size()) {
            ssize_t n = write(fd, bytes->data() + offset, std::min(kChunkBytes, bytes->size() - offset));
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno == EAGAIN) return;
            if (n <= 0) return owner->finishWrite(this);
            offset += size_t(n);
        }
        owner->finishWrite(this);
    }
};

Selection::Selection(Server& server) : server_(server) {
    // A client closing its pipe early must make write() fail, not end the process.
    signal(SIGPIPE, SIG_IGN);
    wl_global_create(server.display(), &wl_data_device_manager_interface, kDataDeviceVersion, this,
                     bindDataDeviceManager);
}

Selection::~Selection() = default;

// ---- bookkeeping ----

void Selection::addDevice(wl_resource* device) {
    devices_.push_back(device);
    if (wl_resource_get_client(device) == focus_) sendSelectionTo(device);
}

void Selection::removeDevice(wl_resource* device) { std::erase(devices_, device); }

void Selection::onKeyboardFocus(wl_client* client) {
    focus_ = client;
    server_.primarySelection().onKeyboardFocus(client);
    for (wl_resource* device : devices_) {
        if (wl_resource_get_client(device) == focus_) sendSelectionTo(device);
    }
}

std::vector<std::string> Selection::currentMimes() const {
    if (source_) return static_cast<SourceData*>(wl_resource_get_user_data(source_))->mimes;
    if (!clip_) return {};
    std::vector<std::string> mimes;
    for (const char* mime : offeredMimes(clip_->kind)) mimes.push_back(mime);
    return mimes;
}

void Selection::announce() {
    for (wl_resource* device : devices_) {
        if (wl_resource_get_client(device) == focus_) sendSelectionTo(device);
    }
}

void Selection::sendSelectionTo(wl_resource* device) {
    std::vector<std::string> mimes = currentMimes();
    if (mimes.empty()) return wl_data_device_send_selection(device, nullptr);
    wl_client* client = wl_resource_get_client(device);
    int version = std::min(wl_resource_get_version(device), int(kDataDeviceVersion));
    wl_resource* offer = wl_resource_create(client, &wl_data_offer_interface, version, 0);
    if (!offer) return wl_client_post_no_memory(client);
    wl_resource_set_implementation(offer, &kDataOfferImpl, new OfferData{this, generation_},
                                   [](wl_resource* r) { delete &offerOf(r); });
    wl_data_device_send_data_offer(device, offer);
    for (const std::string& mime : mimes) wl_data_offer_send_offer(offer, mime.c_str());
    wl_data_device_send_selection(device, offer);
}

// ---- Linux to Android ----

// A client clears only its own selection: apps that unset on exit must not wipe what Android copied.
void Selection::setSelection(wl_client* client, wl_resource* source) {
    if (!source && (!source_ || wl_resource_get_client(source_) != client)) return;
    if (source && source == source_) return;
    dropReaders();
    if (source_) wl_data_source_send_cancelled(source_);
    source_ = source;
    clip_.reset();
    lastRead_.reset();
    ++generation_;
    announce();
    if (source_) startRead();
}

void Selection::startRead() {
    SourceData& data = sourceOf(source_);
    std::optional<ClipFormat> format = pickReadableFormat(data.mimes);
    if (!format) return;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return;
    setNonBlocking(fds[0]);
    wl_data_source_send_send(source_, format->mime, fds[1]);
    close(fds[1]);
    auto reader = std::make_unique<Reader>();
    reader->owner = this;
    reader->source = source_;
    reader->format = *format;
    reader->fd = fds[0];
    wl_event_loop* loop = server_.loop();
    reader->io = wl_event_loop_add_fd(loop, reader->fd, WL_EVENT_READABLE, &Reader::onReadable, reader.get());
    reader->timer = wl_event_loop_add_timer(loop, &Reader::onTimeout, reader.get());
    wl_event_source_timer_update(reader->timer, kReadTimeoutMs);
    readers_.push_back(std::move(reader));
}

void Selection::dropReaders() { readers_.clear(); }

void Selection::finishRead(Reader* reader, bool isDone) {
    auto found = std::find_if(readers_.begin(), readers_.end(), [&](auto& r) { return r.get() == reader; });
    if (found == readers_.end()) return;
    std::unique_ptr<Reader> owned = std::move(*found);
    readers_.erase(found);
    if (!isDone || owned->data.empty() || owned->source != source_) return;
    Content content{owned->format.kind, std::make_shared<const std::vector<uint8_t>>(std::move(owned->data))};
    lastRead_ = content;
    sendToAndroid(content);
}

void Selection::sendToAndroid(const Content& content) {
    bool isSame = lastSent_ && lastSent_->kind == content.kind && *lastSent_->bytes == *content.bytes;
    if (isSame) return;
    lastSent_ = content;
    server_.scene().onClipboard(content.kind, *content.bytes);
}

// What a Linux app leaves behind when it exits stays selected for the others.
void Selection::onSourceDestroyed(wl_resource* source) {
    std::erase_if(readers_, [&](auto& r) { return r->source == source; });
    if (source_ != source) return;
    source_ = nullptr;
    clip_ = lastRead_;
    lastRead_.reset();
    ++generation_;
    announce();
}

// ---- Android to Linux ----

void Selection::setAndroidClip(ClipKind kind, std::vector<uint8_t> bytes) {
    if (bytes.empty() || bytes.size() > maxClipBytes(kind)) return;
    Content content{kind, std::make_shared<const std::vector<uint8_t>>(std::move(bytes))};
    // The selection already holds this content (it is the Linux copy that Android's clip came from).
    const std::optional<Content>& current = source_ ? lastRead_ : clip_;
    bool isSame = current && current->kind == kind && *current->bytes == *content.bytes;
    if (isSame) return;
    dropReaders();
    if (source_) wl_data_source_send_cancelled(source_);
    source_ = nullptr;
    lastRead_.reset();
    lastSent_ = content;
    clip_ = content;
    ++generation_;
    announce();
}

void Selection::receive(uint64_t generation, const char* mime, int fd) {
    auto isOffered = [&] {
        std::vector<std::string> mimes = currentMimes();
        return generation == generation_ && std::find(mimes.begin(), mimes.end(), mime) != mimes.end();
    };
    if (!isOffered()) {
        close(fd);
        return;
    }
    if (source_) {
        wl_data_source_send_send(source_, mime, fd);
        close(fd);
        return;
    }
    writeTo(fd, std::make_shared<const std::vector<uint8_t>>(encodeClip(clip_->kind, *clip_->bytes, mime)));
}

void Selection::writeTo(int fd, std::shared_ptr<const std::vector<uint8_t>> bytes) {
    setNonBlocking(fd);
    auto writer = std::make_unique<Writer>();
    writer->owner = this;
    writer->bytes = std::move(bytes);
    writer->fd = fd;
    writer->io = wl_event_loop_add_fd(server_.loop(), fd, WL_EVENT_WRITABLE, &Writer::onWritable, writer.get());
    writers_.push_back(std::move(writer));
}

const std::vector<std::string>& mimesOfSource(wl_resource* source) { return sourceOf(source).mimes; }

uint32_t actionsOfSource(wl_resource* source) { return sourceOf(source).actions; }

void Selection::finishWrite(Writer* writer) {
    std::erase_if(writers_, [&](auto& w) { return w.get() == writer; });
}

}  // namespace pcwl
