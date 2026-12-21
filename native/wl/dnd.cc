#include "wl/dnd.h"

#include <fcntl.h>
#include <unistd.h>
#include <wayland-server-protocol.h>

#include <algorithm>
#include <cerrno>
#include <utility>

#include "core/clipboard.h"
#include "wl/seat.h"
#include "wl/selection.h"
#include "wl/server.h"
#include "wl/surface.h"
#include "wl/xdg.h"

namespace pcwl {
namespace {

constexpr uint32_t kButtonLeft = 0x110;
constexpr int kReadTimeoutMs = 5000;
constexpr size_t kChunkBytes = 64 * 1024;
constexpr const char* kUriList = "text/uri-list";
// How long the drag waits for the icon's first buffer, and the largest icon (buffer pixels, a side) shown.
constexpr int kIconWaitMs = 250;
constexpr int32_t kMaxIconSide = 1024;
constexpr const char* kIconRole = "wl_data_device-icon";
// The most receives of an Android app's drag that wait for its drop at once (a client asks once per type).
constexpr size_t kMaxWaiting = 16;
// What the person gets when both sides allow several: copy, then move, then ask.
constexpr uint32_t kActionOrder[] = {WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE,
                                     WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK};

bool isOffered(const std::vector<std::string>& mimes, const std::string& mime) {
    return std::find(mimes.begin(), mimes.end(), mime) != mimes.end();
}

// The best text format a source offers.
const char* pickTextMime(const std::vector<std::string>& offered) {
    for (const ClipFormat& format : readableFormats()) {
        if (format.kind == ClipKind::Text && isOffered(offered, format.mime)) return format.mime;
    }
    return nullptr;
}

bool fitsAsIcon(const CursorImage& image) {
    return image.width <= kMaxIconSide && image.height <= kMaxIconSide;
}

}  // namespace

// A Linux app's offer of the drag to one wl_data_device.
struct Dnd::Offer {
    Dnd* owner = nullptr;
    wl_resource* resource = nullptr;
    wl_resource* device = nullptr;
    uint32_t actions = 0;
    uint32_t preferred = 0;
    uint32_t action = 0;
    bool isAccepted = false;
    bool isCurrent = true;  // the target still is the surface it was made for
};

namespace {

Dnd::Offer& offerOf(wl_resource* r) { return *static_cast<Dnd::Offer*>(wl_resource_get_user_data(r)); }

void offerAccept(wl_client*, wl_resource* r, uint32_t, const char* mime) {
    Dnd::Offer& offer = offerOf(r);
    offer.owner->onOfferAccept(offer, mime);
}

void offerReceive(wl_client*, wl_resource* r, const char* mime, int32_t fd) {
    Dnd::Offer& offer = offerOf(r);
    offer.owner->onOfferReceive(offer, mime, fd);
}

void offerDestroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void offerFinish(wl_client*, wl_resource* r) {
    Dnd::Offer& offer = offerOf(r);
    offer.owner->onOfferFinish(offer);
}

void offerSetActions(wl_client*, wl_resource* r, uint32_t actions, uint32_t preferred) {
    Dnd::Offer& offer = offerOf(r);
    offer.owner->onOfferActions(offer, actions, preferred);
}

const struct wl_data_offer_interface kOfferImpl = {offerAccept, offerReceive, offerDestroy, offerFinish,
                                                   offerSetActions};

}  // namespace

// What a Linux app's drag says as [mime], read through a pipe the compositor owns the read end of.
struct Dnd::SourceRead {
    Dnd* owner = nullptr;
    wl_resource* source = nullptr;
    bool isFiles = false;
    int fd = -1;
    wl_event_source* io = nullptr;
    wl_event_source* timer = nullptr;
    std::vector<uint8_t> data;

    ~SourceRead() {
        if (io) wl_event_source_remove(io);
        if (timer) wl_event_source_remove(timer);
        if (fd >= 0) close(fd);
    }

    static int onReadable(int, uint32_t, void* userData) {
        static_cast<SourceRead*>(userData)->readAvailable();
        return 0;
    }

    static int onTimeout(void* userData) {
        auto* read = static_cast<SourceRead*>(userData);
        read->owner->onReadDone(read, false);
        return 0;
    }

    void readAvailable() {
        uint8_t chunk[kChunkBytes];
        size_t limit = maxClipBytes(isFiles ? ClipKind::Files : ClipKind::Text);
        for (;;) {
            ssize_t n = read(fd, chunk, sizeof chunk);
            if (n == 0) return owner->onReadDone(this, true);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN) return;
                return owner->onReadDone(this, false);
            }
            data.insert(data.end(), chunk, chunk + n);
            if (data.size() > limit) return owner->onReadDone(this, false);
        }
    }
};

// The surface a Linux app gave as the drag's icon. Its pixels are read at each commit (and the buffer given back
// at once), as the drag starts only when the app's data is read.
class Dnd::IconRole : public SurfaceRole {
public:
    IconRole(Dnd& owner, Surface& surface) : owner_(owner), surface_(&surface) {}
    void onCommit(Surface&) override {
        hotspotX_ -= surface_->lastOffsetX();
        hotspotY_ -= surface_->lastOffsetY();
        capture();
        owner_.onIconCommitted();
    }
    void onSurfaceDestroyed() override {
        owner_.onIconGone(*this);
        delete this;
    }
    // What the buffer shows now; kept after the buffer is given back.
    void capture() {
        ResourceList callbacks;
        surface_->moveFrameCallbacksTo(callbacks);
        uint32_t now = owner_.server_.nowMs();
        callbacks.consume([now](wl_resource* r) { wl_callback_send_done(r, now); });
        if (std::optional<CursorImage> read = surface_->readImage(hotspotX_, hotspotY_)) image_ = std::move(read);
        surface_->markBufferCopied();
    }
    Surface* surface() const { return surface_; }
    bool hasImage() const { return image_.has_value(); }
    const std::optional<CursorImage>& image() const { return image_; }
    void startOver() {
        hotspotX_ = 0;
        hotspotY_ = 0;
        image_.reset();
    }

private:
    Dnd& owner_;
    Surface* surface_;
    int32_t hotspotX_ = 0;
    int32_t hotspotY_ = 0;
    std::optional<CursorImage> image_;
};

Dnd::Dnd(Server& server) : server_(server) {}

Dnd::~Dnd() {
    closeWaiting();
    if (iconTimer_) wl_event_source_remove(iconTimer_);
    for (IconRole* icon : icons_) icon->surface()->clearRole(icon);
    for (IconRole* icon : icons_) delete icon;
}

// ---- a Linux app's drag ----

void Dnd::startDrag(wl_client*, wl_resource* device, wl_resource* source, wl_resource* origin, wl_resource* icon,
                    uint32_t) {
    if (!source) return;
    Surface* surface = origin ? Surface::from(origin) : nullptr;
    Window* window = surface ? surface->window() : nullptr;
    // One drag at a time; one whose drop never got its finish gives way to the new one.
    if (!window || (isActive_ && !isDropPending_)) return wl_data_source_send_cancelled(source);
    if (isActive_) {
        cancelSource();
        reset();
    }
    source_ = source;
    originWindow_ = window->id();
    isActive_ = true;
    // The mouse button now belongs to Android's drag: the app sees it released and the pointer gone.
    server_.seat().pointerButton(originWindow_, kButtonLeft, false, server_.nowMs());
    server_.seat().pointerLeave(originWindow_);
    setIcon(device, icon);
    const std::vector<std::string>& mimes = mimesOfSource(source_);
    if (const char* text = pickTextMime(mimes)) readFromSource(text, false);
    if (isOffered(mimes, kUriList)) readFromSource(kUriList, true);
    sendStartIfRead();
}

// The icon the app drew follows the pointer as the shadow of Android's drag, so the drag starts once the icon has
// its first buffer (an app commits it right after start_drag), or [kIconWaitMs] later with the tag.
void Dnd::setIcon(wl_resource* device, wl_resource* icon) {
    if (!icon) return;
    Surface* surface = Surface::from(icon);
    IconRole* role = surface->roleName() == kIconRole ? static_cast<IconRole*>(surface->role()) : nullptr;
    if (!role) {
        role = new IconRole(*this, *surface);
        if (!surface->assignRole(kIconRole, role, device, WL_DATA_DEVICE_ERROR_ROLE)) {
            delete role;
            return;
        }
        icons_.push_back(role);
    }
    role->startOver();
    role->capture();
    icon_ = role;
    if (role->hasImage()) return;
    iconTimer_ = wl_event_loop_add_timer(
        server_.loop(),
        [](void* data) {
            static_cast<Dnd*>(data)->onIconWaitOver();
            return 0;
        },
        this);
    wl_event_source_timer_update(iconTimer_, kIconWaitMs);
}

bool Dnd::isWaitingForIcon() const { return icon_ && !icon_->hasImage() && !isIconWaitOver_; }

void Dnd::onIconWaitOver() {
    isIconWaitOver_ = true;
    sendStartIfRead();
}

void Dnd::onIconCommitted() {
    if (isActive_ && !isStartSent_) sendStartIfRead();
}

void Dnd::onIconGone(IconRole& icon) {
    std::erase(icons_, &icon);
    if (icon_ == &icon) icon_ = nullptr;
    if (isActive_ && !isStartSent_) sendStartIfRead();
}

void Dnd::readFromSource(const char* mime, bool isFiles) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) return;
    // The app gets the write end blocking, as it expects.
    fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) & ~O_NONBLOCK);
    wl_data_source_send_send(source_, mime, fds[1]);
    close(fds[1]);
    auto read = std::make_unique<SourceRead>();
    read->owner = this;
    read->source = source_;
    read->isFiles = isFiles;
    read->fd = fds[0];
    wl_event_loop* loop = server_.loop();
    read->io = wl_event_loop_add_fd(loop, read->fd, WL_EVENT_READABLE, &SourceRead::onReadable, read.get());
    read->timer = wl_event_loop_add_timer(loop, &SourceRead::onTimeout, read.get());
    wl_event_source_timer_update(read->timer, kReadTimeoutMs);
    reads_.push_back(std::move(read));
}

void Dnd::onReadDone(SourceRead* read, bool isDone) {
    auto found = std::find_if(reads_.begin(), reads_.end(), [&](auto& r) { return r.get() == read; });
    if (found == reads_.end()) return;
    std::unique_ptr<SourceRead> owned = std::move(*found);
    reads_.erase(found);
    if (isDone && !owned->data.empty() && owned->source == source_) {
        (owned->isFiles ? startUriList_ : startText_) = std::move(owned->data);
    }
    sendStartIfRead();
}

// Android starts its drag once what a drop on an Android app needs is read.
void Dnd::sendStartIfRead() {
    if (!source_ || !reads_.empty() || isStartSent_ || isWaitingForIcon()) return;
    isStartSent_ = true;
    DragStart start{mimesOfSource(source_), startText_, startUriList_};
    if (icon_ && icon_->hasImage() && fitsAsIcon(*icon_->image())) {
        start.icon = icon_->image();
        start.density = server_.densityOf(originWindow_);
    }
    server_.scene().onDragStart(originWindow_, start);
}

void Dnd::onStartFailed() {
    if (!source_ || isDropPending_) return;
    cancelSource();
    reset();
}

uint32_t Dnd::sourceActions() const {
    uint32_t actions = source_ ? actionsOfSource(source_) : 0;
    return actions ? actions : uint32_t(WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
}

void Dnd::cancelSource() {
    if (source_) wl_data_source_send_cancelled(source_);
}

// ---- Android's events ----

void Dnd::onOver(WindowId window, double xPx, double yPx, const std::vector<std::string>& mimes) {
    if (isDropPending_) reset();
    if (!isActive_) {
        if (mimes.empty()) return;
        isActive_ = true;  // an Android app's drag
        androidMimes_ = mimes;
    }
    overWindow(window, xPx, yPx);
}

void Dnd::overWindow(WindowId id, double xPx, double yPx) {
    Window* window = server_.findWindow(id);
    if (!window) return leaveTarget();
    double density = server_.densityOf(*window);
    Seat::Hit hit = server_.seat().hitTest(*window, xPx / density, yPx / density);
    if (hit.surface != target_) return setTarget(hit.surface, hit.x, hit.y);
    for (Offer* offer : offers_) {
        wl_data_device_send_motion(offer->device, server_.nowMs(), wl_fixed_from_double(hit.x),
                                   wl_fixed_from_double(hit.y));
    }
}

void Dnd::setTarget(Surface* surface, double x, double y) {
    leaveTarget();
    if (!surface) return;
    target_ = surface;
    wl_client* client = surface->client();
    const std::vector<std::string>& mimes = source_ ? mimesOfSource(source_) : androidMimes_;
    for (wl_resource* device : server_.selection().devices()) {
        if (wl_resource_get_client(device) != client) continue;
        int version = std::min(wl_resource_get_version(device), 3);
        wl_resource* resource = wl_resource_create(client, &wl_data_offer_interface, version, 0);
        if (!resource) return wl_client_post_no_memory(client);
        auto* offer = new Offer{this, resource, device};
        wl_resource_set_implementation(resource, &kOfferImpl, offer, [](wl_resource* r) {
            Offer& gone = offerOf(r);
            gone.owner->onOfferDestroyed(gone);
            delete &gone;
        });
        wl_data_device_send_data_offer(device, resource);
        for (const std::string& mime : mimes) wl_data_offer_send_offer(resource, mime.c_str());
        if (version >= WL_DATA_OFFER_SOURCE_ACTIONS_SINCE_VERSION) {
            wl_data_offer_send_source_actions(resource, sourceActions());
        }
        wl_data_device_send_enter(device, server_.nextSerial(), surface->resource(), wl_fixed_from_double(x),
                                  wl_fixed_from_double(y), resource);
        offers_.push_back(offer);
    }
}

void Dnd::leaveTarget() {
    closeWaiting();
    if (!target_) return;
    for (Offer* offer : offers_) {
        offer->isCurrent = false;
        wl_data_device_send_leave(offer->device);
    }
    offers_.clear();
    target_ = nullptr;
    if (source_) wl_data_source_send_target(source_, nullptr);
}

void Dnd::onLeave() {
    if (isActive_ && !isDropPending_) leaveTarget();
}

void Dnd::onDrop(WindowId window, double xPx, double yPx, std::optional<std::vector<uint8_t>> text,
                 std::optional<std::vector<uint8_t>> uriList) {
    if (!isActive_ || isDropPending_) return;
    overWindow(window, xPx, yPx);
    if (!source_) {
        auto shared = [](std::optional<std::vector<uint8_t>>& bytes) {
            return bytes ? std::make_shared<const std::vector<uint8_t>>(std::move(*bytes)) : nullptr;
        };
        content_ = {shared(text), shared(uriList)};
    }
    performDrop();
}

void Dnd::performDrop() {
    Offer* offer = offers_.empty() ? nullptr : offers_.front();
    if (!offer || !offer->isAccepted || offer->action == 0) {
        leaveTarget();
        cancelSource();
        return reset();
    }
    isDropPending_ = true;
    for (Offer* o : offers_) wl_data_device_send_drop(o->device);
    if (source_ && wl_resource_get_version(source_) >= WL_DATA_SOURCE_DND_DROP_PERFORMED_SINCE_VERSION) {
        wl_data_source_send_dnd_drop_performed(source_);
    }
    sendWaiting();
}

void Dnd::onEnded(bool isDropped) {
    if (!isActive_ || isDropPending_) return;
    leaveTarget();
    // An Android app took the drop: the Linux app is done with it, the bytes went with the drag.
    bool isTaken = source_ && isDropped;
    if (isTaken && wl_resource_get_version(source_) >= WL_DATA_SOURCE_DND_DROP_PERFORMED_SINCE_VERSION) {
        wl_data_source_send_dnd_drop_performed(source_);
        wl_data_source_send_action(source_, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
        wl_data_source_send_dnd_finished(source_);
    }
    if (source_ && !isTaken) cancelSource();
    reset();
}

// ---- the target's requests ----

void Dnd::chooseAction(Offer& offer) {
    uint32_t both = sourceActions() & offer.actions;
    uint32_t action = 0;
    if (offer.preferred & both) action = offer.preferred;
    for (uint32_t candidate : kActionOrder) {
        if (!action && (both & candidate)) action = candidate;
    }
    if (action == offer.action) return;
    offer.action = action;
    if (wl_resource_get_version(offer.resource) >= WL_DATA_OFFER_ACTION_SINCE_VERSION) {
        wl_data_offer_send_action(offer.resource, action);
    }
    if (source_ && wl_resource_get_version(source_) >= WL_DATA_SOURCE_ACTION_SINCE_VERSION) {
        wl_data_source_send_action(source_, action);
    }
}

void Dnd::onOfferAccept(Offer& offer, const char* mime) {
    if (!offer.isCurrent) return;
    offer.isAccepted = mime != nullptr;
    if (source_) wl_data_source_send_target(source_, mime);
}

void Dnd::onOfferActions(Offer& offer, uint32_t actions, uint32_t preferred) {
    if (!offer.isCurrent) return;
    offer.actions = actions;
    offer.preferred = preferred;
    chooseAction(offer);
}

std::shared_ptr<const std::vector<uint8_t>> Dnd::contentFor(const std::string& mime) const {
    if (mime == kUriList) return content_.files;
    const auto& text = offeredMimes(ClipKind::Text);
    bool isText = std::any_of(text.begin(), text.end(), [&](const char* m) { return mime == m; });
    return isText ? content_.text : nullptr;
}

void Dnd::onOfferReceive(Offer& offer, const char* mime, int fd) {
    if (source_) {
        if (isOffered(mimesOfSource(source_), mime)) wl_data_source_send_send(source_, mime, fd);
        close(fd);
        return;
    }
    if (!isDropPending_) return waitForDrop(offer, mime, fd);
    sendContent(mime, fd);
}

// An offer that is no longer the target's, or a type the drag does not carry, gets nothing.
void Dnd::waitForDrop(Offer& offer, const char* mime, int fd) {
    if (!isActive_ || !offer.isCurrent || !isOffered(androidMimes_, mime) || waiting_.size() >= kMaxWaiting) {
        close(fd);
        return;
    }
    waiting_.push_back({&offer, mime, fd});
}

void Dnd::sendContent(const std::string& mime, int fd) {
    std::shared_ptr<const std::vector<uint8_t>> bytes = contentFor(mime);
    if (!bytes) {
        close(fd);
        return;
    }
    server_.selection().writeTo(fd, std::move(bytes));
}

// The drop came: the pipes that waited for it get its bytes.
void Dnd::sendWaiting() {
    std::vector<WaitingReceive> ready = std::exchange(waiting_, {});
    for (const WaitingReceive& receive : ready) sendContent(receive.mime, receive.fd);
}

void Dnd::closeWaiting() {
    for (const WaitingReceive& receive : waiting_) close(receive.fd);
    waiting_.clear();
}

void Dnd::onOfferFinish(Offer& offer) {
    if (!isDropPending_ || !offer.isAccepted) return;
    if (source_ && wl_resource_get_version(source_) >= WL_DATA_SOURCE_DND_FINISHED_SINCE_VERSION) {
        wl_data_source_send_dnd_finished(source_);
    }
    reset();
}

// A client of data device version 1 or 2 has no finish: it ends the drop by destroying the offer.
void Dnd::onOfferDestroyed(Offer& offer) {
    std::erase_if(waiting_, [&](const WaitingReceive& receive) {
        if (receive.offer != &offer) return false;
        close(receive.fd);
        return true;
    });
    auto found = std::find(offers_.begin(), offers_.end(), &offer);
    if (found == offers_.end()) return;
    offers_.erase(found);
    if (isDropPending_ && offers_.empty()) reset();
}

// ---- bookkeeping ----

void Dnd::onSourceDestroyed(wl_resource* source) {
    if (!source_ || source != source_) return;
    // Nothing more goes to a source that is being destroyed.
    source_ = nullptr;
    if (!isDropPending_) leaveTarget();
    reset();
}

void Dnd::onSurfaceGone(Surface& surface) {
    if (&surface != target_) return;
    closeWaiting();
    for (Offer* offer : offers_) offer->isCurrent = false;
    offers_.clear();
    target_ = nullptr;
}

void Dnd::reset() {
    closeWaiting();
    for (Offer* offer : offers_) offer->isCurrent = false;
    offers_.clear();
    target_ = nullptr;
    reads_.clear();
    source_ = nullptr;
    originWindow_ = 0;
    isActive_ = false;
    isStartSent_ = false;
    isDropPending_ = false;
    if (iconTimer_) wl_event_source_remove(iconTimer_);
    iconTimer_ = nullptr;
    isIconWaitOver_ = false;
    icon_ = nullptr;
    startText_.reset();
    startUriList_.reset();
    androidMimes_.clear();
    content_ = {};
}

}  // namespace pcwl
