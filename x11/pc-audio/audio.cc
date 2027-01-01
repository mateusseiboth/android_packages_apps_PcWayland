#include "audio.h"

#include <poll.h>
#include <spa/node/command.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "tunnels.h"

namespace pcaudio {
namespace {

using pcnotify::Fields;
using pcnotify::JsonObject;
using pcnotify::nowMs;
using pcnotify::quoted;

constexpr char kService[] = "audio";
constexpr char kAndroidSink[] = "android";  // the container's default sink (pc-containerd's pipewire.conf.d, tunnels.h)
constexpr char kAndroidMic[] = "android-mic";  // and its default source
constexpr char kAppNodePrefix[] = "android-app-";
constexpr char kSourceNodePrefix[] = "android-in-";  // Android's inputs (audio.device_added, kind source)
constexpr char kAudioDir[] = "/run/pc-wayland/audio/";
constexpr char kTargetKey[] = "target.object";
constexpr char kDefaultSinkKey[] = "default.audio.sink";
constexpr char kStreamClass[] = "Stream/Output/Audio";
// What pipewire-pulse and PipeWire put on a stream of a Flatpak app: its app id, from the sandbox's .flatpak-info.
// Inside the sandbox the pid is another namespace's and the binary is the Flatpak's own, so only this names the app.
constexpr char kFlatpakAppIdKey[] = "pipewire.access.portal.app_id";
constexpr char kPulseIconKey[] = "application.icon_name";
constexpr int kPipeWireRetryMs = 5000;
// A Linux app's player stays this long after its last stream: browsers and games open a stream per sound.
constexpr uint64_t kAppLingerMs = 30000;
// Below Android's sink (3000), so the default stays "Android": device sinks above app sinks.
constexpr int kDevicePriority = 1000;
constexpr int kAppPriority = 1;

std::string valueOf(const Fields& fields, const char* key) {
    auto found = fields.find(key);
    return found == fields.end() ? std::string() : found->second;
}

const char* lookup(const spa_dict* props, const char* key) { return props ? spa_dict_lookup(props, key) : nullptr; }

std::string textOf(const char* value) { return value ? value : ""; }

bool startsWith(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }

bool isOurs(const std::string& target) { return startsWith(target, kAppNodePrefix); }

// A source Android feeds through a microphone pipe: it records for it only while a stream is linked (audio.source).
bool isSourceName(const std::string& name) { return name == kAndroidMic || startsWith(name, kSourceNodePrefix); }

// The default sink's metadata value is JSON, {"name":"android"}.
std::string nameOfDefault(const char* value) {
    std::string text = textOf(value);
    size_t key = text.find("\"name\"");
    size_t open = key == std::string::npos ? key : text.find('"', text.find(':', key) + 1);
    size_t close = open == std::string::npos ? open : text.find('"', open + 1);
    return close == std::string::npos ? std::string() : text.substr(open + 1, close - open - 1);
}

// "FL,FR" from Android becomes ["FL","FR"]; anything but channel names is left out.
std::string positionOf(const std::string& text) {
    std::string out = "[";
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(',', start);
        if (end == std::string::npos) end = text.size();
        std::string name = text.substr(start, end - start);
        bool isName = !name.empty() && name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == std::string::npos;
        if (isName) out += (out.size() > 1 ? "," : "") + quoted(name);
        start = end + 1;
    }
    return out + "]";
}

// SPA-JSON (plain JSON is valid SPA-JSON) for libpipewire-module-pipe-tunnel, as pc-containerd writes the "Android"
// sink: the FIFO Android made, its format, the node's name, and what Linux shows for it. Empty when Android sent a
// pipe outside the audio folder or a format that is not one.
std::string buildArgs(const char* mode, const Fields& fields, const std::string& description, int priority) {
    std::string fifo = valueOf(fields, "fifo");
    std::string node = valueOf(fields, "node");
    long rate = std::strtol(valueOf(fields, "rate").c_str(), nullptr, 10);
    long channels = std::strtol(valueOf(fields, "channels").c_str(), nullptr, 10);
    bool isValid = startsWith(fifo, kAudioDir) && fifo.find("/..") == std::string::npos && !node.empty() && rate >= 8000 &&
                   rate <= 192000 && channels >= 1 && channels <= 8;
    if (!isValid) return "";
    return std::string("{ \"tunnel.mode\": \"") + mode + "\", \"pipe.filename\": " + quoted(fifo) +
           ", \"audio.format\": \"S16LE\", \"audio.rate\": " + std::to_string(rate) +
           ", \"audio.channels\": " + std::to_string(channels) +
           ", \"audio.position\": " + positionOf(valueOf(fields, "position")) + ", \"node.name\": " + quoted(node) +
           ", \"stream.props\": { \"node.description\": " + quoted(description) +
           ", \"priority.session\": " + std::to_string(priority) + " } }";
}

int sooner(int a, int b) { return a < 0 ? b : b < 0 || a < b ? a : b; }

Audio& audioOf(void* data) { return *static_cast<Audio*>(data); }

pw_core_events makeCoreEvents() {
    pw_core_events events{};
    events.version = PW_VERSION_CORE_EVENTS;
    events.error = [](void* data, uint32_t id, int, int res, const char* message) { audioOf(data).onCoreError(id, res, message); };
    events.done = [](void* data, uint32_t id, int seq) { audioOf(data).onCoreDone(id, seq); };
    return events;
}

pw_registry_events makeRegistryEvents() {
    pw_registry_events events{};
    events.version = PW_VERSION_REGISTRY_EVENTS;
    events.global = [](void* data, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* props) {
        audioOf(data).onGlobal(id, type, props);
    };
    events.global_remove = [](void* data, uint32_t id) { audioOf(data).onGlobalRemove(id); };
    return events;
}

pw_node_events makeNodeEvents() {
    pw_node_events events{};
    events.version = PW_VERSION_NODE_EVENTS;
    events.info = [](void* data, const pw_node_info* info) {
        auto* stream = static_cast<Stream*>(data);
        stream->owner->onStreamInfo(*stream, info);
    };
    return events;
}

pw_metadata_events makeMetadataEvents() {
    pw_metadata_events events{};
    events.version = PW_VERSION_METADATA_EVENTS;
    events.property = [](void* data, uint32_t subject, const char* key, const char*, const char* value) {
        audioOf(data).onMetadataProperty(subject, key, value);
        return 0;
    };
    return events;
}

// The module's data is the Module it was loaded for; the Audio is not needed to forget it.
pw_impl_module_events makeModuleEvents() {
    pw_impl_module_events events{};
    events.version = PW_VERSION_IMPL_MODULE_EVENTS;
    events.destroy = [](void* data) {
        auto* module = static_cast<Module*>(data);
        spa_hook_remove(&module->listener);
        module->module = nullptr;
    };
    return events;
}

pw_node_events makeTunnelEvents() {
    pw_node_events events{};
    events.version = PW_VERSION_NODE_EVENTS;
    events.info = [](void* data, const pw_node_info* info) {
        auto* tunnel = static_cast<Tunnel*>(data);
        tunnel->owner->onTunnelInfo(*tunnel, info);
    };
    return events;
}

const pw_core_events kCoreEvents = makeCoreEvents();
const pw_registry_events kRegistryEvents = makeRegistryEvents();
const pw_node_events kNodeEvents = makeNodeEvents();
const pw_node_events kTunnelEvents = makeTunnelEvents();
const pw_metadata_events kMetadataEvents = makeMetadataEvents();
const pw_impl_module_events kModuleEvents = makeModuleEvents();

std::string helloLine() {
    return JsonObject().text("type", "hello").number("version", 1).raw("services", "[\"audio\"]").line();
}

}  // namespace

Audio::Audio() : bridge_([this](const Fields& fields) { onBridgeMessage(fields); }) {
    loop_ = pw_loop_new(nullptr);
    // The bundle's client.conf (PIPEWIRE_CONFIG_DIR, set by the launcher) names the client modules.
    context_ = loop_ ? pw_context_new(loop_, nullptr, 0) : nullptr;
}

Audio::~Audio() {
    disconnectPipeWire();
    if (context_) pw_context_destroy(context_);
    if (loop_) pw_loop_destroy(loop_);
}

void Audio::run() {
    if (!context_) {
        std::fprintf(stderr, "pc-audio: no PipeWire context\n");
        return;
    }
    pw_loop_enter(loop_);
    for (;;) {
        keepPipeWire();
        bridge_.keepConnected(helloLine());
        if (hadAndroid_ && !isAndroidReady()) onBridgeLost();
        tidy();
        pollfd fds[2] = {{pw_loop_get_fd(loop_), POLLIN, 0}, {bridge_.fd(), POLLIN, 0}};
        if (poll(fds, 2, msUntilWork()) < 0 && errno != EINTR) break;
        if (fds[0].revents) pw_loop_iterate(loop_, 0);
        if (fds[1].revents) bridge_.onEvents(fds[1].revents);
    }
    pw_loop_leave(loop_);
}

int Audio::msUntilWork() const {
    int untilPipeWire = -1;
    if (!core_) {
        uint64_t now = nowMs();
        untilPipeWire = nextPipeWireMs_ > now ? int(nextPipeWireMs_ - now) : 0;
    }
    return sooner(sooner(bridge_.msUntilRetry(), untilPipeWire), msUntilTidy());
}

// Only a lingering app player wakes the loop by time: nothing polls while the PC sleeps.
int Audio::msUntilTidy() const {
    uint64_t now = nowMs();
    int ms = -1;
    for (const auto& [key, app] : apps_) {
        if (!app.streams.empty() || !app.idleSinceMs) continue;
        uint64_t due = app.idleSinceMs + kAppLingerMs;
        ms = sooner(ms, due > now ? int(due - now) : 0);
    }
    return ms;
}

// ---- PipeWire ---------------------------------------------------------------------------------

void Audio::keepPipeWire() {
    if (core_ || nowMs() < nextPipeWireMs_) return;
    if (connectPipeWire()) return;
    nextPipeWireMs_ = nowMs() + kPipeWireRetryMs;
}

bool Audio::connectPipeWire() {
    core_ = pw_context_connect(context_, nullptr, 0);
    if (!core_) return false;
    isPipeWireLost_ = false;
    pw_core_add_listener(core_, &coreListener_, &kCoreEvents, this);
    registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
    pw_registry_add_listener(registry_, &registryListener_, &kRegistryEvents, this);
    hasServerTunnel_ = false;
    registrySync_ = pw_core_sync(core_, PW_ID_CORE, 0);
    for (auto& [node, module] : devices_) load(module);
    return true;
}

// Everything that lived on the connection goes; the devices' arguments stay, for the next one.
void Audio::disconnectPipeWire() {
    for (auto& [node, module] : devices_) unload(module);
    unloadDefaults();
    releaseApps(isAndroidReady());
    for (auto& [id, stream] : streams_) {
        spa_hook_remove(&stream->listener);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(stream->proxy));
    }
    streams_.clear();
    for (auto& [id, tunnel] : tunnels_) {
        if (isSourceName(tunnel->name)) sendSource(tunnel->name, false);  // nothing is linked without PipeWire
        spa_hook_remove(&tunnel->listener);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(tunnel->proxy));
    }
    tunnels_.clear();
    idle_.clear();
    if (metadata_) {
        spa_hook_remove(&metadataListener_);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(metadata_));
        metadata_ = nullptr;
    }
    if (registry_) {
        spa_hook_remove(&registryListener_);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry_));
        registry_ = nullptr;
    }
    if (core_) {
        spa_hook_remove(&coreListener_);
        pw_core_disconnect(core_);
        core_ = nullptr;
    }
    targets_.clear();
    appSinks_.clear();
    defaultSink_.clear();
    nextPipeWireMs_ = nowMs() + kPipeWireRetryMs;
}

void Audio::onCoreError(uint32_t id, int res, const char* message) {
    std::fprintf(stderr, "pc-audio: PipeWire error on %u: %s\n", id, message ? message : std::strerror(-res));
    if (id == PW_ID_CORE && res == -EPIPE) isPipeWireLost_ = true;
}

// The registry has listed every global PipeWire had when we connected, its modules among them.
void Audio::onCoreDone(uint32_t id, int seq) {
    if (id != PW_ID_CORE || seq != registrySync_) return;
    registrySync_ = -1;
    isDefaultsPending_ = !hasServerTunnel_;
}

// The module makes its stream on a connection of its own; when PipeWire goes it destroys itself (the listener
// forgets it). Its failures are logged by libpipewire.
bool Audio::load(Module& module) {
    if (module.module || module.args.empty() || !core_) return module.module != nullptr;
    module.module = pw_context_load_module(context_, "libpipewire-module-pipe-tunnel", module.args.c_str(), nullptr);
    if (!module.module) {
        std::fprintf(stderr, "pc-audio: pipe module not loaded (%s): %s\n", std::strerror(errno), module.args.c_str());
        return false;
    }
    pw_impl_module_add_listener(module.module, &module.listener, &kModuleEvents, &module);
    return true;
}

void Audio::unload(Module& module) {
    if (!module.module) return;
    spa_hook_remove(&module.listener);
    pw_impl_module_destroy(module.module);
    module.module = nullptr;
}

// PipeWire skipped the pipe tunnels of pc-containerd's file (nofail): the same ones, from the same file, load here.
void Audio::loadDefaults() {
    auto args = readPipeTunnelArgs();
    if (args.empty()) return;
    std::fprintf(stderr, "pc-audio: PipeWire has no %s, loading the default pipes here\n", kPipeTunnelModule);
    for (auto& text : args) load(defaults_.emplace_back(Module{text}));
}

void Audio::unloadDefaults() {
    for (auto& module : defaults_) unload(module);
    defaults_.clear();
    isDefaultsPending_ = false;
    registrySync_ = -1;
}

// Modules go only here and in the bridge's handlers, never inside one of PipeWire's callbacks.
void Audio::tidy() {
    if (isPipeWireLost_) {
        std::fprintf(stderr, "pc-audio: PipeWire went away, connecting again\n");
        isPipeWireLost_ = false;
        disconnectPipeWire();
    }
    if (isDefaultsPending_) {
        isDefaultsPending_ = false;
        loadDefaults();
    }
    if (isReleasePending_) {
        isReleasePending_ = false;
        releaseApps(isAndroidReady());
    }
    uint64_t now = nowMs();
    for (auto app = apps_.begin(); app != apps_.end();) {
        auto next = std::next(app);
        bool isIdle = app->second.streams.empty() && app->second.idleSinceMs && now - app->second.idleSinceMs >= kAppLingerMs;
        if (isIdle) releaseApp(app, isAndroidReady());
        app = next;
    }
}

void Audio::onGlobal(uint32_t id, const char* type, const spa_dict* props) {
    std::string kind = textOf(type);
    if (kind == PW_TYPE_INTERFACE_Module && textOf(lookup(props, PW_KEY_MODULE_NAME)) == kPipeTunnelModule) {
        hasServerTunnel_ = true;
        return;
    }
    if (kind == PW_TYPE_INTERFACE_Metadata && textOf(lookup(props, PW_KEY_METADATA_NAME)) == "default" && !metadata_) {
        metadata_ = static_cast<pw_metadata*>(pw_registry_bind(registry_, id, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0));
        if (metadata_) pw_metadata_add_listener(metadata_, &metadataListener_, &kMetadataEvents, this);
        return;
    }
    if (kind == PW_TYPE_INTERFACE_Link) {
        uint32_t output = uint32_t(std::strtoul(textOf(lookup(props, PW_KEY_LINK_OUTPUT_NODE)).c_str(), nullptr, 10));
        uint32_t input = uint32_t(std::strtoul(textOf(lookup(props, PW_KEY_LINK_INPUT_NODE)).c_str(), nullptr, 10));
        idle_.addLink(id, output, input);
        reportSources();
        return;
    }
    if (kind != PW_TYPE_INTERFACE_Node) return;
    std::string mediaClass = textOf(lookup(props, PW_KEY_MEDIA_CLASS));
    std::string nodeName = textOf(lookup(props, PW_KEY_NODE_NAME));
    if (isTunnelName(nodeName)) addTunnel(id, nodeName);
    reportSources();
    if (mediaClass == "Audio/Sink" && isOurs(nodeName)) {
        appSinks_[id] = nodeName;
        for (auto& [key, app] : apps_) {
            if (app.node != nodeName) continue;
            app.isSinkSeen = true;
            for (uint32_t stream : app.streams) route(stream, app.node);
        }
        return;
    }
    if (mediaClass != kStreamClass) return;
    auto stream = std::make_unique<Stream>();
    stream->owner = this;
    stream->id = id;
    stream->proxy = static_cast<pw_node*>(pw_registry_bind(registry_, id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0));
    if (!stream->proxy) return;
    pw_node_add_listener(stream->proxy, &stream->listener, &kNodeEvents, stream.get());
    streams_[id] = std::move(stream);
}

void Audio::onGlobalRemove(uint32_t id) {
    for (uint32_t node : idle_.remove(id)) stopTunnel(node);
    reportSources();
    auto tunnel = tunnels_.find(id);
    if (tunnel != tunnels_.end()) {
        spa_hook_remove(&tunnel->second->listener);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(tunnel->second->proxy));
        tunnels_.erase(tunnel);
    }
    targets_.erase(id);
    auto sink = appSinks_.find(id);
    if (sink != appSinks_.end()) {
        for (auto& [key, app] : apps_)
            if (app.node == sink->second) app.isSinkSeen = false;
        appSinks_.erase(sink);
    }
    auto found = streams_.find(id);
    if (found == streams_.end()) return;
    detach(*found->second);
    spa_hook_remove(&found->second->listener);
    pw_proxy_destroy(reinterpret_cast<pw_proxy*>(found->second->proxy));
    streams_.erase(found);
}

void Audio::onStreamInfo(Stream& stream, const pw_node_info* info) {
    if (stream.hasInfo || !info || !info->props) return;
    const spa_dict* props = info->props;
    stream.hasInfo = true;
    stream.hasOwnTarget = lookup(props, PW_KEY_TARGET_OBJECT) || lookup(props, "node.target");
    stream.binary = textOf(lookup(props, PW_KEY_APP_PROCESS_BINARY));
    stream.name = textOf(lookup(props, PW_KEY_APP_NAME));
    stream.appId = textOf(lookup(props, kFlatpakAppIdKey));
    const char* icon = lookup(props, kPulseIconKey);
    stream.icon = textOf(icon ? icon : lookup(props, PW_KEY_APP_ICON_NAME));
    std::string nodeName = textOf(lookup(props, PW_KEY_NODE_NAME));
    // The Flatpak's id first: a distro package and its Flatpak (Chrome, Chromium) share their binary's name.
    stream.app = !stream.appId.empty()    ? stream.appId
                 : !stream.binary.empty() ? stream.binary
                 : !stream.name.empty()   ? stream.name
                                          : nodeName;
    if (stream.name.empty()) stream.name = stream.binary.empty() ? nodeName : stream.binary;
    evaluate(stream);
}

void Audio::onTunnelInfo(Tunnel& tunnel, const pw_node_info* info) {
    if (!info || !(info->change_mask & PW_NODE_CHANGE_MASK_STATE)) return;
    if (idle_.onState(tunnel.id, info->state == PW_NODE_STATE_RUNNING)) stopTunnel(tunnel.id);
}

void Audio::onMetadataProperty(uint32_t subject, const char* key, const char* value) {
    std::string name = textOf(key);
    if (subject == 0 && (name == kDefaultSinkKey || !key)) {
        defaultSink_ = value ? nameOfDefault(value) : std::string();
        if (!isSplitting()) isReleasePending_ = true;
        evaluateAll();
        return;
    }
    if (key && name != kTargetKey) return;
    if (value) targets_[subject] = value;
    if (!value) targets_.erase(subject);
    auto found = streams_.find(subject);
    if (found != streams_.end()) evaluate(*found->second);
}

// ---- pipe tunnels that run with nothing linked (idle.h) ---------------------------------------

// Android's default sink and microphone (whoever loaded them), its devices' and its apps' players.
bool Audio::isTunnelName(const std::string& name) const {
    return name == kAndroidSink || name == kAndroidMic || devices_.count(name) || isOurs(name);
}

void Audio::addTunnel(uint32_t id, const std::string& name) {
    auto tunnel = std::make_unique<Tunnel>();
    tunnel->owner = this;
    tunnel->id = id;
    tunnel->name = name;
    tunnel->proxy = static_cast<pw_node*>(pw_registry_bind(registry_, id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0));
    if (!tunnel->proxy) return;
    pw_node_add_listener(tunnel->proxy, &tunnel->listener, &kTunnelEvents, tunnel.get());
    if (isSourceName(name)) idle_.addSource(id);
    if (!isSourceName(name)) idle_.addNode(id);
    tunnels_[id] = std::move(tunnel);
}

// The node stops (no more writes to or reads from its FIFO) until a stream is linked to it again, which PipeWire
// starts it for. Pause goes to the stream itself, for the one PipeWire already reports suspended (idle.h); Suspend
// makes PipeWire forget its format, so the next link starts it from scratch. Only where PipeWire has no pipe tunnel
// module (before 0.3.52): a newer one never runs a node with nothing linked.
void Audio::stopTunnel(uint32_t id) {
    auto tunnel = tunnels_.find(id);
    if (hasServerTunnel_ || tunnel == tunnels_.end()) return;
    std::fprintf(stderr, "pc-audio: %s has nothing linked, stopping it\n", tunnel->second->name.c_str());
    spa_command pause = SPA_NODE_COMMAND_INIT(SPA_NODE_COMMAND_Pause);
    spa_command suspend = SPA_NODE_COMMAND_INIT(SPA_NODE_COMMAND_Suspend);
    pw_node_send_command(tunnel->second->proxy, &pause);
    pw_node_send_command(tunnel->second->proxy, &suspend);
}

// Android records into a source's pipe only while a stream is linked to it: each change is told (audio.source), and
// everything again to a new connection (onHelloAnswer). Untold while Android is not there.
void Audio::reportSources() {
    if (!isAndroidReady()) return;
    for (const auto& report : idle_.takeReports()) {
        auto tunnel = tunnels_.find(report.node);
        if (tunnel != tunnels_.end()) sendSource(tunnel->second->name, report.isLinked);
    }
}

void Audio::sendSource(const std::string& node, bool isLinked) {
    if (!isAndroidReady()) return;
    bridge_.send(JsonObject().text("type", "audio.source").text("node", node).flag("linked", isLinked).line());
}

// ---- splitting the Linux apps ------------------------------------------------------------------

bool Audio::isSplitting() const {
    return isPerApp_ && isAndroidReady() && metadata_ && (defaultSink_.empty() || defaultSink_ == kAndroidSink);
}

std::string Audio::targetOf(uint32_t subject) const {
    auto found = targets_.find(subject);
    return found == targets_.end() ? std::string() : found->second;
}

// A stream follows the default sink unless the app or the person picked a device for it: only then it goes to its
// app's own sink. A target naming an app sink of an earlier run (kept by WirePlumber's restore) still follows.
void Audio::evaluate(Stream& stream) {
    if (!stream.hasInfo || stream.hasOwnTarget || stream.app.empty()) return;
    std::string target = targetOf(stream.id);
    if (!target.empty() && !isOurs(target)) return detach(stream);
    if (!isSplitting()) return;
    auto [found, isNew] = apps_.try_emplace(stream.app);
    App& app = found->second;
    if (isNew) {
        app.name = stream.name;
        app.binary = stream.binary;
        app.appId = stream.appId;
        app.icon = stream.icon;
        bridge_.send(JsonObject().text("type", "audio.app_open").text("app", stream.app).text("name", app.name)
                         .text("binary", app.binary).text("app_id", app.appId).text("icon", app.icon).line());
    }
    app.streams.insert(stream.id);
    app.idleSinceMs = 0;
    if (app.isSinkSeen && target != app.node) route(stream.id, app.node);
}

void Audio::evaluateAll() {
    for (auto& [id, stream] : streams_) evaluate(*stream);
}

void Audio::detach(const Stream& stream) {
    auto found = apps_.find(stream.app);
    if (found == apps_.end() || !found->second.streams.erase(stream.id)) return;
    if (found->second.streams.empty()) found->second.idleSinceMs = nowMs();
}

// WirePlumber moves the stream to the node named by its target.object (a node name or a serial).
void Audio::route(uint32_t stream, const std::string& node) {
    if (!metadata_) return;
    targets_[stream] = node;
    pw_metadata_set_property(metadata_, stream, kTargetKey, nullptr, node.c_str());
}

void Audio::releaseApps(bool isAndroidTold) {
    while (!apps_.empty()) releaseApp(apps_.begin(), isAndroidTold);
}

// Its streams go back to the default sink (their target is cleared), its sink goes, and Android drops its player.
void Audio::releaseApp(std::map<std::string, App>::iterator app, bool isAndroidTold) {
    for (uint32_t stream : app->second.streams) {
        if (!metadata_ || targetOf(stream) != app->second.node) continue;
        targets_.erase(stream);
        pw_metadata_set_property(metadata_, stream, kTargetKey, nullptr, nullptr);
    }
    unload(app->second.module);
    if (isAndroidTold && app->second.state != App::State::Refused) sendAppClose(app->first);
    apps_.erase(app);
}

void Audio::sendAppClose(const std::string& app) {
    bridge_.send(JsonObject().text("type", "audio.app_close").text("app", app).line());
}

// ---- the bridge --------------------------------------------------------------------------------

bool Audio::isAndroidReady() const { return bridge_.isConnected() && readyConnection_ == bridge_.connection(); }

void Audio::onBridgeMessage(const Fields& fields) {
    using Handler = void (Audio::*)(const Fields&);
    static const std::map<std::string, Handler> kHandlers = {
        {"hello", &Audio::onHelloAnswer},
        {"audio.settings", &Audio::onSettings},
        {"audio.device_added", &Audio::onDeviceAdded},
        {"audio.device_removed", &Audio::onDeviceRemoved},
        {"audio.app_ready", &Audio::onAppReady},
        {"audio.app_refused", &Audio::onAppRefused},
    };
    auto handler = kHandlers.find(valueOf(fields, "type"));
    if (handler != kHandlers.end()) (this->*handler->second)(fields);
}

// Android forgot everything of the last connection: it sends every device again after this.
void Audio::onHelloAnswer(const Fields& fields) {
    if (valueOf(fields, "services").find(std::string("\"") + kService + "\"") == std::string::npos) return;
    if (hadAndroid_) onBridgeLost();
    readyConnection_ = bridge_.connection();
    hadAndroid_ = true;
    idle_.reportAgain();
    reportSources();
}

void Audio::onSettings(const Fields& fields) {
    isPerApp_ = valueOf(fields, "per_app") == "true";
    if (!isSplitting()) releaseApps(isAndroidReady());
    evaluateAll();
}

void Audio::onDeviceAdded(const Fields& fields) {
    const char* mode = valueOf(fields, "kind") == "source" ? "source" : "sink";
    std::string args = buildArgs(mode, fields, valueOf(fields, "description"), kDevicePriority);
    if (args.empty()) return;
    Module& module = devices_[valueOf(fields, "node")];
    unload(module);
    module.args = args;
    load(module);
}

void Audio::onDeviceRemoved(const Fields& fields) {
    auto found = devices_.find(valueOf(fields, "node"));
    if (found == devices_.end()) return;
    unload(found->second);
    devices_.erase(found);
}

// Android made the app's FIFO and plays it; an answer for an app that no longer waits frees it again.
void Audio::onAppReady(const Fields& fields) {
    std::string key = valueOf(fields, "app");
    auto found = apps_.find(key);
    if (found == apps_.end() || found->second.state != App::State::Asking) {
        if (found == apps_.end()) sendAppClose(key);
        return;
    }
    App& app = found->second;
    app.node = valueOf(fields, "node");
    app.module.args = buildArgs("sink", fields, app.name + " (Android)", kAppPriority);
    app.state = App::State::Loaded;
    if (load(app.module)) return;
    app.state = App::State::Refused;
    sendAppClose(key);
}

void Audio::onAppRefused(const Fields& fields) {
    auto found = apps_.find(valueOf(fields, "app"));
    if (found != apps_.end()) found->second.state = App::State::Refused;
}

// Android removed every pipe of the container: their modules go, and the apps' streams go back to the default.
void Audio::onBridgeLost() {
    hadAndroid_ = false;
    for (auto& [node, module] : devices_) unload(module);
    devices_.clear();
    releaseApps(false);
}

}  // namespace pcaudio
