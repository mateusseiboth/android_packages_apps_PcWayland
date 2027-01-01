// pc-audio's state: PcWayland's bridge (service "audio", packages/apps/PcWayland/BRIDGE.md) and the container's
// PipeWire. Android announces each of its outputs and inputs with a FIFO it made; this loads one
// libpipewire-module-pipe-tunnel per device, in its own context, so every Android device is a sink or a source of
// its own. With per-app players on, each Linux app's stream that follows the default "Android" sink is moved
// (metadata target.object) to a pipe sink of its own, which Android plays on a player named after the app. When the
// container's PipeWire has no pipe tunnel module (before 0.3.52), the default "android" sink and "android-mic"
// source of pc-containerd's pipewire.conf.d are loaded here too (tunnels.h). A pipe tunnel that runs with nothing
// linked (PipeWire before 0.3.51 does that) is stopped (idle.h), and Android is told whether a stream is linked to
// each of its sources, so it records only then (audio.source).
#pragma once

#include <pipewire/extensions/metadata.h>
#include <pipewire/impl.h>
#include <pipewire/pipewire.h>

#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>

#include "bridge.h"
#include "idle.h"
#include "json.h"

namespace pcaudio {

// A pipe-tunnel module and the arguments it is loaded with (again after PipeWire comes back).
struct Module {
    std::string args;
    pw_impl_module* module = nullptr;
    spa_hook listener{};
};

class Audio;

// An application's playback stream (media.class Stream/Output/Audio), bound to read its properties.
struct Stream {
    Audio* owner = nullptr;
    uint32_t id = 0;
    pw_node* proxy = nullptr;
    spa_hook listener{};
    bool hasInfo = false;
    bool hasOwnTarget = false;  // the app asked for a device itself (target.object or node.target)
    std::string app;            // the key of its app: Flatpak app id, else binary, else application.name, else node.name
    std::string name;
    std::string binary;
    std::string appId;  // the Flatpak's app id (pipewire.access.portal.app_id), empty outside Flatpak
    std::string icon;   // application.icon_name (PulseAudio) or application.icon-name (PipeWire)
};

// A pipe tunnel's node (Android's sink, microphone, a device or an app's player), bound to follow its state and to
// stop it.
struct Tunnel {
    Audio* owner = nullptr;
    uint32_t id = 0;
    std::string name;
    pw_node* proxy = nullptr;
    spa_hook listener{};
};

// A Linux app with an Android player of its own.
struct App {
    enum class State { Asking, Loaded, Refused };
    State state = State::Asking;
    std::string name;
    std::string binary;
    std::string appId;
    std::string icon;
    std::string node;  // Android's name for its sink, android-app-<n>
    Module module;
    bool isSinkSeen = false;
    std::set<uint32_t> streams;
    uint64_t idleSinceMs = 0;  // when its last stream went; 0 while it has one
};

class Audio {
public:
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;

    void run();

    // PipeWire's events (trampolines in audio.cc).
    void onGlobal(uint32_t id, const char* type, const spa_dict* props);
    void onGlobalRemove(uint32_t id);
    void onStreamInfo(Stream& stream, const pw_node_info* info);
    void onTunnelInfo(Tunnel& tunnel, const pw_node_info* info);
    void onMetadataProperty(uint32_t subject, const char* key, const char* value);
    void onCoreError(uint32_t id, int res, const char* message);
    void onCoreDone(uint32_t id, int seq);

private:
    bool connectPipeWire();
    void disconnectPipeWire();
    void keepPipeWire();
    bool load(Module& module);
    void unload(Module& module);
    void loadDefaults();
    void unloadDefaults();
    void tidy();
    int msUntilWork() const;
    int msUntilTidy() const;

    void onBridgeMessage(const pcnotify::Fields& fields);
    void onHelloAnswer(const pcnotify::Fields& fields);
    void onSettings(const pcnotify::Fields& fields);
    void onDeviceAdded(const pcnotify::Fields& fields);
    void onDeviceRemoved(const pcnotify::Fields& fields);
    void onAppReady(const pcnotify::Fields& fields);
    void onAppRefused(const pcnotify::Fields& fields);
    void onBridgeLost();
    bool isAndroidReady() const;

    bool isTunnelName(const std::string& name) const;
    void addTunnel(uint32_t id, const std::string& name);
    void stopTunnel(uint32_t id);
    void reportSources();
    void sendSource(const std::string& node, bool isLinked);

    bool isSplitting() const;
    void evaluate(Stream& stream);
    void evaluateAll();
    void detach(const Stream& stream);
    void route(uint32_t stream, const std::string& node);
    void releaseApps(bool isAndroidTold);
    void releaseApp(std::map<std::string, App>::iterator app, bool isAndroidTold);
    std::string targetOf(uint32_t subject) const;
    void sendAppClose(const std::string& app);

    pw_loop* loop_ = nullptr;
    pw_context* context_ = nullptr;
    pw_core* core_ = nullptr;
    pw_registry* registry_ = nullptr;
    pw_metadata* metadata_ = nullptr;
    spa_hook coreListener_{};
    spa_hook registryListener_{};
    spa_hook metadataListener_{};
    uint64_t nextPipeWireMs_ = 0;
    bool isPipeWireLost_ = false;
    int registrySync_ = -1;          // the sync that ends the registry's first listing
    bool hasServerTunnel_ = false;   // PipeWire loaded the pipe tunnel module: the default pipes are its own
    bool isDefaultsPending_ = false;
    std::list<Module> defaults_;     // the default pipes, when PipeWire could not load them

    pcnotify::Bridge bridge_;
    uint64_t readyConnection_ = 0;
    bool hadAndroid_ = false;
    bool isPerApp_ = false;
    bool isReleasePending_ = false;

    std::map<std::string, Module> devices_;  // by node name
    std::map<std::string, App> apps_;        // by app key
    std::map<uint32_t, std::unique_ptr<Stream>> streams_;
    std::map<uint32_t, std::unique_ptr<Tunnel>> tunnels_;  // by global id
    IdleTunnels idle_;
    std::map<uint32_t, std::string> targets_;  // target.object of each subject, as the metadata says
    std::map<uint32_t, std::string> appSinks_;  // global id of each app sink seen, to its node name
    std::string defaultSink_;
};

}  // namespace pcaudio
