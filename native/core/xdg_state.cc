#include "core/xdg_state.h"

#include <algorithm>

namespace pcwl {

CommitResult XdgLifecycle::onCommit(bool hasBuffer) {
    if (!initialCommitDone_) {
        if (hasBuffer) return {XdgError::UnconfiguredBuffer, CommitAction::None};
        initialCommitDone_ = true;
        return {XdgError::None, CommitAction::SendConfigure};
    }
    if (hasBuffer && !hasAcked_) return {XdgError::UnconfiguredBuffer, CommitAction::None};
    if (hasBuffer && !mapped_) {
        mapped_ = true;
        return {XdgError::None, CommitAction::Map};
    }
    if (!hasBuffer && mapped_) {
        *this = XdgLifecycle{};
        return {XdgError::None, CommitAction::Unmap};
    }
    return {};
}

void XdgLifecycle::onConfigureSent(uint32_t serial, const Configure& configure) {
    pending_.push_back({serial, configure});
    lastSent_ = configure;
    hasSent_ = true;
}

XdgError XdgLifecycle::onAck(uint32_t serial) {
    auto found = std::find_if(pending_.begin(), pending_.end(),
                              [serial](const Pending& p) { return p.serial == serial; });
    if (found == pending_.end()) return XdgError::InvalidSerial;
    acked_ = found->configure;
    hasAcked_ = true;
    pending_.erase(pending_.begin(), found + 1);
    return XdgError::None;
}

bool XdgLifecycle::isNew(const Configure& configure) const {
    return !hasSent_ || !(configure == lastSent_);
}

}  // namespace pcwl
