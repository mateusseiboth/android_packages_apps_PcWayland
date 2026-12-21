#include "values.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "json.h"

namespace pcportal {

bool parseAccent(const std::string& hex, Rgb& out) {
    if (hex.size() != 7 || hex[0] != '#') return false;
    if (hex.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return false;
    auto part = [&hex](size_t at) { return double(std::strtoul(hex.substr(at, 2).c_str(), nullptr, 16)) / 255.0; };
    out = {part(1), part(3), part(5)};
    return true;
}

namespace {

void appendUtf8(std::string& out, uint32_t code) {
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

// One string at text[i] (after its opening quote); false when it is broken.
bool readString(const std::string& text, size_t& i, std::string& out) {
    static const std::map<char, char> kSimple = {
        {'"', '"'}, {'\\', '\\'}, {'/', '/'}, {'b', '\b'}, {'f', '\f'}, {'n', '\n'}, {'r', '\r'}, {'t', '\t'},
    };
    while (i < text.size() && text[i] != '"') {
        char c = text[i++];
        if (c != '\\') {
            out += c;
            continue;
        }
        if (i >= text.size()) return false;
        char e = text[i++];
        auto simple = kSimple.find(e);
        if (simple != kSimple.end()) {
            out += simple->second;
            continue;
        }
        if (e != 'u' || i + 4 > text.size()) return false;
        appendUtf8(out, uint32_t(std::strtoul(text.substr(i, 4).c_str(), nullptr, 16)));
        i += 4;
    }
    return i++ < text.size();
}

void skipSpaces(const std::string& text, size_t& i) {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\n' || text[i] == '\t' || text[i] == '\r')) i++;
}

}  // namespace

std::vector<std::string> parseStringList(const std::string& json) {
    std::vector<std::string> out;
    size_t i = 0;
    skipSpaces(json, i);
    if (i >= json.size() || json[i++] != '[') return {};
    skipSpaces(json, i);
    if (i < json.size() && json[i] == ']') return out;
    for (;;) {
        skipSpaces(json, i);
        std::string item;
        if (i >= json.size() || json[i++] != '"' || !readString(json, i, item)) return {};
        out.push_back(std::move(item));
        skipSpaces(json, i);
        if (i < json.size() && json[i] == ',') {
            i++;
            continue;
        }
        return i < json.size() && json[i] == ']' ? out : std::vector<std::string>{};
    }
}

std::string writeStringList(const std::vector<std::string>& values) {
    std::string out = "[";
    for (const std::string& value : values) out += (out.size() > 1 ? "," : "") + pcnotify::quoted(value);
    return out + "]";
}

std::string fileUriOf(const std::string& path) {
    std::string out = "file://";
    for (unsigned char c : path) {
        bool isPlain = std::isalnum(c) || c == '/' || c == '-' || c == '.' || c == '_' || c == '~';
        if (isPlain) {
            out += char(c);
            continue;
        }
        char code[4];
        std::snprintf(code, sizeof code, "%%%02X", c);
        out += code;
    }
    return out;
}

bool isNamespaceWanted(const std::vector<std::string>& wanted, const std::string& space) {
    if (wanted.empty()) return true;
    return std::any_of(wanted.begin(), wanted.end(), [&space](const std::string& w) {
        if (w.empty()) return true;
        if (w.back() != '*') return w == space;
        return space.compare(0, w.size() - 1, w, 0, w.size() - 1) == 0;
    });
}

std::string chooseApplication(const std::vector<std::string>& choices) {
    bool hasAndroid = std::find(choices.begin(), choices.end(), kAndroidAppId) != choices.end();
    if (hasAndroid || choices.empty()) return kAndroidAppId;
    return choices.front();
}

}  // namespace pcportal
