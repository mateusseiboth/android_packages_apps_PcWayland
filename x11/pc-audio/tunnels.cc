#include "tunnels.h"

#include <spa/utils/json.h>

#include <cstring>
#include <fstream>
#include <iterator>

namespace pcaudio {
namespace {

constexpr char kModulesKey[] = "context.modules";

// One entry of context.modules: its args when it is a pipe tunnel, else nothing.
std::string findTunnelArgs(spa_json& entry) {
    char key[64];
    char name[128] = "";
    const char* value;
    std::string args;
    int len;
    while ((len = spa_json_object_next(&entry, key, sizeof key, &value)) > 0) {
        if (!std::strcmp(key, "name")) spa_json_parse_stringn(value, len, name, sizeof name);
        if (!std::strcmp(key, "args") && spa_json_is_object(value, len)) args.assign(value, spa_json_container_len(&entry, value, len));
    }
    return std::strcmp(name, kPipeTunnelModule) ? std::string() : args;
}

void addTunnelArgs(spa_json& modules, std::vector<std::string>& out) {
    spa_json entry;
    while (spa_json_enter_object(&modules, &entry) > 0) {
        std::string args = findTunnelArgs(entry);
        if (!args.empty()) out.push_back(args);
    }
}

}  // namespace

std::vector<std::string> findPipeTunnelArgs(const std::string& conf) {
    std::vector<std::string> out;
    spa_json top;
    spa_json modules;
    char key[64];
    const char* value;
    int len;
    if (spa_json_begin_object_relax(&top, conf.data(), conf.size()) <= 0) return out;
    while ((len = spa_json_object_next(&top, key, sizeof key, &value)) > 0) {
        if (std::strcmp(key, kModulesKey) || !spa_json_is_array(value, len)) continue;
        spa_json_enter(&top, &modules);
        addTunnelArgs(modules, out);
    }
    return out;
}

std::vector<std::string> readPipeTunnelArgs() {
    std::ifstream file(kAndroidConf);
    return findPipeTunnelArgs(std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()));
}

}  // namespace pcaudio
