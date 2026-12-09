// org.freedesktop.impl.portal.AppChooser, which xdg-desktop-portal's OpenURI asks when no app is the
// default for a link or file (or the app asks to choose): without a dialog, the bundle's "Android" entry
// (share/applications/capivaos-android.desktop, xdg-open), so the link or file opens in Android.
#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.AppChooser";

int onChooseApplication(sd_bus_message* m, void*, sd_bus_error*) {
    const char *handle = nullptr, *appId = nullptr, *parent = nullptr;
    char** offered = nullptr;
    int r = sd_bus_message_read(m, "oss", &handle, &appId, &parent);
    if (r >= 0) r = sd_bus_message_read_strv(m, &offered);
    if (r < 0) return r;
    std::vector<std::string> choices;
    for (char** c = offered; c && *c; c++) {
        choices.emplace_back(*c);
        free(*c);
    }
    free(offered);
    std::string choice = chooseApplication(choices);
    return Portal::replyNow(m, kResponseOk, [&choice](sd_bus_message* reply, const Fields&) {
        return appendEntry(reply, "choice", "s", choice.c_str());
    });
}

int onUpdateChoices(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, ""); }

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ChooseApplication", "ossasa{sv}", "ua{sv}", onChooseApplication, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("UpdateChoices", "oas", "", onUpdateChoices, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addAppChooser(Portal& portal) { return portal.addInterface(kInterface, kVtable, &portal); }

}  // namespace pcportal
