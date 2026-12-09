// org.freedesktop.impl.portal.Settings: Android's look as org.freedesktop.appearance (color-scheme,
// accent-color, contrast), sent by Android on hello and whenever it changes ("portal.settings").
#include <cstdlib>
#include <cstring>

#include "portal.h"

namespace pcportal {
namespace {

constexpr char kInterface[] = "org.freedesktop.impl.portal.Settings";
constexpr char kAppearance[] = "org.freedesktop.appearance";
constexpr uint32_t kVersion = 1;

// Until Android speaks: no preference, normal contrast, no accent (apps keep their own).
struct Appearance {
    uint32_t colorScheme = 0;
    uint32_t contrast = 0;
    bool hasAccent = false;
    Rgb accent{};
};

struct Settings {
    Portal& portal;
    Appearance appearance;
};

using KeyWriter = int (*)(sd_bus_message* m, const Appearance& a);

int appendUint(sd_bus_message* m, uint32_t value) {
    int r = sd_bus_message_open_container(m, 'v', "u");
    if (r >= 0) r = sd_bus_message_append(m, "u", value);
    return r < 0 ? r : sd_bus_message_close_container(m);
}

int appendAccent(sd_bus_message* m, const Appearance& a) {
    int r = sd_bus_message_open_container(m, 'v', "(ddd)");
    if (r >= 0) r = sd_bus_message_append(m, "(ddd)", a.accent.r, a.accent.g, a.accent.b);
    return r < 0 ? r : sd_bus_message_close_container(m);
}

struct Key {
    const char* name;
    KeyWriter write;
    bool (*isKnown)(const Appearance& a);
};

const Key kKeys[] = {
    {"color-scheme", [](sd_bus_message* m, const Appearance& a) { return appendUint(m, a.colorScheme); },
     [](const Appearance&) { return true; }},
    {"accent-color", appendAccent, [](const Appearance& a) { return a.hasAccent; }},
    {"contrast", [](sd_bus_message* m, const Appearance& a) { return appendUint(m, a.contrast); },
     [](const Appearance&) { return true; }},
};

const Key* keyOf(const char* name) {
    for (const Key& key : kKeys)
        if (!std::strcmp(key.name, name)) return &key;
    return nullptr;
}

int onReadAll(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto* settings = static_cast<Settings*>(userdata);
    char** wanted = nullptr;
    int r = sd_bus_message_read_strv(m, &wanted);
    if (r < 0) return r;
    std::vector<std::string> spaces;
    for (char** w = wanted; w && *w; w++) {
        spaces.emplace_back(*w);
        free(*w);
    }
    free(wanted);
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "{sa{sv}}");
    if (r >= 0 && isNamespaceWanted(spaces, kAppearance)) {
        r = sd_bus_message_open_container(reply, 'e', "sa{sv}");
        if (r >= 0) r = sd_bus_message_append(reply, "s", kAppearance);
        if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "{sv}");
        for (const Key& key : kKeys) {
            if (r < 0 || !key.isKnown(settings->appearance)) continue;
            r = sd_bus_message_open_container(reply, 'e', "sv");
            if (r >= 0) r = sd_bus_message_append(reply, "s", key.name);
            if (r >= 0) r = key.write(reply, settings->appearance);
            if (r >= 0) r = sd_bus_message_close_container(reply);
        }
        if (r >= 0) r = sd_bus_message_close_container(reply);
        if (r >= 0) r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int onRead(sd_bus_message* m, void* userdata, sd_bus_error* error) {
    auto* settings = static_cast<Settings*>(userdata);
    const char *space = nullptr, *name = nullptr;
    int r = sd_bus_message_read(m, "ss", &space, &name);
    if (r < 0) return r;
    const Key* key = std::strcmp(space, kAppearance) ? nullptr : keyOf(name);
    if (!key || !key->isKnown(settings->appearance))
        return sd_bus_error_setf(error, "org.freedesktop.portal.Error.NotFound", "%s %s is not set", space, name);
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = key->write(reply, settings->appearance);
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int onVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", kVersion);
}

void emitChanged(Settings& settings, const Key& key) {
    sd_bus_message* signal = nullptr;
    int r = sd_bus_message_new_signal(settings.portal.bus(), &signal, kObjectPath, kInterface, "SettingChanged");
    if (r >= 0) r = sd_bus_message_append(signal, "ss", kAppearance, key.name);
    if (r >= 0) r = key.write(signal, settings.appearance);
    if (r >= 0) sd_bus_send(nullptr, signal, nullptr);
    sd_bus_message_unref(signal);
}

Appearance appearanceOf(const Fields& fields) {
    Appearance a;
    a.colorScheme = uint32_t(std::strtoul(textOf(fields, "color_scheme").c_str(), nullptr, 10));
    a.contrast = uint32_t(std::strtoul(textOf(fields, "contrast").c_str(), nullptr, 10));
    a.hasAccent = parseAccent(textOf(fields, "accent"), a.accent);
    return a;
}

bool isSame(const Appearance& a, const Appearance& b, const Key& key) {
    static const std::map<std::string, bool (*)(const Appearance&, const Appearance&)> kCompare = {
        {"color-scheme", [](const Appearance& x, const Appearance& y) { return x.colorScheme == y.colorScheme; }},
        {"contrast", [](const Appearance& x, const Appearance& y) { return x.contrast == y.contrast; }},
        {"accent-color",
         [](const Appearance& x, const Appearance& y) {
             return x.hasAccent == y.hasAccent && x.accent.r == y.accent.r && x.accent.g == y.accent.g &&
                    x.accent.b == y.accent.b;
         }},
    };
    return kCompare.at(key.name)(a, b);
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ReadAll", "as", "a{sa{sv}}", onReadAll, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Read", "ss", "v", onRead, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("SettingChanged", "ssv", 0),
    SD_BUS_PROPERTY("version", "u", onVersion, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END,
};

}  // namespace

// Only what changed is signalled; a key Android stops sending (the accent) keeps its last value.
int addSettings(Portal& portal) {
    static Settings settings{portal, {}};
    portal.onAndroid("portal.settings", [](const Fields& fields) {
        Appearance next = appearanceOf(fields);
        next.hasAccent = next.hasAccent || settings.appearance.hasAccent;
        if (!parseAccent(textOf(fields, "accent"), next.accent)) next.accent = settings.appearance.accent;
        Appearance previous = settings.appearance;
        settings.appearance = next;
        for (const Key& key : kKeys)
            if (key.isKnown(next) && !isSame(previous, next, key)) emitChanged(settings, key);
    });
    return portal.addInterface(kInterface, kVtable, &settings);
}

}  // namespace pcportal
