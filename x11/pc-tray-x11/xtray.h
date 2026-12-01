// The system tray of X11 apps that know no other (freedesktop's System Tray and XEMBED specifications).
// It owns _NET_SYSTEM_TRAY_S<screen> on the session's X server, embeds each icon window that asks to dock
// in a window that is never seen, reads its picture through Composite and shows it with pc_tray_v1. What
// the person does with the icon goes back as button events.
//
// Under xwayland-satellite every mapped child of the root becomes a Wayland surface. The host window, the
// parent of every container, is one; nothing is ever drawn in it (each container is redirected to its own
// pixmap), so its surface never gets a buffer and the compositor never shows it.
#pragma once

#include <xcb/composite.h>
#include <xcb/damage.h>
#include <xcb/xcb.h>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>

#include "compositor.h"

namespace pctray {

constexpr size_t kMaxIcons = 24;
constexpr int kMinIconPx = 24;
constexpr int kUsualIconPx = 48;  // an icon asks for up to this much when it docks
constexpr int kMaxIconPx = 128;

struct XIcon {
    uint64_t serial = 0;
    xcb_window_t window = 0;
    xcb_window_t container = 0;
    xcb_colormap_t colormap = 0;
    xcb_damage_damage_t damage = 0;
    uint8_t depth = 0;
    int width = kMinIconPx;
    int height = kMinIconPx;
    bool isMapped = false;
    std::string title;
    Icon pixels;
    uint64_t captureAtMs = 0;  // 0: nothing to read
    int scrollRest[2] = {0, 0};
};

enum Atom {
    kSelection, kManager, kOpcode, kOrientation, kVisual, kXembed, kXembedInfo, kNetWmName, kUtf8String, kTimestamp,
    kAtomCount
};

class XTray : public ItemSource {
public:
    explicit XTray(Compositor& compositor) : compositor_(compositor) {}
    ~XTray() override { disconnect(); }

    // Connects when an X server runs and it is time to try (every 5 s).
    void keepConnected();
    int fd() const { return conn_ ? xcb_get_file_descriptor(conn_) : -1; }
    void process();       // events and pictures that are due
    int timeoutMs() const;  // until the next thing to do; -1 for none

    void showAll() override;
    void onActivate(uint64_t serial) override { click(serial, XCB_BUTTON_INDEX_1); }
    void onSecondaryActivate(uint64_t serial) override { click(serial, XCB_BUTTON_INDEX_2); }
    void onContextMenu(uint64_t serial) override { click(serial, XCB_BUTTON_INDEX_3); }
    void onScroll(uint64_t serial, int32_t delta, bool isHorizontal) override;

private:
    bool connect();
    void disconnect();
    bool hasExtensions();
    void internAtoms();
    bool becomeManager();
    bool createHost();
    xcb_visualid_t findArgbVisual() const;
    xcb_timestamp_t serverTime();

    xcb_generic_event_t* nextEvent();
    void handle(const xcb_generic_event_t& event);
    void dock(xcb_window_t window);
    bool embed(XIcon& icon, xcb_visualid_t visual);
    void drop(uint64_t serial);
    XIcon* findByWindow(xcb_window_t window) const;
    XIcon* findByContainer(xcb_window_t container) const;
    XIcon* find(uint64_t serial) const;
    bool wantsToBeMapped(xcb_window_t window) const;
    std::string readTitle(xcb_window_t window) const;
    std::string readText(xcb_window_t window, xcb_atom_t property) const;

    void setMapped(XIcon& icon, bool isMapped);
    void resize(XIcon& icon, int width, int height);
    void scheduleCapture(XIcon& icon);
    bool captureDue();
    void capture(XIcon& icon);
    Icon readPixels(const XIcon& icon) const;
    void show(const XIcon& icon);

    void click(uint64_t serial, uint8_t button, int count = 1);
    xcb_window_t findButtonTarget(const XIcon& icon) const;
    void sendButton(const XIcon& icon, xcb_window_t target, uint8_t button, int x, int y, int count);
    void fakeButton(const XIcon& icon, uint8_t button, int x, int y, int count);

    Compositor& compositor_;
    xcb_connection_t* conn_ = nullptr;
    xcb_screen_t* screen_ = nullptr;
    xcb_atom_t atoms_[kAtomCount] = {};
    uint8_t damageEvent_ = 0;
    xcb_window_t owner_ = 0;
    xcb_window_t host_ = 0;
    xcb_colormap_t hostColormap_ = 0;
    std::map<uint64_t, std::unique_ptr<XIcon>> icons_;
    std::deque<xcb_generic_event_t*> queued_;
    uint64_t lastSerial_ = 0;
    uint64_t nextConnectMs_ = 0;
};

}  // namespace pctray
