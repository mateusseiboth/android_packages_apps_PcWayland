// wl_data_device_manager 3: the clipboard (the selection). Drag and drop is wl/dnd.h: start_drag goes there.
//
// The selection is one of three things: nothing, a Linux app's wl_data_source, or the clip Android pushed
// (setAndroidClip). The keyboard-focused client's wl_data_devices are told about it with a wl_data_offer
// (focus rule of the protocol); other clients learn it when they get focus.
//
// Toward Android: when a Linux app takes the selection, the best text or PNG format it offers (core/clipboard.h)
// is read through a pipe without blocking the compositor, with a size cap and a timeout, and handed to
// Scene::onClipboard. Toward Linux: a client's wl_data_offer.receive is served from the pushed bytes, written
// into the client's pipe as it accepts them.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/clipboard.h"

namespace pcwl {

class Server;

class Selection {
public:
    explicit Selection(Server& server);
    ~Selection();
    Selection(const Selection&) = delete;
    Selection& operator=(const Selection&) = delete;

    // From Android: the primary clip changed (not one that came from here). It replaces the selection.
    void setAndroidClip(ClipKind kind, std::vector<uint8_t> bytes);
    // From the seat: the client that got keyboard focus (null: none). Call after wl_keyboard.enter.
    void onKeyboardFocus(wl_client* client);

    // Bookkeeping for the bound resources (called from the protocol handlers).
    void addDevice(wl_resource* device);
    void removeDevice(wl_resource* device);
    void setSelection(wl_client* client, wl_resource* source);
    void onSourceDestroyed(wl_resource* source);
    void receive(uint64_t generation, const char* mime, int fd);
    Server& server() const { return server_; }
    const std::vector<wl_resource*>& devices() const { return devices_; }
    // Writes [bytes] into [fd] (the client's pipe) as it accepts them, then closes it.
    void writeTo(int fd, std::shared_ptr<const std::vector<uint8_t>> bytes);

    struct Reader;
    struct Writer;

private:
    struct Content {
        ClipKind kind = ClipKind::Text;
        std::shared_ptr<const std::vector<uint8_t>> bytes;
    };

    std::vector<std::string> currentMimes() const;
    void announce();
    void sendSelectionTo(wl_resource* device);
    void startRead();
    void dropReaders();
    void finishRead(Reader* reader, bool isDone);
    void finishWrite(Writer* writer);
    void sendToAndroid(const Content& content);

    Server& server_;
    std::vector<wl_resource*> devices_;
    wl_client* focus_ = nullptr;
    wl_resource* source_ = nullptr;     // a Linux app's selection
    std::optional<Content> clip_;       // else Android's (or what the last Linux source left behind)
    std::optional<Content> lastRead_;   // what the current source offered, once read
    std::optional<Content> lastSent_;   // what Android got last, so the same bytes do not go back and forth
    uint64_t generation_ = 0;
    std::vector<std::unique_ptr<Reader>> readers_;
    std::vector<std::unique_ptr<Writer>> writers_;
};

// What a Linux app's wl_data_source says: the MIME types it offered and the actions it set (0 when none).
const std::vector<std::string>& mimesOfSource(wl_resource* source);
uint32_t actionsOfSource(wl_resource* source);

}  // namespace pcwl
