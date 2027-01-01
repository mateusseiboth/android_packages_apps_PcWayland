// findPipeTunnelArgs against the file pc-containerd writes (PcTerminal's containerd/src/session.c, AUDIO_MODULES).
#include "check.hh"
#include "tunnels.h"

namespace {

const char kSink[] =
    "{\n"
    "            tunnel.mode = sink\n"
    "            pipe.filename = \"/run/pc-wayland/audio/ubuntu.out\"\n"
    "            audio.format = S16LE\n"
    "            audio.rate = 48000\n"
    "            audio.channels = 2\n"
    "            audio.position = [ FL FR ]\n"
    "            node.name = android\n"
    "            stream.props = {\n"
    "                node.description = \"Android\"\n"
    "                priority.session = 3000\n"
    "            }\n"
    "        }";

const char kSource[] =
    "{\n"
    "            tunnel.mode = source\n"
    "            pipe.filename = \"/run/pc-wayland/audio/ubuntu.in\"\n"
    "            node.name = android-mic\n"
    "            stream.props = {\n"
    "                node.description = \"Android microphone\"\n"
    "            }\n"
    "        }";

std::string buildConf() {
    return std::string("# pc-containerd writes this file before it starts PipeWire.\n"
                       "context.modules = [\n"
                       "    {   name = libpipewire-module-pipe-tunnel\n"
                       "        args = ") +
           kSink +
           "\n        flags = [ nofail ]\n"
           "    }\n"
           "    {   name = libpipewire-module-pipe-tunnel\n"
           "        args = " +
           kSource +
           "\n        flags = [ nofail ]\n"
           "    }\n"
           "]\n"
           "context.exec = [\n"
           "    { path = \"/usr/bin/wireplumber\" }\n"
           "]\n";
}

void testFindsBothTunnelsAsWritten() {
    auto args = pcaudio::findPipeTunnelArgs(buildConf());
    CHECK_EQ(args.size(), size_t(2));
    if (args.size() != 2) return;
    CHECK_EQ(args[0], std::string(kSink));
    CHECK_EQ(args[1], std::string(kSource));
}

void testSkipsOtherModulesAndKeys() {
    std::string conf = std::string("context.properties = { default.clock.rate = 48000 }\n"
                                   "context.modules = [\n"
                                   "    { name = libpipewire-module-rt args = { nice.level = -11 } flags = [ ifexists ] }\n"
                                   "    { flags = [ nofail ] args = ") +
                       kSink + " name = libpipewire-module-pipe-tunnel }\n"
                               "    { name = libpipewire-module-pipe-tunnel }\n"
                               "]\n";
    auto args = pcaudio::findPipeTunnelArgs(conf);
    CHECK_EQ(args.size(), size_t(1));
    if (args.size() == 1) CHECK_EQ(args[0], std::string(kSink));
}

void testNothingWithoutModules() {
    CHECK(pcaudio::findPipeTunnelArgs("").empty());
    CHECK(pcaudio::findPipeTunnelArgs("context.exec = [ { path = \"/usr/bin/wireplumber\" } ]\n").empty());
    CHECK(pcaudio::findPipeTunnelArgs("context.modules = [ { name = ").empty());
}

}  // namespace

int main() {
    RUN(testFindsBothTunnelsAsWritten);
    RUN(testSkipsOtherModulesAndKeys);
    RUN(testNothingWithoutModules);
    return CHECK_DONE();
}
