// pc-screencast's PipeWire side: a Video/Source stream (the driver of its graph) fed with Android's buffers.
// DmaBuf first: each of Android's buffers is one of the stream's, so a frame is only the slot's number and nothing
// is copied; the stream's buffers are negotiated again as Android's pool grows. MemFd when the consumer takes no
// dmabuf of that modifier (LINEAR only): each frame is copied out of Android's buffer (mmap, DMA_BUF_IOCTL_SYNC).
#pragma once

#include <pipewire/pipewire.h>
#include <spa/pod/builder.h>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "cast_socket.h"

namespace pccast {

// What Android's buffers look like; the formats offered follow it.
struct Shape {
    uint32_t drmFormat = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t modifier = 0;
    bool operator==(const Shape&) const = default;
};

class Producer {
public:
    Producer(pw_main_loop* loop, int socket);
    ~Producer();
    Producer(const Producer&) = delete;
    Producer& operator=(const Producer&) = delete;

    int exitCode() const { return exitCode_; }

    // pw_stream's events and the loop's sources (static trampolines in producer.cc).
    void onStateChanged(pw_stream_state state, const char* error);
    void onParamChanged(uint32_t id, const spa_pod* param);
    void onAddBuffer(pw_buffer* buffer);
    void onRemoveBuffer(pw_buffer* buffer);
    void onProcess();
    void onSocket(uint32_t mask);
    void onTick();
    void onStartTimeout();
    void quit(int code);

private:
    struct Slot {
        Message info{};
        int fds[kMaxPlanes] = {-1, -1, -1, -1};
        uint64_t sizes[kMaxPlanes] = {};
        void* map = nullptr;  // fd 0 read by MemFd copies
        bool isMapFailed = false;
        pw_buffer* bound = nullptr;  // the stream's buffer that is this slot (DmaBuf)
        bool isQueued = false;       // with the consumer
        bool isStale = false;        // from before a clear: goes once unbound
    };
    struct BufferPlan {
        int count;
        int minimum;
        int maximum;
        uint32_t planes;
        uint32_t stride;
        uint32_t dataType;
    };
    struct BufferData {
        std::optional<uint32_t> slot;
        int fd = -1;  // ours: a memfd, or a dup for a buffer with no slot of its own
        void* map = nullptr;
        size_t size = 0;
        uint32_t stride = 0;
    };

    void onBuffer(const Message& message, std::vector<int>& fds);
    void onFrame(const Message& message);
    void onClear();
    void connect();
    void announceFormats();
    void announceBuffers();
    BufferPlan planBuffers() const;
    std::vector<const spa_pod*> buildFormats(spa_pod_builder* builder) const;
    uint32_t countLiveSlots() const;
    void bindSlot(pw_buffer* buffer, BufferData& data);
    void allocateMemfd(pw_buffer* buffer, BufferData& data);
    void drain();
    void deliver();
    pw_buffer* pickBuffer(const Slot& slot) const;
    bool fill(pw_buffer* buffer, Slot& slot);
    bool copyFrame(pw_buffer* buffer, Slot& slot);
    void fillDmabuf(pw_buffer* buffer, const Slot& slot);
    void stamp(pw_buffer* buffer);
    void release(uint32_t slot);
    void eraseSlot(uint32_t slot);
    void closeSlot(Slot& slot);

    pw_main_loop* loop_;
    int socket_;
    pw_stream* stream_ = nullptr;
    spa_source* socketSource_ = nullptr;
    spa_source* tick_ = nullptr;
    spa_source* startTimer_ = nullptr;
    spa_source* signals_[2] = {};
    pw_stream_state state_ = PW_STREAM_STATE_UNCONNECTED;
    std::map<uint32_t, Slot> slots_;
    std::set<pw_buffer*> owned_;  // dequeued and not queued again: ours to fill
    Shape shape_;
    bool isConnected_ = false;
    bool hasFormat_ = false;
    bool isDmabuf_ = false;
    bool isNodePrinted_ = false;
    uint32_t negotiatedWidth_ = 0;
    uint32_t negotiatedHeight_ = 0;
    std::optional<uint32_t> pending_;  // the newest frame, until process() queues it
    uint64_t pendingSequence_ = 0;
    uint64_t pendingTimeNs_ = 0;
    int exitCode_ = 0;
};

}  // namespace pccast
