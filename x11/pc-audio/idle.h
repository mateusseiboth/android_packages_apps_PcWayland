// The pipe tunnels that run with nothing linked. PipeWire before 0.3.51 (Ubuntu 22.04 has 0.3.48) puts every node
// that wants a driver on the dummy driver and runs it even when no stream is linked to it: a pipe sink then writes
// silence into its FIFO and a pipe source reads its FIFO all the time, so Android keeps its player and its
// microphone open and the PC never sleeps. Such a node never goes idle, so WirePlumber never suspends it. pc-audio
// stops it itself (audio.cc): this is which, from the registry's links and the nodes' states. Such a PipeWire has
// no pipe tunnel module either, so pc-audio does this only where it loaded the default pipes itself.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace pcaudio {

class IdleTunnels {
public:
    // A pipe tunnel's node, by its global id.
    void addNode(uint32_t id);

    // A link from node [output] to node [input], by its global id.
    void addLink(uint32_t id, uint32_t output, uint32_t input);

    // A node or a link went. Returns the tunnels whose last link it was, whatever their state says: PipeWire 0.3.48
    // can leave a newer client's stream started while it reports the node suspended.
    std::vector<uint32_t> remove(uint32_t id);

    // A node's state changed; true when it is a tunnel that runs with nothing linked.
    bool onState(uint32_t node, bool isRunning) const;

    // PipeWire went away: every id is void.
    void clear();

private:
    bool isUnlinkedTunnel(uint32_t node) const;

    std::set<uint32_t> tunnels_;
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> links_;  // by link id: output node, input node
    std::map<uint32_t, int> linkCounts_;                        // by node id
};

}  // namespace pcaudio
