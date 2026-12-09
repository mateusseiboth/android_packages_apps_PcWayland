// The pictures of a notification, read here because Android cannot see the container's files: the app's
// icon (app_icon) and the image (image-data, else image-path), each a theme name, a path or a file:// URI.
#include <cstdlib>

#include "icon_files.h"
#include "notifications.h"

namespace pcnotify {
namespace {

constexpr char kFileScheme[] = "file://";

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// file:///home/u/a%20b.png is /home/u/a b.png; a URI with a host other than the local one is no path.
std::string pathOfUri(const std::string& uri) {
    std::string rest = uri.substr(sizeof kFileScheme - 1);
    if (rest.rfind("localhost/", 0) == 0) rest.erase(0, sizeof "localhost" - 1);
    if (rest.empty() || rest[0] != '/') return {};
    std::string path;
    for (size_t i = 0; i < rest.size(); i++) {
        bool isEscape = rest[i] == '%' && i + 2 < rest.size() && hexValue(rest[i + 1]) >= 0 && hexValue(rest[i + 2]) >= 0;
        if (!isEscape) {
            path += rest[i];
            continue;
        }
        path += char(hexValue(rest[i + 1]) * 16 + hexValue(rest[i + 2]));
        i += 2;
    }
    return path;
}

std::string nameOrPathOf(const std::string& nameOrUri) {
    if (nameOrUri.rfind(kFileScheme, 0) == 0) return pathOfUri(nameOrUri);
    return nameOrUri;
}

}  // namespace

Icon iconOf(const std::string& nameOrUri) {
    std::string name = nameOrPathOf(nameOrUri);
    if (name.empty()) return Icon{};
    std::string path = pctray::findIconFile(name, "");
    return path.empty() ? Icon{} : pctray::readIconFile(path);
}

// The spec's order: image-data, then image-path (app_icon is the app's icon, sent apart).
Icon imageOf(const Notification& n) {
    if (n.image.format != pctray::kIconNone) return n.image;
    return iconOf(n.imagePath);
}

const char* formatNameOf(const Icon& icon) {
    static const std::map<uint32_t, const char*> kNames = {
        {pctray::kIconPng, "png"}, {pctray::kIconSvg, "svg"}, {pctray::kIconArgb32, "argb32"}};
    auto name = kNames.find(icon.format);
    return name == kNames.end() ? nullptr : name->second;
}

}  // namespace pcnotify
