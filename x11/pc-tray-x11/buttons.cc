// Clicks and the wheel: from pc_tray_v1's events to the X server's buttons.
#include <xcb/xtest.h>

#include <algorithm>
#include <cstdlib>
#include <memory>

#include "xtray.h"

namespace pctray {
namespace {

constexpr int kWheelNotch = 120;
constexpr int kMaxNotches = 10;
constexpr int kMaxTreeDepth = 4;
constexpr uint8_t kWheelButtons[2][2] = {{4, 5}, {6, 7}};  // up, down; left, right

struct Free {
    void operator()(void* p) const { std::free(p); }
};

}  // namespace

void XTray::onScroll(uint64_t serial, int32_t delta, bool isHorizontal) {
    XIcon* icon = find(serial);
    if (!icon) return;
    int& rest = icon->scrollRest[isHorizontal];
    rest = std::clamp(rest + delta, -kWheelNotch * kMaxNotches, kWheelNotch * kMaxNotches);
    int notches = rest / kWheelNotch;
    rest %= kWheelNotch;
    if (notches) click(serial, kWheelButtons[isHorizontal][notches < 0], std::abs(notches));
}

void XTray::click(uint64_t serial, uint8_t button, int count) {
    XIcon* icon = find(serial);
    if (!conn_ || !icon || !icon->isMapped) return;
    std::unique_ptr<xcb_query_pointer_reply_t, Free> pointer(
        xcb_query_pointer_reply(conn_, xcb_query_pointer(conn_, screen_->root), nullptr));
    if (!pointer) return;
    const int x = pointer->root_x, y = pointer->root_y;
    if (xcb_window_t target = findButtonTarget(*icon)) sendButton(*icon, target, button, x, y, count);
    else fakeButton(*icon, button, x, y, count);
    xcb_flush(conn_);
}

// The innermost window under the icon's middle that takes core button events; 0 when none does (an app
// that listens to XInput 2 does not see events sent by other programs).
xcb_window_t XTray::findButtonTarget(const XIcon& icon) const {
    xcb_window_t at = icon.window, target = 0;
    for (int depth = 0; depth < kMaxTreeDepth && at; depth++) {
        std::unique_ptr<xcb_get_window_attributes_reply_t, Free> attributes(
            xcb_get_window_attributes_reply(conn_, xcb_get_window_attributes(conn_, at), nullptr));
        if (attributes && attributes->all_event_masks & XCB_EVENT_MASK_BUTTON_PRESS) target = at;
        std::unique_ptr<xcb_translate_coordinates_reply_t, Free> inside(xcb_translate_coordinates_reply(
            conn_,
            xcb_translate_coordinates(conn_, icon.container, at, int16_t(icon.width / 2), int16_t(icon.height / 2)), nullptr));
        at = inside ? inside->child : 0;
    }
    return target;
}

// Told that the click is where the X pointer is, where an app opens its menu.
void XTray::sendButton(const XIcon& icon, xcb_window_t target, uint8_t button, int x, int y, int count) {
    xcb_button_press_event_t event = {};
    event.detail = button;
    event.time = serverTime();
    event.root = screen_->root;
    event.event = target;
    event.root_x = int16_t(x);
    event.root_y = int16_t(y);
    event.event_x = int16_t(icon.width / 2);
    event.event_y = int16_t(icon.height / 2);
    event.same_screen = 1;
    const uint16_t pressed = uint16_t(button <= 5 ? XCB_BUTTON_MASK_1 << (button - 1) : 0);
    for (int i = 0; i < count; i++) {
        event.response_type = XCB_BUTTON_PRESS;
        event.state = 0;
        xcb_send_event(conn_, 0, target, XCB_EVENT_MASK_BUTTON_PRESS, reinterpret_cast<char*>(&event));
        event.response_type = XCB_BUTTON_RELEASE;
        event.state = pressed;
        xcb_send_event(conn_, 0, target, XCB_EVENT_MASK_BUTTON_RELEASE, reinterpret_cast<char*>(&event));
    }
}

// A real click: the host and the icon come to the front, and the X pointer goes there and back to x, y.
void XTray::fakeButton(const XIcon& icon, uint8_t button, int x, int y, int count) {
    // Out of the window manager's hands, or it would not be raised.
    const uint32_t overrideRedirect = 1;
    const uint32_t above = XCB_STACK_MODE_ABOVE, below = XCB_STACK_MODE_BELOW;
    xcb_change_window_attributes(conn_, host_, XCB_CW_OVERRIDE_REDIRECT, &overrideRedirect);
    xcb_configure_window(conn_, icon.container, XCB_CONFIG_WINDOW_STACK_MODE, &above);
    xcb_configure_window(conn_, host_, XCB_CONFIG_WINDOW_STACK_MODE, &above);
    auto move = [this](int toX, int toY) {
        xcb_test_fake_input(conn_, XCB_MOTION_NOTIFY, 0, XCB_CURRENT_TIME, screen_->root, int16_t(toX), int16_t(toY), 0);
    };
    move(icon.width / 2, icon.height / 2);
    for (int i = 0; i < count; i++) {
        xcb_test_fake_input(conn_, XCB_BUTTON_PRESS, button, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
        xcb_test_fake_input(conn_, XCB_BUTTON_RELEASE, button, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    }
    move(x, y);
    xcb_configure_window(conn_, host_, XCB_CONFIG_WINDOW_STACK_MODE, &below);
}

}  // namespace pctray
