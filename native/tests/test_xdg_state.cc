#include "core/xdg_state.h"
#include "tests/check.hh"

using pcwl::CommitAction;
using pcwl::Configure;
using pcwl::XdgError;
using pcwl::XdgLifecycle;

static void theInitialCommitAsksForAConfigure() {
    XdgLifecycle life;
    auto result = life.onCommit(false);
    CHECK_EQ(result.error, XdgError::None);
    CHECK_EQ(result.action, CommitAction::SendConfigure);
}

static void aBufferBeforeTheFirstConfigureIsAnError() {
    XdgLifecycle life;
    CHECK_EQ(life.onCommit(true).error, XdgError::UnconfiguredBuffer);
}

static void aBufferBeforeTheAckIsAnError() {
    XdgLifecycle life;
    life.onCommit(false);
    life.onConfigureSent(7, Configure{});
    CHECK_EQ(life.onCommit(true).error, XdgError::UnconfiguredBuffer);
}

static void theFirstBufferAfterTheAckMaps() {
    XdgLifecycle life;
    life.onCommit(false);
    life.onConfigureSent(7, Configure{});
    CHECK_EQ(life.onAck(7), XdgError::None);
    auto result = life.onCommit(true);
    CHECK_EQ(result.action, CommitAction::Map);
    CHECK(life.isMapped());
    CHECK_EQ(life.onCommit(true).action, CommitAction::None);
}

static void anUnknownSerialIsAnError() {
    XdgLifecycle life;
    life.onCommit(false);
    life.onConfigureSent(7, Configure{});
    CHECK_EQ(life.onAck(8), XdgError::InvalidSerial);
}

static void ackingANewerSerialDropsTheOlderOnes() {
    XdgLifecycle life;
    life.onCommit(false);
    life.onConfigureSent(1, Configure{100, 100, {}});
    life.onConfigureSent(2, Configure{200, 150, {}});
    life.onConfigureSent(3, Configure{300, 150, {}});
    CHECK_EQ(life.onAck(2), XdgError::None);
    CHECK_EQ(life.acked().width, 200);
    CHECK_EQ(life.onAck(1), XdgError::InvalidSerial);
    CHECK_EQ(life.onAck(3), XdgError::None);
    CHECK_EQ(life.acked().width, 300);
}

static void aNullBufferUnmapsAndNeedsANewInitialCommit() {
    XdgLifecycle life;
    life.onCommit(false);
    life.onConfigureSent(1, Configure{});
    life.onAck(1);
    life.onCommit(true);
    CHECK_EQ(life.onCommit(false).action, CommitAction::Unmap);
    CHECK(!life.isMapped());
    CHECK_EQ(life.onCommit(true).error, XdgError::UnconfiguredBuffer);
    CHECK_EQ(life.onCommit(false).action, CommitAction::SendConfigure);
}

static void theSameConfigureIsNotSentTwice() {
    XdgLifecycle life;
    life.onCommit(false);
    Configure wanted{640, 480, {pcwl::ToplevelState::Activated}};
    CHECK(life.isNew(wanted));
    life.onConfigureSent(1, wanted);
    CHECK(!life.isNew(wanted));
    Configure other = wanted;
    other.states.clear();
    CHECK(life.isNew(other));
}

int main() {
    RUN(theInitialCommitAsksForAConfigure);
    RUN(aBufferBeforeTheFirstConfigureIsAnError);
    RUN(aBufferBeforeTheAckIsAnError);
    RUN(theFirstBufferAfterTheAckMaps);
    RUN(anUnknownSerialIsAnError);
    RUN(ackingANewerSerialDropsTheOlderOnes);
    RUN(aNullBufferUnmapsAndNeedsANewInitialCommit);
    RUN(theSameConfigureIsNotSentTwice);
    return CHECK_DONE();
}
