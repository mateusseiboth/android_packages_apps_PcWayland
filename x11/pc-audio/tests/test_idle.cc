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

using Reports = std::vector<pcaudio::IdleTunnels::Report>;

// Android hears of each source once, then whenever a stream is linked to it or its last one goes.
void testASourceIsReportedFirstUnlinked() {
    pcaudio::IdleTunnels idle;
    idle.addSource(40);
    CHECK(idle.takeReports() == (Reports{{40, false}}));
    CHECK(idle.takeReports() == Reports{});
}

void testLinkingAndUnlinkingASourceIsReported() {
    pcaudio::IdleTunnels idle;
    idle.addSource(40);
    idle.takeReports();
    idle.addLink(50, 40, 60);
    idle.addLink(51, 40, 61);
    CHECK(idle.takeReports() == (Reports{{40, true}}));
    idle.remove(50);
    CHECK(idle.takeReports() == Reports{});
    idle.remove(51);
    CHECK(idle.takeReports() == (Reports{{40, false}}));
}

// PipeWire 0.3.48 runs android-mic with nothing linked, again and again: its state is no report.
void testRunningIsNotLinked() {
    pcaudio::IdleTunnels idle;
    idle.addSource(40);
    idle.takeReports();
    CHECK(idle.onState(40, true));
    CHECK(idle.takeReports() == Reports{});
}

// A sink is a tunnel to stop too, but Android records for sources only.
void testSinksAreNotReported() {
    pcaudio::IdleTunnels idle;
    idle.addNode(41);
    idle.addLink(50, 60, 41);
    CHECK(idle.takeReports() == Reports{});
    CHECK(!idle.onState(41, true));
}

void testAGoneSourceIsNotReported() {
    pcaudio::IdleTunnels idle;
    idle.addSource(40);
    idle.addLink(50, 40, 60);
    idle.takeReports();
    idle.remove(40);
    idle.remove(50);
    CHECK(idle.takeReports() == Reports{});
}

// Android forgot what it was told (a new bridge connection): every source is told again.
void testReportAgainTellsEverySource() {
    pcaudio::IdleTunnels idle;
    idle.addSource(40);
    idle.addSource(42);
    idle.addLink(50, 42, 60);
    idle.takeReports();
    idle.reportAgain();
    CHECK(idle.takeReports() == (Reports{{40, false}, {42, true}}));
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
    RUN(testASourceIsReportedFirstUnlinked);
    RUN(testLinkingAndUnlinkingASourceIsReported);
    RUN(testRunningIsNotLinked);
    RUN(testSinksAreNotReported);
    RUN(testAGoneSourceIsNotReported);
    RUN(testReportAgainTellsEverySource);
    return CHECK_DONE();
}
