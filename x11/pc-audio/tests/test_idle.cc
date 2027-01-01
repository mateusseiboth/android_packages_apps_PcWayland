// IdleTunnels: which pipe-tunnel nodes to suspend because they run with nothing linked (idle.h).
#include "check.hh"
#include "idle.h"

#include <vector>

namespace {

using Ids = std::vector<uint32_t>;

void testRunningWithNothingLinkedIsSuspended() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    CHECK(idle.onState(40, true));
}

void testIdleOrSuspendedIsLeftAlone() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    CHECK(!idle.onState(40, false));
}

void testRunningWithALinkKeepsRunning() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    idle.addLink(50, 60, 40);
    CHECK(!idle.onState(40, true));
}

void testTheLastLinkGoingSuspendsARunningNode() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    idle.addLink(50, 60, 40);
    idle.addLink(51, 60, 40);
    CHECK(!idle.onState(40, true));
    CHECK(idle.remove(50) == Ids{});
    CHECK(idle.remove(51) == Ids{40});
}

// PipeWire 0.3.48 can start a newer client's stream while it still reports the node suspended: whatever the state
// says, a tunnel whose last link went is stopped.
void testTheLastLinkGoingStopsANodeThatSaysItIsStopped() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    idle.addLink(50, 40, 60);
    CHECK(!idle.onState(40, false));
    CHECK(idle.remove(50) == Ids{40});
}

// The registry may list a link before the node it ends on.
void testALinkSeenBeforeItsNodeCounts() {
    pcaudio::IdleTunnels idle;
    idle.addLink(50, 40, 60);
    idle.addNode(40);
    CHECK(!idle.onState(40, true));
    CHECK(idle.remove(50) == Ids{40});
}

void testOtherNodesAreNeverSuspended() {
    pcaudio::IdleTunnels idle;
    CHECK(!idle.onState(70, true));
    idle.addLink(50, 70, 60);
    CHECK(idle.remove(50) == Ids{});
}

void testARemovedNodeIsForgotten() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    CHECK(!idle.onState(40, false));
    CHECK(idle.remove(40) == Ids{});
    CHECK(!idle.onState(40, true));
}

void testLinksBetweenTwoTunnelsCountForBoth() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    idle.addNode(41);
    idle.addLink(50, 40, 41);
    CHECK(!idle.onState(40, true));
    CHECK(!idle.onState(41, true));
    CHECK(idle.remove(50) == (Ids{40, 41}));
}

void testClearForgetsEverything() {
    pcaudio::IdleTunnels idle;
    idle.addNode(40);
    idle.addLink(50, 40, 60);
    idle.clear();
    CHECK(!idle.onState(40, true));
    CHECK(idle.remove(50) == Ids{});
}

}  // namespace

int main() {
    RUN(testRunningWithNothingLinkedIsSuspended);
    RUN(testIdleOrSuspendedIsLeftAlone);
    RUN(testRunningWithALinkKeepsRunning);
    RUN(testTheLastLinkGoingSuspendsARunningNode);
    RUN(testTheLastLinkGoingStopsANodeThatSaysItIsStopped);
    RUN(testALinkSeenBeforeItsNodeCounts);
    RUN(testOtherNodesAreNeverSuspended);
    RUN(testARemovedNodeIsForgotten);
    RUN(testLinksBetweenTwoTunnelsCountForBoth);
    RUN(testClearForgetsEverything);
    return CHECK_DONE();
}
