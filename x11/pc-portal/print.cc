// org.freedesktop.impl.portal.Print: Android's print framework shows its own dialog (printer, pages,
// copies), so PreparePrint takes the app's settings as they are, and Print sends the PDF the app made to
// Android ("portal.print", the file as an fd).
#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Print";

// The settings and the page setup go back as the app gave them, with a token for Print.
int onPreparePrint(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& portal = *static_cast<Portal*>(userdata);
    const char *handle = nullptr, *appId = nullptr, *parent = nullptr, *title = nullptr;
    int r = sd_bus_message_read(m, "osss", &handle, &appId, &parent, &title);
    if (r < 0) return r;
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_append(reply, "u", kResponseOk);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "{sv}");
    for (const char* key : {"settings", "page-setup"}) {
        if (r >= 0) r = sd_bus_message_open_container(reply, 'e', "sv");
        if (r >= 0) r = sd_bus_message_append(reply, "s", key);
        if (r >= 0) r = sd_bus_message_open_container(reply, 'v', "a{sv}");
        if (r >= 0) r = sd_bus_message_copy(reply, m, false);
        if (r >= 0) r = sd_bus_message_close_container(reply);
        if (r >= 0) r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) r = appendEntry(reply, "token", "u", uint32_t(portal.nextId()));
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int onPrint(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& portal = *static_cast<Portal*>(userdata);
    const char *handle = nullptr, *appId = nullptr, *parent = nullptr, *title = nullptr;
    int fd = -1;
    int r = sd_bus_message_read(m, "osssh", &handle, &appId, &parent, &title, &fd);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    uint64_t id = portal.nextId();
    JsonObject line;
    line.text("type", "portal.print").number("id", int64_t(id)).text("title", title).number("fd", 0).number("fds", 1);
    return portal.ask(m, handle, id, line, nullptr, fd);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("PreparePrint", "osssa{sv}a{sv}a{sv}", "ua{sv}", onPreparePrint, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Print", "osssha{sv}", "ua{sv}", onPrint, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addPrint(Portal& portal) { return portal.addInterface(kInterface, kVtable, &portal); }

}  // namespace pcportal
