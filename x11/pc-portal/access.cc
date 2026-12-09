// org.freedesktop.impl.portal.Access: xdg-desktop-portal's permission questions (a screenshot without a
// dialog, the camera, running in the background...) asked in an Android dialog ("portal.access").
#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Access";

int onAccessDialog(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& portal = *static_cast<Portal*>(userdata);
    const char *handle = nullptr, *appId = nullptr, *parent = nullptr, *title = nullptr, *subtitle = nullptr,
               *body = nullptr, *denyLabel = "", *grantLabel = "";
    int r = sd_bus_message_read(m, "osssss", &handle, &appId, &parent, &title, &subtitle, &body);
    if (r >= 0) r = readOptions(m, {
        {"deny_label", [&](sd_bus_message* v) { return readVariant(v, 's', &denyLabel); }},
        {"grant_label", [&](sd_bus_message* v) { return readVariant(v, 's', &grantLabel); }},
    });
    if (r < 0) return r;
    uint64_t id = portal.nextId();
    JsonObject line;
    line.text("type", "portal.access").number("id", int64_t(id)).text("app_id", appId).text("title", title);
    line.text("subtitle", subtitle).text("body", body).text("deny_label", denyLabel).text("grant_label", grantLabel);
    return portal.ask(m, handle, id, line, nullptr);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("AccessDialog", "osssssa{sv}", "ua{sv}", onAccessDialog, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addAccess(Portal& portal) { return portal.addInterface(kInterface, kVtable, &portal); }

}  // namespace pcportal
