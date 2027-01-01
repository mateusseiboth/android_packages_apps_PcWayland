#include "idle.h"

namespace pcaudio {

void IdleTunnels::addNode(uint32_t id) { tunnels_.insert(id); }

void IdleTunnels::addLink(uint32_t id, uint32_t output, uint32_t input) {
    if (!links_.emplace(id, std::make_pair(output, input)).second) return;
    linkCounts_[output]++;
    linkCounts_[input]++;
}

std::vector<uint32_t> IdleTunnels::remove(uint32_t id) {
    tunnels_.erase(id);
    linkCounts_.erase(id);
    std::vector<uint32_t> unlinked;
    auto link = links_.find(id);
    if (link == links_.end()) return unlinked;
    auto [output, input] = link->second;
    links_.erase(link);
    for (uint32_t node : {output, input}) {
        auto count = linkCounts_.find(node);
        if (count != linkCounts_.end() && --count->second <= 0) linkCounts_.erase(count);
        if (isUnlinkedTunnel(node)) unlinked.push_back(node);
    }
    return unlinked;
}

bool IdleTunnels::onState(uint32_t node, bool isRunning) const { return isRunning && isUnlinkedTunnel(node); }

void IdleTunnels::clear() {
    tunnels_.clear();
    links_.clear();
    linkCounts_.clear();
}

bool IdleTunnels::isUnlinkedTunnel(uint32_t node) const { return tunnels_.count(node) && !linkCounts_.count(node); }

}  // namespace pcaudio
