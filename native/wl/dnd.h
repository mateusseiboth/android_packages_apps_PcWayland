// Drag and drop (wl_data_device.start_drag and the data device's enter, motion, leave and drop).
//
// Android carries every drag, as its own global drag (View.startDragAndDrop): the Linux windows are drop
// targets of it, and Android apps are targets of a Linux drag. Two kinds meet here:
//   - a Linux app's drag (a wl_data_source): the Linux windows under the drag get the source's own MIME types
//     and read the data from the source; an Android app that takes the drop gets the text and file list read
//     when the drag started (Scene::onDragStart);
//   - an Android app's drag: the offer lists what the drag carries as text and files (text/uri-list), and the
//     bytes arrive with the drop (onDrop), as Android hands them over only then. A receive that comes before
//     the drop (Chromium and Electron read the data as soon as the drag enters) keeps its pipe open until the
//     drop fills it; leaving the window or ending the drag elsewhere closes it empty.
// Android reports where the drag is in window pixels; the surface under it is the target.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pcwl {

class Server;
class Surface;

class Dnd {
public:
    explicit Dnd(Server& server);
    ~Dnd();
    Dnd(const Dnd&) = delete;
    Dnd& operator=(const Dnd&) = delete;

    // wl_data_device.start_drag.
    // [device] is the wl_data_device that sent it (the icon's role error goes there).
    void startDrag(wl_client* client, wl_resource* device, wl_resource* source, wl_resource* origin, wl_resource* icon,
                   uint32_t serial);

    // From Android. [mimes] are the types offered to the Linux apps for an Android app's drag (empty during a
    // Linux app's own drag); positions are window pixels.
    void onOver(uint32_t window, double xPx, double yPx, const std::vector<std::string>& mimes);
    void onLeave();
    void onDrop(uint32_t window, double xPx, double yPx, std::optional<std::vector<uint8_t>> text,
                std::optional<std::vector<uint8_t>> uriList);
    // The drag is over: [isDropped] when some target took the drop. Several windows report it.
    void onEnded(bool isDropped);
    // Android could not start the drag.
    void onStartFailed();

    // Bookkeeping.
    void onSourceDestroyed(wl_resource* source);
    void onSurfaceGone(Surface& surface);

    struct Offer;
    struct SourceRead;
    class IconRole;
    // The drag's icon surface was committed, or went away.
    void onIconCommitted();
    void onIconGone(IconRole& icon);
    // The handlers of the offers' requests.
    void onOfferAccept(Offer& offer, const char* mime);
    void onOfferReceive(Offer& offer, const char* mime, int fd);
    void onOfferFinish(Offer& offer);
    void onOfferActions(Offer& offer, uint32_t actions, uint32_t preferred);
    void onOfferDestroyed(Offer& offer);
    void onReadDone(SourceRead* read, bool isDone);

private:
    struct Content {
        std::shared_ptr<const std::vector<uint8_t>> text;
        std::shared_ptr<const std::vector<uint8_t>> files;
    };

    void readFromSource(const char* mime, bool isFiles);
    void setIcon(wl_resource* device, wl_resource* icon);
    bool isWaitingForIcon() const;
    void onIconWaitOver();
    void sendStartIfRead();
    void overWindow(uint32_t window, double xPx, double yPx);
    void setTarget(Surface* surface, double x, double y);
    void leaveTarget();
    void performDrop();
    void chooseAction(Offer& offer);
    uint32_t sourceActions() const;
    std::shared_ptr<const std::vector<uint8_t>> contentFor(const std::string& mime) const;
    void cancelSource();
    void waitForDrop(Offer& offer, const char* mime, int fd);
    void sendContent(const std::string& mime, int fd);
    void sendWaiting();
    void closeWaiting();
    void reset();

    Server& server_;
    wl_resource* source_ = nullptr;   // a Linux app's drag, else Android's
    uint32_t originWindow_ = 0;
    bool isActive_ = false;           // a drag of either kind is going on
    bool isStartSent_ = false;        // Scene::onDragStart was called
    bool isDropPending_ = false;      // the drop was sent: waiting for the target's finish
    std::vector<std::unique_ptr<SourceRead>> reads_;
    std::optional<std::vector<uint8_t>> startText_;
    std::optional<std::vector<uint8_t>> startUriList_;
    std::vector<std::string> androidMimes_;  // what an Android app's drag is offered as
    std::vector<IconRole*> icons_;    // every surface that took the icon role
    IconRole* icon_ = nullptr;        // the icon of the Linux app's drag going on
    wl_event_source* iconTimer_ = nullptr;
    bool isIconWaitOver_ = false;     // the icon did not get content in time: the drag starts with the tag

    Surface* target_ = nullptr;
    std::vector<Offer*> offers_;      // one per wl_data_device of the target's client
    Content content_;                 // the bytes of an Android app's drag, once dropped

    // A receive of an Android app's drag made before the drop: the client's pipe, filled at the drop.
    struct WaitingReceive {
        Offer* offer;
        std::string mime;
        int fd;
    };
    std::vector<WaitingReceive> waiting_;
};

}  // namespace pcwl
