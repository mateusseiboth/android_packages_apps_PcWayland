// The pipe tunnels that run with nothing linked. PipeWire before 0.3.51 (Ubuntu 22.04 has 0.3.48) puts every node
// that wants a driver on the dummy driver and runs it even when no stream is linked to it: a pipe sink then writes
// silence into its FIFO and a pipe source reads its FIFO all the time, so Android keeps its player and its
// microphone open and the PC never sleeps. Such a node never goes idle, so WirePlumber never suspends it. pc-audio
// stops it itself (audio.cc): this is which, from the registry's links and the nodes' states. Such a PipeWire has
// no pipe tunnel module either, so pc-audio does this only where it loaded the default pipes itself.
//
// The same links tell Android, on every PipeWire, whether a Linux app's stream is linked to each source it feeds
// (android-mic and every android-in-N): its microphone pipe records only then (audio.source, BRIDGE.md). A node's
// state says nothing here: 0.3.48 runs a source with nothing linked, and can report a linked one suspended.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace pcaudio {

class IdleTunnels {
public:
    // What Android is told of a source: whether a stream is linked to it.
    struct Report {
        uint32_t node;
        bool isLinked;
        bool operator==(const Report&) const = default;
    };

    // A pipe tunnel's node, by its global id.
    void addNode(uint32_t id);

    // A pipe tunnel that is one of Android's sources: a node that is also reported.
    void addSource(uint32_t id);

    // The sources whose link changed since the last call, each new one the first time; by node id.
    std::vector<Report> takeReports();

    // Android forgot what it was told: the next takeReports tells every source.
    void reportAgain();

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

    bool isLinked(uint32_t node) const;

    std::set<uint32_t> tunnels_;
    std::map<uint32_t, int> told_;  // by source node id: 1 linked, 0 not, -1 never told
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> links_;  // by link id: output node, input node
    std::map<uint32_t, int> linkCounts_;                        // by node id
};

}  // namespace pcaudio
