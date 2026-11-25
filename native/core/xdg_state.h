// The xdg_surface rules every role shares: the initial commit, configure and ack, map and unmap.
// Plain state, no protocol objects: wl/xdg_shell.cc turns the results into events and errors.
#pragma once

#include <cstdint>
#include <deque>
#include <vector>

namespace pcwl {

// Values of xdg_toplevel.state.
enum class ToplevelState : uint32_t {
    Maximized = 1,
    Fullscreen = 2,
    Resizing = 3,
    Activated = 4,
    TiledLeft = 5,
    TiledRight = 6,
    TiledTop = 7,
    TiledBottom = 8,
    Suspended = 9,
};

// A configure in logical (surface) coordinates; 0 lets the client pick that dimension.
struct Configure {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<ToplevelState> states;

    bool operator==(const Configure&) const = default;
};

enum class XdgError { None, UnconfiguredBuffer, InvalidSerial };
enum class CommitAction { None, SendConfigure, Map, Unmap };

struct CommitResult {
    XdgError error = XdgError::None;
    CommitAction action = CommitAction::None;
};

class XdgLifecycle {
public:
    CommitResult onCommit(bool hasBuffer);
    void onConfigureSent(uint32_t serial, const Configure& configure);
    XdgError onAck(uint32_t serial);

    bool isNew(const Configure& configure) const;
    bool isMapped() const { return mapped_; }
    bool isInitialCommitDone() const { return initialCommitDone_; }
    bool hasAcked() const { return hasAcked_; }
    const Configure& acked() const { return acked_; }
    const Configure& lastSent() const { return lastSent_; }

private:
    struct Pending {
        uint32_t serial;
        Configure configure;
    };

    bool initialCommitDone_ = false;
    bool hasSent_ = false;
    bool hasAcked_ = false;
    bool mapped_ = false;
    std::deque<Pending> pending_;
    Configure acked_;
    Configure lastSent_;
};

}  // namespace pcwl
