// zwp_primary_selection_device_manager_v1: the middle-click clipboard, shared between Linux windows. It
// never reaches Android's clipboard: selecting text is not a copy, so only the regular selection
// (selection.h) is bridged.
//
// The selection is a Linux app's zwp_primary_selection_source_v1 or nothing. The keyboard-focused client's
// devices are told about it with an offer; other clients learn it when they get focus. A paste asks the
// source to write into the client's pipe directly.
#pragma once

#include <wayland-server-core.h>

#include <string>
#include <vector>

namespace pcwl {

class Server;

class PrimarySelection {
public:
    explicit PrimarySelection(Server& server);
    ~PrimarySelection();
    PrimarySelection(const PrimarySelection&) = delete;
    PrimarySelection& operator=(const PrimarySelection&) = delete;

    // From the seat, with the clipboard's: the client that got keyboard focus (null: none).
    void onKeyboardFocus(wl_client* client);

    // Bookkeeping for the bound resources (called from the protocol handlers).
    void addDevice(wl_resource* device);
    void removeDevice(wl_resource* device);
    void setSelection(wl_client* client, wl_resource* source);
    void onSourceDestroyed(wl_resource* source);
    void receive(wl_resource* source, const char* mime, int fd);

private:
    void sendSelectionTo(wl_resource* device);

    [[maybe_unused]] Server& server_;  // kept for the protocol handlers, like the other managers
    std::vector<wl_resource*> devices_;
    wl_client* focus_ = nullptr;
    wl_resource* source_ = nullptr;
};

}  // namespace pcwl
