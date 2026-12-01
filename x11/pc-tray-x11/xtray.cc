#include "xtray.h"

#include <xcb/xfixes.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "pixels.h"

namespace pctray {
namespace {

template <typename T>
struct Free {
    void operator()(T* p) const { std::free(p); }
};
template <typename T>
using Reply = std::unique_ptr<T, Free<T>>;
template <typename T>
Reply<T> own(T* p) {
    return Reply<T>(p);
}

constexpr uint32_t kRequestDock = 0;     // _NET_SYSTEM_TRAY_OPCODE
constexpr uint32_t kEmbeddedNotify = 0;  // _XEMBED
constexpr uint32_t kXembedMapped = 1;    // _XEMBED_INFO's flags
constexpr uint32_t kHorizontal = 0;      // _NET_SYSTEM_TRAY_ORIENTATION
constexpr uint32_t kTextWords = 64;      // of a property: 256 bytes
constexpr int kCaptureDelayMs = 200;     // an animated icon is read this often at most

// An X server runs (Xwayland, its bundle's Xwayland.bin, Xorg, Xvfb). Connecting to a display nobody serves
// yet could start a server that waits for its first client. No lock file tells: Xwayland makes none here.
bool isServerRunning() {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/proc", error)) {
        if (!std::isdigit(static_cast<unsigned char>(entry.path().filename().c_str()[0]))) continue;
        std::ifstream comm(entry.path() / "comm");
        if (comm.get() == 'X') return true;
    }
    return false;
}

std::string toUtf8(const std::string& latin1) {
    std::string out;
    for (unsigned char c : latin1) {
        if (c < 0x80) {
            out += char(c);
        } else {
            out += char(0xc0 | (c >> 6));
            out += char(0x80 | (c & 0x3f));
        }
    }
    return out;
}

}  // namespace

// ---- the connection ----

void XTray::keepConnected() {
    if (conn_ && xcb_connection_has_error(conn_)) disconnect();
    if (conn_ || nowMs() < nextConnectMs_) return;
    nextConnectMs_ = nowMs() + kReconnectMs;
    if (isServerRunning() && !connect()) disconnect();
}

bool XTray::connect() {
    int number = 0;
    conn_ = xcb_connect(nullptr, &number);
    if (xcb_connection_has_error(conn_)) return false;
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(conn_));
    for (int i = 0; i < number && it.rem > 1; i++) xcb_screen_next(&it);
    screen_ = it.data;
    if (!hasExtensions()) return false;
    internAtoms();
    auto name = "_NET_SYSTEM_TRAY_S" + std::to_string(number);
    auto atom = own(xcb_intern_atom_reply(conn_, xcb_intern_atom(conn_, 0, uint16_t(name.size()), name.c_str()), nullptr));
    if (!atom) return false;
    atoms_[kSelection] = atom->atom;
    return becomeManager() && createHost();
}

// Every icon goes; the windows go with the connection, the icons' own through the save set.
void XTray::disconnect() {
    for (const auto& [serial, icon] : icons_) compositor_.hide(serial);
    icons_.clear();
    for (xcb_generic_event_t* event : queued_) std::free(event);
    queued_.clear();
    if (conn_) xcb_disconnect(conn_);
    conn_ = nullptr;
    owner_ = host_ = hostColormap_ = 0;
}

bool XTray::hasExtensions() {
    const xcb_query_extension_reply_t* damage = xcb_get_extension_data(conn_, &xcb_damage_id);
    if (!damage || !damage->present) return false;
    damageEvent_ = damage->first_event;
    auto composite = own(xcb_composite_query_version_reply(conn_, xcb_composite_query_version(conn_, 0, 4), nullptr));
    auto version = own(xcb_damage_query_version_reply(conn_, xcb_damage_query_version(conn_, 1, 1), nullptr));
    auto fixes = own(xcb_xfixes_query_version_reply(conn_, xcb_xfixes_query_version(conn_, 4, 0), nullptr));
    return composite && version && fixes;
}

void XTray::internAtoms() {
    static const char* const kNames[kAtomCount] = {
        nullptr, "MANAGER", "_NET_SYSTEM_TRAY_OPCODE", "_NET_SYSTEM_TRAY_ORIENTATION", "_NET_SYSTEM_TRAY_VISUAL",
        "_XEMBED", "_XEMBED_INFO", "_NET_WM_NAME", "UTF8_STRING", "_PC_TRAY_TIMESTAMP"};
    xcb_intern_atom_cookie_t cookies[kAtomCount];
    for (int i = 1; i < kAtomCount; i++)
        cookies[i] = xcb_intern_atom(conn_, 0, uint16_t(std::strlen(kNames[i])), kNames[i]);
    for (int i = 1; i < kAtomCount; i++) {
        auto reply = own(xcb_intern_atom_reply(conn_, cookies[i], nullptr));
        atoms_[i] = reply ? reply->atom : xcb_atom_t(XCB_ATOM_NONE);
    }
}

xcb_visualid_t XTray::findArgbVisual() const {
    for (auto d = xcb_screen_allowed_depths_iterator(screen_); d.rem; xcb_depth_next(&d)) {
        if (d.data->depth != 32) continue;
        for (auto v = xcb_depth_visuals_iterator(d.data); v.rem; xcb_visualtype_next(&v))
            if (v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR) return v.data->visual_id;
    }
    return screen_->root_visual;
}

// The server's time, from the event of a property change: 0 ("now") is not allowed for the selection.
xcb_timestamp_t XTray::serverTime() {
    xcb_change_property(conn_, XCB_PROP_MODE_APPEND, owner_, atoms_[kTimestamp], XCB_ATOM_STRING, 8, 0, nullptr);
    xcb_flush(conn_);
    while (xcb_generic_event_t* event = xcb_wait_for_event(conn_)) {
        auto* property = reinterpret_cast<xcb_property_notify_event_t*>(event);
        bool isAnswer = (event->response_type & 0x7f) == XCB_PROPERTY_NOTIFY && property->window == owner_;
        if (!isAnswer) {
            queued_.push_back(event);
            continue;
        }
        xcb_timestamp_t time = property->time;
        std::free(event);
        return time;
    }
    return XCB_CURRENT_TIME;
}

// Mapped once, never drawn in nor moved (moving it would draw it). With alpha, as the server paints the
// backgrounds under a window without it opaque. A normal window while the window manager learns of it: an
// override-redirect one would become a popup of the last app's window.
bool XTray::createHost() {
    const xcb_visualid_t visual = findArgbVisual();
    const uint8_t depth = visual == screen_->root_visual ? screen_->root_depth : 32;
    hostColormap_ = xcb_generate_id(conn_);
    xcb_create_colormap(conn_, XCB_COLORMAP_ALLOC_NONE, hostColormap_, screen_->root, visual);
    host_ = xcb_generate_id(conn_);
    const uint32_t values[] = {XCB_BACK_PIXMAP_NONE, 0, hostColormap_};
    xcb_create_window(conn_, depth, host_, screen_->root, 0, 0, kMaxIconPx, kMaxIconPx, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      visual, XCB_CW_BACK_PIXMAP | XCB_CW_BORDER_PIXEL | XCB_CW_COLORMAP, values);
    xcb_map_window(conn_, host_);
    return !xcb_connection_has_error(conn_);
}

bool XTray::becomeManager() {
    const uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    owner_ = xcb_generate_id(conn_);
    xcb_create_window(conn_, XCB_COPY_FROM_PARENT, owner_, screen_->root, -1, -1, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask);
    const uint32_t orientation = kHorizontal;
    const uint32_t visual = findArgbVisual();
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, owner_, atoms_[kOrientation], XCB_ATOM_CARDINAL, 32, 1, &orientation);
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, owner_, atoms_[kVisual], XCB_ATOM_VISUALID, 32, 1, &visual);

    auto current = own(xcb_get_selection_owner_reply(conn_, xcb_get_selection_owner(conn_, atoms_[kSelection]), nullptr));
    if (!current || current->owner != XCB_NONE) return false;  // another tray: try again later
    xcb_timestamp_t time = serverTime();
    xcb_set_selection_owner(conn_, owner_, atoms_[kSelection], time);
    current = own(xcb_get_selection_owner_reply(conn_, xcb_get_selection_owner(conn_, atoms_[kSelection]), nullptr));
    if (!current || current->owner != owner_) return false;

    xcb_client_message_event_t announce = {};
    announce.response_type = XCB_CLIENT_MESSAGE;
    announce.format = 32;
    announce.window = screen_->root;
    announce.type = atoms_[kManager];
    announce.data.data32[0] = time;
    announce.data.data32[1] = atoms_[kSelection];
    announce.data.data32[2] = owner_;
    xcb_send_event(conn_, 0, screen_->root, XCB_EVENT_MASK_STRUCTURE_NOTIFY, reinterpret_cast<char*>(&announce));
    xcb_flush(conn_);
    return !xcb_connection_has_error(conn_);
}

// ---- events ----

xcb_generic_event_t* XTray::nextEvent() {
    if (queued_.empty()) return xcb_poll_for_event(conn_);
    xcb_generic_event_t* event = queued_.front();
    queued_.pop_front();
    return event;
}

void XTray::process() {
    // Reading a picture waits for the server, and events may come in with the answer: until neither is left.
    for (bool isBusy = true; isBusy;) {
        while (xcb_generic_event_t* event = conn_ ? nextEvent() : nullptr) {
            handle(*event);
            std::free(event);
        }
        isBusy = conn_ && captureDue();
    }
    if (!conn_) return;
    xcb_flush(conn_);
    if (xcb_connection_has_error(conn_)) disconnect();
}

bool XTray::captureDue() {
    bool isAnyDue = false;
    for (const auto& [serial, icon] : icons_) {
        if (!icon->captureAtMs || icon->captureAtMs > nowMs()) continue;
        capture(*icon);
        isAnyDue = true;
    }
    return isAnyDue;
}

int XTray::timeoutMs() const {
    uint64_t next = conn_ ? UINT64_MAX : nextConnectMs_;
    if (!std::getenv("DISPLAY")) next = UINT64_MAX;
    for (const auto& [serial, icon] : icons_)
        if (icon->captureAtMs) next = std::min(next, icon->captureAtMs);
    if (next == UINT64_MAX) return -1;
    uint64_t now = nowMs();
    return next > now ? int(next - now) : 0;
}

void XTray::handle(const xcb_generic_event_t& event) {
    const uint8_t type = event.response_type & 0x7f;
    if (type == damageEvent_ + XCB_DAMAGE_NOTIFY) {
        auto& e = reinterpret_cast<const xcb_damage_notify_event_t&>(event);
        if (XIcon* icon = findByContainer(e.drawable)) scheduleCapture(*icon);
        return;
    }
    switch (type) {
        case XCB_CLIENT_MESSAGE: {
            auto& e = reinterpret_cast<const xcb_client_message_event_t&>(event);
            bool isDock = e.window == owner_ && e.type == atoms_[kOpcode] && e.format == 32 && e.data.data32[1] == kRequestDock;
            if (isDock) dock(e.data.data32[2]);
            break;
        }
        case XCB_DESTROY_NOTIFY: {
            auto& e = reinterpret_cast<const xcb_destroy_notify_event_t&>(event);
            if (XIcon* icon = findByWindow(e.window)) drop(icon->serial);
            break;
        }
        case XCB_REPARENT_NOTIFY: {
            auto& e = reinterpret_cast<const xcb_reparent_notify_event_t&>(event);
            XIcon* icon = findByWindow(e.window);
            if (icon && e.parent != icon->container) drop(icon->serial);
            break;
        }
        case XCB_UNMAP_NOTIFY: {
            auto& e = reinterpret_cast<const xcb_unmap_notify_event_t&>(event);
            XIcon* icon = findByWindow(e.window);
            if (!icon || !icon->isMapped || e.event != e.window) break;
            icon->isMapped = false;
            icon->captureAtMs = 0;
            compositor_.hide(icon->serial);
            break;
        }
        case XCB_MAP_NOTIFY: {
            auto& e = reinterpret_cast<const xcb_map_notify_event_t&>(event);
            XIcon* icon = findByWindow(e.window);
            if (!icon || e.event != e.window) break;
            icon->isMapped = true;
            scheduleCapture(*icon);
            break;
        }
        case XCB_MAP_REQUEST: {
            auto& e = reinterpret_cast<const xcb_map_request_event_t&>(event);
            if (XIcon* icon = findByWindow(e.window)) setMapped(*icon, true);
            break;
        }
        case XCB_CONFIGURE_REQUEST: {
            auto& e = reinterpret_cast<const xcb_configure_request_event_t&>(event);
            XIcon* icon = findByWindow(e.window);
            if (!icon) break;
            resize(*icon, e.value_mask & XCB_CONFIG_WINDOW_WIDTH ? e.width : icon->width,
                   e.value_mask & XCB_CONFIG_WINDOW_HEIGHT ? e.height : icon->height);
            break;
        }
        case XCB_PROPERTY_NOTIFY: {
            auto& e = reinterpret_cast<const xcb_property_notify_event_t&>(event);
            XIcon* icon = findByWindow(e.window);
            if (!icon) break;
            if (e.atom == atoms_[kXembedInfo]) setMapped(*icon, wantsToBeMapped(icon->window));
            if (e.atom == atoms_[kNetWmName] || e.atom == XCB_ATOM_WM_NAME) {
                std::string title = readTitle(icon->window);
                if (title == icon->title) break;
                icon->title = title;
                show(*icon);
            }
            break;
        }
        case XCB_SELECTION_CLEAR: {
            auto& e = reinterpret_cast<const xcb_selection_clear_event_t&>(event);
            if (e.selection == atoms_[kSelection]) disconnect();
            break;
        }
        default:
            break;
    }
}

XIcon* XTray::find(uint64_t serial) const {
    auto it = icons_.find(serial);
    return it == icons_.end() ? nullptr : it->second.get();
}

XIcon* XTray::findByWindow(xcb_window_t window) const {
    for (const auto& [serial, icon] : icons_)
        if (icon->window == window) return icon.get();
    return nullptr;
}

XIcon* XTray::findByContainer(xcb_window_t container) const {
    for (const auto& [serial, icon] : icons_)
        if (icon->container == container) return icon.get();
    return nullptr;
}

// ---- docking ----

void XTray::dock(xcb_window_t window) {
    const xcb_setup_t* setup = xcb_get_setup(conn_);
    bool isOurs = (window & ~setup->resource_id_mask) == setup->resource_id_base;
    if (isOurs || window == screen_->root || icons_.size() >= kMaxIcons || findByWindow(window)) return;

    auto attributes = own(xcb_get_window_attributes_reply(conn_, xcb_get_window_attributes(conn_, window), nullptr));
    auto geometry = own(xcb_get_geometry_reply(conn_, xcb_get_geometry(conn_, window), nullptr));
    if (!attributes || !geometry || attributes->_class != XCB_WINDOW_CLASS_INPUT_OUTPUT) return;
    if (geometry->depth != 24 && geometry->depth != 32) return;

    auto icon = std::make_unique<XIcon>();
    icon->serial = ++lastSerial_;
    icon->window = window;
    icon->depth = geometry->depth;
    // A size that says nothing (1x1, or one no icon has) becomes the smallest.
    auto isIconSize = [](int px) { return px >= kMinIconPx && px <= kUsualIconPx; };
    if (isIconSize(geometry->width) && isIconSize(geometry->height)) {
        icon->width = geometry->width;
        icon->height = geometry->height;
    }
    icon->title = readTitle(window);
    XIcon& added = *icon;
    icons_[added.serial] = std::move(icon);
    if (!embed(added, attributes->visual)) {
        drop(added.serial);
        return;
    }
    setMapped(added, wantsToBeMapped(window));
}

// Its container has the icon's own visual, as a parent-relative background asks for, and a background
// that becomes transparent in the picture.
bool XTray::embed(XIcon& icon, xcb_visualid_t visual) {
    icon.colormap = xcb_generate_id(conn_);
    xcb_create_colormap(conn_, XCB_COLORMAP_ALLOC_NONE, icon.colormap, screen_->root, visual);
    icon.container = xcb_generate_id(conn_);
    const uint32_t values[] = {icon.depth == 32 ? 0 : kBackgroundKey, 0,
                               XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT, icon.colormap};
    xcb_create_window(conn_, icon.depth, icon.container, host_, 0, 0, uint16_t(icon.width), uint16_t(icon.height), 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, visual,
                      XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_EVENT_MASK | XCB_CW_COLORMAP, values);
    xcb_composite_redirect_window(conn_, icon.container, XCB_COMPOSITE_REDIRECT_MANUAL);
    icon.damage = xcb_generate_id(conn_);
    xcb_damage_create(conn_, icon.damage, icon.container, XCB_DAMAGE_REPORT_LEVEL_NON_EMPTY);

    const uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(conn_, icon.window, XCB_CW_EVENT_MASK, &mask);
    // If this program goes away the icon returns to the root unmapped, not as a window on the desktop.
    xcb_xfixes_change_save_set(conn_, XCB_SET_MODE_INSERT, XCB_XFIXES_SAVE_SET_TARGET_ROOT,
                               XCB_XFIXES_SAVE_SET_MAPPING_UNMAP, icon.window);
    xcb_unmap_window(conn_, icon.window);
    auto error = own(xcb_request_check(conn_, xcb_reparent_window_checked(conn_, icon.window, icon.container, 0, 0)));
    if (error) return false;
    resize(icon, icon.width, icon.height);
    xcb_map_window(conn_, icon.container);

    xcb_client_message_event_t notify = {};
    notify.response_type = XCB_CLIENT_MESSAGE;
    notify.format = 32;
    notify.window = icon.window;
    notify.type = atoms_[kXembed];
    notify.data.data32[0] = XCB_CURRENT_TIME;
    notify.data.data32[1] = kEmbeddedNotify;
    notify.data.data32[3] = icon.container;
    xcb_send_event(conn_, 0, icon.window, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<char*>(&notify));
    return true;
}

void XTray::drop(uint64_t serial) {
    XIcon* icon = find(serial);
    if (!icon) return;
    compositor_.hide(serial);
    xcb_xfixes_change_save_set(conn_, XCB_SET_MODE_DELETE, XCB_XFIXES_SAVE_SET_TARGET_ROOT,
                               XCB_XFIXES_SAVE_SET_MAPPING_UNMAP, icon->window);
    if (icon->damage) xcb_damage_destroy(conn_, icon->damage);
    if (icon->container) xcb_destroy_window(conn_, icon->container);
    if (icon->colormap) xcb_free_colormap(conn_, icon->colormap);
    icons_.erase(serial);
}

// XEMBED_MAPPED; an app without the property wants to be seen.
bool XTray::wantsToBeMapped(xcb_window_t window) const {
    auto info = own(xcb_get_property_reply(
        conn_, xcb_get_property(conn_, 0, window, atoms_[kXembedInfo], XCB_GET_PROPERTY_TYPE_ANY, 0, 2), nullptr));
    if (!info || info->format != 32 || info->value_len < 2) return true;
    return static_cast<const uint32_t*>(xcb_get_property_value(info.get()))[1] & kXembedMapped;
}

std::string XTray::readText(xcb_window_t window, xcb_atom_t property) const {
    auto reply = own(xcb_get_property_reply(
        conn_, xcb_get_property(conn_, 0, window, property, XCB_GET_PROPERTY_TYPE_ANY, 0, kTextWords), nullptr));
    if (!reply || reply->format != 8) return {};
    std::string text(static_cast<const char*>(xcb_get_property_value(reply.get())), reply->value_len);
    return reply->type == atoms_[kUtf8String] ? text : toUtf8(text);
}

std::string XTray::readTitle(xcb_window_t window) const {
    for (xcb_atom_t property : {atoms_[kNetWmName], xcb_atom_t(XCB_ATOM_WM_NAME)}) {
        std::string text = readText(window, property);
        if (!text.empty()) return text.c_str();
    }
    // "instance\0class\0"
    std::string names = readText(window, XCB_ATOM_WM_CLASS);
    size_t end = names.find('\0');
    if (end == std::string::npos) return names;
    std::string className = names.substr(end + 1).c_str();
    return className.empty() ? names.c_str() : className;
}

// ---- the icon's window ----

void XTray::setMapped(XIcon& icon, bool isMapped) {
    if (icon.isMapped == isMapped) return;
    icon.isMapped = isMapped;
    if (isMapped) {
        xcb_map_window(conn_, icon.window);
        scheduleCapture(icon);
        return;
    }
    xcb_unmap_window(conn_, icon.window);
    icon.captureAtMs = 0;
    compositor_.hide(icon.serial);
}

void XTray::resize(XIcon& icon, int width, int height) {
    icon.width = std::clamp(width, kMinIconPx, kMaxIconPx);
    icon.height = std::clamp(height, kMinIconPx, kMaxIconPx);
    const uint32_t size[] = {uint32_t(icon.width), uint32_t(icon.height)};
    xcb_configure_window(conn_, icon.container, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
    const uint32_t place[] = {0, 0, size[0], size[1], 0};
    xcb_configure_window(conn_, icon.window,
                         XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH |
                             XCB_CONFIG_WINDOW_HEIGHT | XCB_CONFIG_WINDOW_BORDER_WIDTH,
                         place);
    if (icon.isMapped) scheduleCapture(icon);
}

void XTray::scheduleCapture(XIcon& icon) {
    if (icon.isMapped && !icon.captureAtMs) icon.captureAtMs = nowMs() + kCaptureDelayMs;
}

void XTray::capture(XIcon& icon) {
    icon.captureAtMs = 0;
    xcb_damage_subtract(conn_, icon.damage, XCB_NONE, XCB_NONE);  // before reading: what comes next is news
    Icon pixels = readPixels(icon);
    bool isShown = compositor_.isShown(icon.serial);
    bool isSame = pixels.width == icon.pixels.width && pixels.height == icon.pixels.height && pixels.bytes == icon.pixels.bytes;
    if (isSame && isShown) return;
    icon.pixels = std::move(pixels);
    show(icon);
}

Icon XTray::readPixels(const XIcon& icon) const {
    // A window's pixmap changes with its size: named for each picture.
    xcb_pixmap_t pixmap = xcb_generate_id(conn_);
    xcb_composite_name_window_pixmap(conn_, icon.container, pixmap);
    auto image = own(xcb_get_image_reply(
        conn_, xcb_get_image(conn_, XCB_IMAGE_FORMAT_Z_PIXMAP, pixmap, 0, 0, uint16_t(icon.width), uint16_t(icon.height), ~0u),
        nullptr));
    xcb_free_pixmap(conn_, pixmap);
    size_t size = size_t(icon.width) * icon.height * 4;
    if (!image || size_t(xcb_get_image_data_length(image.get())) < size) return {};
    return toIcon(xcb_get_image_data(image.get()), icon.width, icon.height, icon.depth == 32);
}

void XTray::show(const XIcon& icon) {
    if (!icon.isMapped) return;
    ShownItem item;
    item.title = icon.title;
    item.icon = icon.pixels;
    compositor_.show(icon.serial, item);
}

void XTray::showAll() {
    for (const auto& [serial, icon] : icons_) show(*icon);
}

}  // namespace pctray
