// Work other threads (JNI calls from Android's threads, SurfaceFlinger's transaction callbacks) hand to
// the compositor thread, which owns every Wayland object. fd() is an eventfd for the event loop.
#pragma once

#include <functional>
#include <mutex>
#include <vector>

namespace pcwl {

class TaskQueue {
public:
    TaskQueue();
    ~TaskQueue();
    TaskQueue(const TaskQueue&) = delete;
    TaskQueue& operator=(const TaskQueue&) = delete;

    void post(std::function<void()> task);
    void runPending();
    int fd() const { return fd_; }

private:
    int fd_;
    std::mutex mutex_;
    std::vector<std::function<void()>> tasks_;
};

}  // namespace pcwl
