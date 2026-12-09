#include "json.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pcnotify {

std::string quoted(const std::string& text) {
    static const std::map<char, const char*> kEscapes = {
        {'"', "\\\""}, {'\\', "\\\\"}, {'\n', "\\n"}, {'\r', "\\r"}, {'\t', "\\t"},
    };
    std::string out = "\"";
    for (char c : text) {
        auto escape = kEscapes.find(c);
        if (escape != kEscapes.end()) {
            out += escape->second;
            continue;
        }
        if (static_cast<unsigned char>(c) >= 0x20) {
            out += c;
            continue;
        }
        char code[8];
        std::snprintf(code, sizeof code, "\\u%04x", unsigned(static_cast<unsigned char>(c)));
        out += code;
    }
    return out + "\"";
}

JsonObject& JsonObject::key(const char* name) {
    if (out_.size() > 1) out_ += ',';
    out_ += quoted(name) + ":";
    return *this;
}

JsonObject& JsonObject::text(const char* name, const std::string& value) {
    key(name).out_ += quoted(value);
    return *this;
}

JsonObject& JsonObject::number(const char* name, int64_t value) {
    key(name).out_ += std::to_string(value);
    return *this;
}

JsonObject& JsonObject::flag(const char* name, bool value) {
    key(name).out_ += value ? "true" : "false";
    return *this;
}

JsonObject& JsonObject::raw(const char* name, const std::string& json) {
    key(name).out_ += json;
    return *this;
}

namespace {

class Reader {
public:
    explicit Reader(const std::string& text) : s_(text) {}

    void skipSpaces() {
        while (i_ < s_.size() && std::strchr(" \t\r\n", s_[i_])) i_++;
    }
    bool eat(char c) {
        skipSpaces();
        if (i_ >= s_.size() || s_[i_] != c) return false;
        i_++;
        return true;
    }
    bool isAt(char c) {
        skipSpaces();
        return i_ < s_.size() && s_[i_] == c;
    }

    bool string(std::string& out) {
        if (!eat('"')) return false;
        out.clear();
        while (i_ < s_.size() && s_[i_] != '"') {
            char c = s_[i_++];
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= s_.size() || !escape(out)) return false;
        }
        return eat('"');
    }

    // A value that is not a string, as written: a number, true, false, null, an object or an array.
    bool rawValue(std::string& out) {
        skipSpaces();
        size_t start = i_;
        int depth = 0;
        while (i_ < s_.size()) {
            char c = s_[i_];
            if (depth == 0 && std::strchr(",}] \t\r\n", c)) break;
            if (c == '"') {
                std::string ignored;
                if (!string(ignored)) return false;
                continue;
            }
            depth += (c == '{' || c == '[') - (c == '}' || c == ']');
            i_++;
            if (depth == 0 && (c == '}' || c == ']')) break;
        }
        out = s_.substr(start, i_ - start);
        return depth == 0 && !out.empty();
    }

private:
    bool escape(std::string& out) {
        static const std::map<char, char> kSimple = {
            {'"', '"'}, {'\\', '\\'}, {'/', '/'}, {'b', '\b'}, {'f', '\f'}, {'n', '\n'}, {'r', '\r'}, {'t', '\t'},
        };
        char c = s_[i_++];
        auto simple = kSimple.find(c);
        if (simple != kSimple.end()) {
            out += simple->second;
            return true;
        }
        if (c != 'u' || i_ + 4 > s_.size()) return false;
        uint32_t code = uint32_t(std::strtoul(s_.substr(i_, 4).c_str(), nullptr, 16));
        i_ += 4;
        appendUtf8(out, code);
        return true;
    }

    // Our keys and values are ASCII; a surrogate half is kept as it is, which is enough for them.
    static void appendUtf8(std::string& out, uint32_t code) {
        if (code < 0x80) {
            out += char(code);
            return;
        }
        if (code < 0x800) {
            out += char(0xc0 | (code >> 6));
            out += char(0x80 | (code & 0x3f));
            return;
        }
        out += char(0xe0 | (code >> 12));
        out += char(0x80 | ((code >> 6) & 0x3f));
        out += char(0x80 | (code & 0x3f));
    }

    const std::string& s_;
    size_t i_ = 0;
};

}  // namespace

Fields parseFields(const std::string& line) {
    Fields fields;
    Reader reader(line);
    if (!reader.eat('{')) return {};
    if (reader.eat('}')) return fields;
    for (;;) {
        std::string key, value;
        if (!reader.string(key) || !reader.eat(':')) return {};
        bool isRead = reader.isAt('"') ? reader.string(value) : reader.rawValue(value);
        if (!isRead) return {};
        fields[key] = value;
        if (reader.eat(',')) continue;
        return reader.eat('}') ? fields : Fields{};
    }
}

}  // namespace pcnotify
