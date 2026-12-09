// The bridge's JSON (packages/apps/PcWayland/BRIDGE.md): the objects pc-notifications writes, and the
// flat ones it reads back from Android.
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace pcnotify {

// "text" with JSON's escapes, in quotes. D-Bus strings are valid UTF-8, so bytes pass as they are.
std::string quoted(const std::string& text);

// An object built member by member; line() ends it and adds the newline.
class JsonObject {
public:
    JsonObject& text(const char* key, const std::string& value);
    JsonObject& number(const char* key, int64_t value);
    JsonObject& flag(const char* key, bool value);
    JsonObject& raw(const char* key, const std::string& json);  // an object or array already written
    std::string object() const { return out_ + "}"; }
    std::string line() const { return object() + "\n"; }

private:
    JsonObject& key(const char* name);
    std::string out_ = "{";
};

// A line from Android: its top-level members, strings unescaped, any other value as its JSON text (a
// number, true, an array as written). Empty when the line is not an object.
using Fields = std::map<std::string, std::string>;
Fields parseFields(const std::string& line);

}  // namespace pcnotify
