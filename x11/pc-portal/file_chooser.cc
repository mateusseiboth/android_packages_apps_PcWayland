// org.freedesktop.impl.portal.FileChooser: Android's document picker. Android answers with paths in the
// shared home (/home/<user> is the person's storage; other documents are copied into it first), which go
// back as file:// URIs.
#include <cstdlib>
#include <cstring>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.FileChooser";
constexpr uint32_t kFilterMime = 1;

// The mime types of filters (a(sa(us)), or one (sa(us))). A filter with only globs takes any file: the
// picker filters by type alone.
struct Types {
    std::vector<std::string> mimes;
    bool isAny = false;
};

int readFilter(sd_bus_message* m, Types& types) {
    int r = sd_bus_message_enter_container(m, 'r', "sa(us)");
    const char* name = nullptr;
    if (r >= 0) r = sd_bus_message_read(m, "s", &name);
    if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "(us)");
    if (r < 0) return r;
    bool hasMime = false;
    uint32_t kind = 0;
    const char* pattern = nullptr;
    while ((r = sd_bus_message_read(m, "(us)", &kind, &pattern)) > 0) {
        if (kind != kFilterMime) continue;
        types.mimes.emplace_back(pattern);
        hasMime = true;
    }
    if (r < 0) return r;
    types.isAny = types.isAny || !hasMime;
    if ((r = sd_bus_message_exit_container(m)) < 0) return r;
    return sd_bus_message_exit_container(m);
}

int readFilters(sd_bus_message* m, Types& types) {
    int r = sd_bus_message_enter_container(m, 'v', "a(sa(us))");
    if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "(sa(us))");
    if (r < 0) return r;
    while ((r = sd_bus_message_at_end(m, false)) == 0) {
        if ((r = readFilter(m, types)) < 0) return r;
    }
    if (r < 0) return r;
    if ((r = sd_bus_message_exit_container(m)) < 0) return r;
    return sd_bus_message_exit_container(m);
}

int readCurrentFilter(sd_bus_message* m, Types& types) {
    int r = sd_bus_message_enter_container(m, 'v', "(sa(us))");
    if (r >= 0) r = readFilter(m, types);
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

std::string typesJsonOf(const Types& types) {
    std::string json = "[";
    if (types.isAny || types.mimes.empty()) return "[\"*/*\"]";
    for (const std::string& mime : types.mimes) json += (json.size() > 1 ? "," : "") + pcnotify::quoted(mime);
    return json + "]";
}

int writeUris(sd_bus_message* reply, const Fields& answer) {
    std::vector<std::string> uris;
    for (const std::string& path : parseStringList(textOf(answer, "paths"))) uris.push_back(fileUriOf(path));
    return appendStringsEntry(reply, "uris", uris);
}

std::string home() {
    // Where Android's files are: PC_STORAGE (pc-containerd), the home when it is not set.
    const char* value = std::getenv("PC_STORAGE");
    if (!value || !*value) value = std::getenv("HOME");
    return value ? value : "";
}

struct Call {
    const char* handle = nullptr;
    const char* title = nullptr;
};

int readCall(sd_bus_message* m, Call& call) {
    const char *appId = nullptr, *parent = nullptr;
    return sd_bus_message_read(m, "osss", &call.handle, &appId, &parent, &call.title);
}

int onOpenFile(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& portal = *static_cast<Portal*>(userdata);
    Call call;
    int isMultiple = 0, isDirectory = 0;
    Types types;
    int r = readCall(m, call);
    if (r >= 0) r = readOptions(m, {
        {"multiple", [&](sd_bus_message* v) { return readVariant(v, 'b', &isMultiple); }},
        {"directory", [&](sd_bus_message* v) { return readVariant(v, 'b', &isDirectory); }},
        {"filters", [&](sd_bus_message* v) { return readFilters(v, types); }},
    });
    if (r < 0) return r;
    uint64_t id = portal.nextId();
    JsonObject line;
    line.text("type", "portal.open_file").number("id", int64_t(id)).text("home", home()).text("title", call.title);
    line.flag("multiple", isMultiple).flag("directory", isDirectory).raw("types", typesJsonOf(types));
    return portal.ask(m, call.handle, id, line, writeUris);
}

// A path as the portal sends it (ay, ended by a NUL byte); another type leaves it empty.
int readPathVariant(sd_bus_message* m, std::string& out) {
    int r = sd_bus_message_enter_container(m, 'v', "ay");
    if (r < 0) {
        int skipped = sd_bus_message_skip(m, "v");
        return skipped < 0 ? skipped : 0;
    }
    const void* bytes = nullptr;
    size_t size = 0;
    if ((r = sd_bus_message_read_array(m, 'y', &bytes, &size)) < 0) return r;
    const char* text = static_cast<const char*>(bytes);
    if (text && size > 0) out.assign(text, strnlen(text, size));
    return sd_bus_message_exit_container(m);
}

// Where the picker opens and the name it offers: saving over a file (current_file, an editor's Save of a file
// it opened) opens in that file's folder with its name, so picking it saves over it.
struct Target {
    std::string folder;
    std::string name;
};

Target targetOf(const std::string& folder, const std::string& file, const char* name) {
    const size_t slash = file.rfind('/');
    if (slash == std::string::npos) return {folder, name};
    return {file.substr(0, slash), *name ? std::string(name) : file.substr(slash + 1)};
}

// The picker makes the file (an empty one) where the person chose; the app then writes it.
int onSaveFile(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& portal = *static_cast<Portal*>(userdata);
    Call call;
    const char* name = "";
    std::string folder, file;
    Types current;
    int r = readCall(m, call);
    if (r >= 0) r = readOptions(m, {
        {"current_name", [&](sd_bus_message* v) { return readVariant(v, 's', &name); }},
        {"current_folder", [&](sd_bus_message* v) { return readPathVariant(v, folder); }},
        {"current_file", [&](sd_bus_message* v) { return readPathVariant(v, file); }},
        {"current_filter", [&](sd_bus_message* v) { return readCurrentFilter(v, current); }},
    });
    if (r < 0) return r;
    const Target target = targetOf(folder, file, name);
    uint64_t id = portal.nextId();
    JsonObject line;
    line.text("type", "portal.save_file").number("id", int64_t(id)).text("home", home()).text("title", call.title);
    line.text("name", target.name).text("folder", target.folder);
    line.text("mime", current.mimes.empty() ? "" : current.mimes.front());
    return portal.ask(m, call.handle, id, line, writeUris);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("OpenFile", "osssa{sv}", "ua{sv}", onOpenFile, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SaveFile", "osssa{sv}", "ua{sv}", onSaveFile, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

}  // namespace

int addFileChooser(Portal& portal) { return portal.addInterface(kInterface, kVtable, &portal); }

}  // namespace pcportal
