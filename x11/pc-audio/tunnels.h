// The container's default "android" sink and "android-mic" source are pipe tunnels that pc-containerd writes in
// /etc/pipewire/pipewire.conf.d/pc-android.conf (packages/apps/PcTerminal, README "Session"). PipeWire before
// 0.3.52 (Ubuntu 22.04 has 0.3.48) has no libpipewire-module-pipe-tunnel and skips them (nofail); pc-audio then
// loads them in its own process with the bundle's module, with the arguments read from that file, so the file stays
// their only source.
#pragma once

#include <string>
#include <vector>

namespace pcaudio {

inline constexpr char kPipeTunnelModule[] = "libpipewire-module-pipe-tunnel";
inline constexpr char kAndroidConf[] = "/etc/pipewire/pipewire.conf.d/pc-android.conf";

// The args (SPA-JSON, as written) of each pipe tunnel in the text's context.modules, in order.
std::vector<std::string> findPipeTunnelArgs(const std::string& conf);

// findPipeTunnelArgs of kAndroidConf; none when it cannot be read.
std::vector<std::string> readPipeTunnelArgs();

}  // namespace pcaudio
