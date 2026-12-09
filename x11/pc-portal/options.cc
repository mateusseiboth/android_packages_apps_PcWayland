// Reading portal options (a{sv}) and writing results.
#include <cstdarg>
#include <cstdlib>

#include "portal.h"

namespace pcportal {

int readOptions(sd_bus_message* m, const OptionReaders& readers) {
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char* key = nullptr;
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        auto reader = readers.find(key);
        r = reader == readers.end() ? sd_bus_message_skip(m, "v") : reader->second(m);
        if (r < 0) return r;
        if ((r = sd_bus_message_exit_container(m)) < 0) return r;
    }
    if (r < 0) return r;
    return sd_bus_message_exit_container(m);
}

int readVariant(sd_bus_message* m, char type, void* out) {
    const char contents[2] = {type, 0};
    int r = sd_bus_message_enter_container(m, 'v', contents);
    if (r < 0) {
        int skipped = sd_bus_message_skip(m, "v");  // another type than the spec's: ignored
        return skipped < 0 ? skipped : 0;
    }
    if ((r = sd_bus_message_read_basic(m, type, out)) < 0) return r;
    return sd_bus_message_exit_container(m);
}

int readStringArrayVariant(sd_bus_message* m, std::vector<std::string>& out) {
    int r = sd_bus_message_enter_container(m, 'v', "as");
    if (r < 0) return r;
    char** values = nullptr;
    if ((r = sd_bus_message_read_strv(m, &values)) < 0) return r;
    for (char** v = values; v && *v; v++) {
        out.emplace_back(*v);
        free(*v);
    }
    free(values);
    return sd_bus_message_exit_container(m);
}

// One {sv} entry whose variant holds one value of `type` (a basic type, as sd_bus_message_append takes it).
int appendEntry(sd_bus_message* reply, const char* key, const char* type, ...) {
    int r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r >= 0) r = sd_bus_message_append(reply, "s", key);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'v', type);
    if (r >= 0) {
        va_list ap;
        va_start(ap, type);
        r = sd_bus_message_appendv(reply, type, ap);
        va_end(ap);
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_message_close_container(reply);
    return r;
}

int appendStringsEntry(sd_bus_message* reply, const char* key, const std::vector<std::string>& values) {
    int r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r >= 0) r = sd_bus_message_append(reply, "s", key);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'v', "as");
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "s");
    for (const std::string& value : values) {
        if (r >= 0) r = sd_bus_message_append(reply, "s", value.c_str());
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_message_close_container(reply);
    return r;
}

}  // namespace pcportal
