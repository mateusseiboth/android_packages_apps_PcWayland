// The file of a named tray icon, from the app's own folder (IconThemePath) or the container's icon
// themes, Flatpak's exported icons included. Lookups are cached: an app may announce a new icon often.
#include <dirent.h>
#include <sys/stat.h>

#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "tray.h"

namespace pctray {
namespace {

const char* const kThemes[] = {"hicolor", "Adwaita", "breeze", "breeze-dark", "gnome", "Papirus"};
const char* const kSizes[] = {"scalable", "48x48", "64x64", "32x32", "24x24", "22x22", "96x96", "128x128", "256x256", "16x16"};
const char* const kContexts[] = {"status", "apps", "panel", "devices", "actions", "categories"};
constexpr size_t kMaxPaths = 64;
const char* const kExtensions[] = {".svg", ".png"};

bool isFile(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
           size_t(st.st_size) <= kMaxIconBytes;
}

bool hasSuffix(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string environmentOr(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return value && *value ? value : fallback;
}

std::vector<std::string> split(const std::string& text, char separator) {
    std::vector<std::string> out;
    std::stringstream stream(text);
    for (std::string part; std::getline(stream, part, separator);)
        if (!part.empty()) out.push_back(part);
    return out;
}

// Where icon themes live: the XDG data folders and Flatpak's exports (the system's, the container's user
// installation in FLATPAK_USER_DIR, and the default user one).
std::vector<std::string> iconBases() {
    std::string home = environmentOr("HOME", "/root");
    std::vector<std::string> data = {environmentOr("XDG_DATA_HOME", home + "/.local/share")};
    for (const std::string& dir : split(environmentOr("XDG_DATA_DIRS", "/usr/local/share:/usr/share"), ':')) data.push_back(dir);
    data.push_back("/var/lib/flatpak/exports/share");
    data.push_back(environmentOr("FLATPAK_USER_DIR", home + "/.local/share/flatpak") + "/exports/share");
    data.push_back(home + "/.local/share/flatpak/exports/share");
    std::vector<std::string> bases;
    for (const std::string& dir : data) bases.push_back(dir + "/icons");
    return bases;
}

std::string findInThemeDir(const std::string& base, const std::string& name) {
    for (const char* theme : kThemes)
        for (const char* size : kSizes)
            for (const char* context : kContexts)
                for (const char* ext : kExtensions) {
                    std::string path = base + "/" + theme + "/" + size + "/" + context + "/" + name + ext;
                    if (isFile(path)) return path;
                }
    return {};
}

std::string findFlat(const std::string& dir, const std::string& name) {
    for (const char* ext : kExtensions)
        if (isFile(dir + "/" + name + ext)) return dir + "/" + name + ext;
    return {};
}

// A path as the app gave it and, for one in the home, as each Flatpak app would mean it: an app with a
// home of its own (--persist=., like Steam's) sees ~/.var/app/<id> as the home.
std::vector<std::string> pathsOf(const std::string& path) {
    std::vector<std::string> paths = {path};
    std::string home = environmentOr("HOME", "/root") + "/";
    if (path.rfind(home, 0) != 0) return paths;
    std::string apps = home + ".var/app";
    DIR* dir = opendir(apps.c_str());
    if (!dir) return paths;
    while (const dirent* entry = readdir(dir))
        if (entry->d_name[0] != '.' && paths.size() < kMaxPaths)
            paths.push_back(apps + "/" + entry->d_name + "/" + path.substr(home.size()));
    closedir(dir);
    return paths;
}

std::string findAbsolute(const std::string& path) {
    if (path[0] != '/') return {};
    for (const std::string& candidate : pathsOf(path))
        if (isFile(candidate)) return candidate;
    return {};
}

std::string findIconFile(const std::string& name, const std::string& themePath) {
    if (name.find('/') != std::string::npos) return findAbsolute(name);
    static std::map<std::string, std::string> cache;
    std::string cacheKey = themePath + '\n' + name;
    if (auto it = cache.find(cacheKey); it != cache.end()) return it->second;

    std::string found;
    if (!themePath.empty())
        for (const std::string& path : pathsOf(themePath)) {
            if (found.empty()) found = findFlat(path, name);
            if (found.empty()) found = findInThemeDir(path, name);
        }
    for (const std::string& base : iconBases())
        if (found.empty()) found = findInThemeDir(base, name);
    if (found.empty()) found = findFlat("/usr/share/pixmaps", name);
    if (cache.size() > 256) cache.clear();
    cache[cacheKey] = found;
    return found;
}

Icon readIconFile(const std::string& path) {
    Icon icon;
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty() || bytes.size() > kMaxIconBytes) return icon;
    icon.format = hasSuffix(path, ".svg") ? kIconSvg : kIconPng;
    icon.bytes = std::move(bytes);
    return icon;
}

}  // namespace

Icon resolveIcon(const Item& item) {
    bool wantsAttention = item.status == kStatusNeedsAttention;
    const std::string& name =
        wantsAttention && !item.attentionIconName.empty() ? item.attentionIconName : item.iconName;
    const Icon& pixmap =
        wantsAttention && item.attentionPixmap.format != kIconNone ? item.attentionPixmap : item.pixmap;
    if (!name.empty()) {
        std::string path = findIconFile(name, item.iconThemePath);
        if (!path.empty()) {
            Icon icon = readIconFile(path);
            if (icon.format != kIconNone) return icon;
        }
    }
    return pixmap;
}

}  // namespace pctray
