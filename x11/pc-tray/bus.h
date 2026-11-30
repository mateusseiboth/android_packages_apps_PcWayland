// Small sd-bus helpers shared by the watcher and the menu.
#pragma once

#include <systemd/sd-bus.h>

#include <cstdint>
#include <cstring>
#include <string>

namespace pctray {

// Async replies and signal matches carry the item's serial, never a pointer: an item removed while a
// call is in flight is simply not found.
inline void* userdataOf(uint64_t serial) { return reinterpret_cast<void*>(uintptr_t(serial)); }
inline uint64_t serialOf(void* userdata) { return uint64_t(reinterpret_cast<uintptr_t>(userdata)); }

inline int readString(sd_bus_message* m, std::string& out) {
    const char* s = nullptr;
    int r = sd_bus_message_read(m, "s", &s);
    if (r >= 0) out = s ? s : "";
    return r;
}

inline int readObjectPath(sd_bus_message* m, std::string& out) {
    const char* s = nullptr;
    int r = sd_bus_message_read(m, "o", &s);
    if (r >= 0) out = s ? s : "";
    return r;
}

// Reads a variant with `read` when it holds `signature`, else skips it: apps send odd types.
template <typename F>
int readVariant(sd_bus_message* m, const char* signature, F read) {
    char type = 0;
    const char* contents = nullptr;
    int r = sd_bus_message_peek_type(m, &type, &contents);
    if (r <= 0 || type != 'v' || !contents || std::strcmp(contents, signature) != 0) return sd_bus_message_skip(m, "v");
    r = sd_bus_message_enter_container(m, 'v', signature);
    if (r < 0) return r;
    if (read(m) < 0) return -1;
    return sd_bus_message_exit_container(m);
}

}  // namespace pctray
