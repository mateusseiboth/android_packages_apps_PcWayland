// org.freedesktop.impl.portal.Background: Linux apps may always run in the background here, as they did before the
// portal existed. With this backend xdg-desktop-portal serves the Background portal: RequestBackground is allowed
// (always for apps outside Flatpak; a Flatpak app unless its permission says otherwise, Access asking when it says
// "ask"), and the frontend itself writes or removes the autostart file (~/.config/autostart/<app id>.desktop).
// Nothing in the session runs those files yet: that is pc-containerd's session start (PcTerminal).
// NotifyBackground, the frontend's question about a Flatpak app running without windows, answers "allow" without a
// dialog. GetAppState knows no windows: every app reads as background, which only leads to that silent answer.
#include <cstdio>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Background";
constexpr uint32_t kResultAllow = 1;

int onGetAppState(sd_bus_message* m, void*, sd_bus_error*) {
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_append(reply, "a{sv}", 0u);
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int onNotifyBackground(sd_bus_message* m, void*, sd_bus_error*) {
    const char *handle = nullptr, *appId = nullptr, *name = nullptr;
    int r = sd_bus_message_read(m, "oss", &handle, &appId, &name);
    if (r < 0) return r;
    return Portal::replyNow(m, kResponseOk, [](sd_bus_message* reply, const Fields&) {
        return appendEntry(reply, "result", "u", kResultAllow);
    });
}

// Deprecated: the frontends that still call it (before 1.17) get "not enabled", and no file is written.
int onEnableAutostart(sd_bus_message* m, void*, sd_bus_error*) {
    std::fprintf(stderr, "pc-portal: EnableAutostart is not supported\n");
    return sd_bus_reply_method_return(m, "b", 0);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetAppState", "", "a{sv}", onGetAppState, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("NotifyBackground", "oss", "ua{sv}", onNotifyBackground, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EnableAutostart", "sbasu", "b", onEnableAutostart, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("RunningApplicationsChanged", "", 0),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addBackground(Portal& portal) { return portal.addInterface(kInterface, kVtable, &portal); }

}  // namespace pcportal
