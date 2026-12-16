// org.freedesktop.impl.portal.Screenshot: Android captures the screen into the shared home
// (~/Pictures/Screenshots) and the app gets the file. Without a dialog: interactive asks the same.
#include <cstdlib>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Screenshot";
constexpr uint32_t kVersion = 1;

int writeUri(sd_bus_message* reply, const Fields& answer) {
    std::vector<std::string> paths = parseStringList(textOf(answer, "paths"));
    if (paths.empty()) return 0;
    return appendEntry(reply, "uri", "s", fileUriOf(paths.front()).c_str());
}

int onScreenshot(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& portal = *static_cast<Portal*>(userdata);
    const char *handle = nullptr, *appId = nullptr, *parent = nullptr;
    int r = sd_bus_message_read(m, "oss", &handle, &appId, &parent);
    if (r >= 0) r = readOptions(m, {});
    if (r < 0) return r;
    const char* home = std::getenv("PC_STORAGE");
    if (!home || !*home) home = std::getenv("HOME");
    uint64_t id = portal.nextId();
    JsonObject line;
    line.text("type", "portal.screenshot").number("id", int64_t(id)).text("home", home ? home : "");
    return portal.ask(m, handle, id, line, writeUri);
}

int onVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kVersion);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Screenshot", "ossa{sv}", "ua{sv}", onScreenshot, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("version", "u", onVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addScreenshot(Portal& portal) { return portal.addInterface(kInterface, kVtable, &portal); }

}  // namespace pcportal
