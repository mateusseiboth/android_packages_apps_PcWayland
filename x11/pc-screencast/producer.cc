#include "producer.h"

#include <fcntl.h>
#include <linux/dma-buf.h>
#include <signal.h>
#include <spa/buffer/meta.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace pccast {
namespace {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return uint32_t(a) | uint32_t(b) << 8 | uint32_t(c) << 16 | uint32_t(d) << 24;
}

// Android's RGBX_8888 is DRM's XBGR8888 (bytes R G B X), SPA's RGBx; the others in case the gralloc picks them.
struct FormatPair {
    uint32_t drm;
    spa_video_format spa;
};
constexpr FormatPair kFormats[] = {
    {fourcc('X', 'B', '2', '4'), SPA_VIDEO_FORMAT_RGBx},
    {fourcc('A', 'B', '2', '4'), SPA_VIDEO_FORMAT_RGBA},
    {fourcc('X', 'R', '2', '4'), SPA_VIDEO_FORMAT_BGRx},
    {fourcc('A', 'R', '2', '4'), SPA_VIDEO_FORMAT_BGRA},
};
constexpr uint32_t kBytesPerPixel = 4;
constexpr uint64_t kModifierLinear = 0;
constexpr uint32_t kMaxFps = 60;
constexpr uint32_t kMaxSlots = 16;
constexpr int kMemfdBuffers = 4;
constexpr uint64_t kTickMs = 100;
// Android sends its first buffer with the first frame of the mirror, right after the person agreed.
constexpr uint64_t kStartTimeoutMs = 10000;

spa_video_format spaFormatOf(uint32_t drm) {
    auto found = std::find_if(std::begin(kFormats), std::end(kFormats), [drm](const FormatPair& p) { return p.drm == drm; });
    return found == std::end(kFormats) ? SPA_VIDEO_FORMAT_UNKNOWN : found->spa;
}

uint64_t sizeOf(int fd) {
    off_t end = lseek(fd, 0, SEEK_END);
    return end > 0 ? uint64_t(end) : 0;
}

void syncDmabuf(int fd, uint64_t flags) {
    dma_buf_sync sync{};
    sync.flags = flags;
    while (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) < 0 && (errno == EINTR || errno == EAGAIN)) {
    }
}

timespec timespecOf(uint64_t ms) { return {time_t(ms / 1000), long(ms % 1000) * 1000000}; }

Producer& producerOf(void* data) { return *static_cast<Producer*>(data); }

void onStateChangedEvent(void* data, pw_stream_state, pw_stream_state state, const char* error) {
    producerOf(data).onStateChanged(state, error);
}
void onParamChangedEvent(void* data, uint32_t id, const spa_pod* param) { producerOf(data).onParamChanged(id, param); }
void onAddBufferEvent(void* data, pw_buffer* buffer) { producerOf(data).onAddBuffer(buffer); }
void onRemoveBufferEvent(void* data, pw_buffer* buffer) { producerOf(data).onRemoveBuffer(buffer); }
void onProcessEvent(void* data) { producerOf(data).onProcess(); }
void onSocketEvent(void* data, int, uint32_t mask) { producerOf(data).onSocket(mask); }
void onTickEvent(void* data, uint64_t) { producerOf(data).onTick(); }
void onStartTimeoutEvent(void* data, uint64_t) { producerOf(data).onStartTimeout(); }
void onSignalEvent(void* data, int) { producerOf(data).quit(0); }

pw_stream_events makeStreamEvents() {
    pw_stream_events events{};
    events.version = PW_VERSION_STREAM_EVENTS;
    events.state_changed = onStateChangedEvent;
    events.param_changed = onParamChangedEvent;
    events.add_buffer = onAddBufferEvent;
    events.remove_buffer = onRemoveBufferEvent;
    events.process = onProcessEvent;
    return events;
}
const pw_stream_events kStreamEvents = makeStreamEvents();

const spa_pod* buildFormat(spa_pod_builder* builder, const Shape& shape, bool hasModifier) {
    spa_rectangle size = SPA_RECTANGLE(shape.width, shape.height);
    spa_fraction rate = SPA_FRACTION(0, 1);
    spa_fraction maxRate = SPA_FRACTION(kMaxFps, 1);
    spa_fraction minRate = SPA_FRACTION(1, 1);
    spa_pod_frame frame;
    spa_pod_builder_push_object(builder, &frame, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(builder, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video), SPA_FORMAT_mediaSubtype,
                        SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw), SPA_FORMAT_VIDEO_format, SPA_POD_Id(spaFormatOf(shape.drmFormat)),
                        SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&size), SPA_FORMAT_VIDEO_framerate,
                        SPA_POD_Fraction(&rate), SPA_FORMAT_VIDEO_maxFramerate,
                        SPA_POD_CHOICE_RANGE_Fraction(&maxRate, &minRate, &maxRate), 0);
    if (hasModifier) {
        spa_pod_builder_prop(builder, SPA_FORMAT_VIDEO_modifier, SPA_POD_PROP_FLAG_MANDATORY);
        spa_pod_builder_long(builder, int64_t(shape.modifier));
    }
    return static_cast<const spa_pod*>(spa_pod_builder_pop(builder, &frame));
}

const spa_pod* buildBuffers(spa_pod_builder* builder, int count, int minimum, int maximum, uint32_t planes,
                            uint32_t stride, uint32_t height, uint32_t dataType) {
    return static_cast<const spa_pod*>(spa_pod_builder_add_object(
        builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers, SPA_PARAM_BUFFERS_buffers,
        SPA_POD_CHOICE_RANGE_Int(count, minimum, maximum), SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(int(planes)),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int(int(stride * height)), SPA_PARAM_BUFFERS_stride, SPA_POD_Int(int(stride)),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(int(1u << dataType))));
}

const spa_pod* buildHeaderMeta(spa_pod_builder* builder) {
    return static_cast<const spa_pod*>(spa_pod_builder_add_object(
        builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta, SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
        SPA_PARAM_META_size, SPA_POD_Int(int(sizeof(spa_meta_header)))));
}

}  // namespace

Producer::Producer(pw_main_loop* loop, int socket) : loop_(loop), socket_(socket) {
    pw_loop* l = pw_main_loop_get_loop(loop);
    pw_properties* props = pw_properties_new(PW_KEY_MEDIA_CLASS, "Video/Source", PW_KEY_NODE_NAME, "pc-screencast",
                                             PW_KEY_NODE_DESCRIPTION, "Android screen", nullptr);
    stream_ = pw_stream_new_simple(l, "pc-screencast", props, &kStreamEvents, this);
    socketSource_ = pw_loop_add_io(l, socket, SPA_IO_IN | SPA_IO_HUP | SPA_IO_ERR, false, onSocketEvent, this);
    tick_ = pw_loop_add_timer(l, onTickEvent, this);
    startTimer_ = pw_loop_add_timer(l, onStartTimeoutEvent, this);
    signals_[0] = pw_loop_add_signal(l, SIGTERM, onSignalEvent, this);
    signals_[1] = pw_loop_add_signal(l, SIGINT, onSignalEvent, this);
    timespec tick = timespecOf(kTickMs), start = timespecOf(kStartTimeoutMs);
    pw_loop_update_timer(l, tick_, &tick, &tick, false);
    pw_loop_update_timer(l, startTimer_, &start, nullptr, false);
    if (!stream_) quit(1);
}

Producer::~Producer() {
    pw_loop* l = pw_main_loop_get_loop(loop_);
    if (stream_) pw_stream_destroy(stream_);  // removes every buffer first
    for (auto& [id, slot] : slots_) closeSlot(slot);
    for (spa_source* source : {socketSource_, tick_, startTimer_, signals_[0], signals_[1]})
        if (source) pw_loop_destroy_source(l, source);
}

void Producer::quit(int code) {
    exitCode_ = exitCode_ ? exitCode_ : code;
    pw_main_loop_quit(loop_);
}

// ---- the cast socket ----------------------------------------------------------------------------

void Producer::onSocket(uint32_t mask) {
    Message message;
    std::vector<int> fds;
    for (;;) {
        int r = receiveMessage(socket_, message, fds);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !(mask & (SPA_IO_HUP | SPA_IO_ERR))) break;
        if (r <= 0) return quit(0);  // Android ended the cast (its Stop, or the session)
        using Handler = void (*)(Producer&, const Message&, std::vector<int>&);
        static const std::map<uint32_t, Handler> kHandlers = {
            {kMessageBuffer, [](Producer& p, const Message& m, std::vector<int>& f) { p.onBuffer(m, f); }},
            {kMessageFrame, [](Producer& p, const Message& m, std::vector<int>&) { p.onFrame(m); }},
            {kMessageClear, [](Producer& p, const Message&, std::vector<int>&) { p.onClear(); }},
        };
        auto handler = kHandlers.find(message.type);
        if (handler != kHandlers.end()) handler->second(*this, message, fds);
        for (int fd : fds)
            if (fd >= 0) close(fd);
    }
    drain();
}

void Producer::onBuffer(const Message& message, std::vector<int>& fds) {
    bool isValid = message.planes > 0 && message.planes <= kMaxPlanes && fds.size() >= message.planes &&
                   spaFormatOf(message.format) != SPA_VIDEO_FORMAT_UNKNOWN && message.width && message.height;
    if (!isValid || countLiveSlots() >= kMaxSlots || slots_.count(message.slot)) {
        std::fprintf(stderr, "pc-screencast: buffer %u refused (format 0x%x, %u planes)\n", message.slot,
                     message.format, message.planes);
        return;
    }
    Slot& slot = slots_[message.slot];
    slot.info = message;
    for (uint32_t p = 0; p < message.planes; p++) {
        slot.fds[p] = fds[p];
        slot.sizes[p] = sizeOf(fds[p]);
        fds[p] = -1;
    }
    Shape shape{message.format, message.width, message.height, message.modifier};
    if (!isConnected_) {
        shape_ = shape;
        return connect();
    }
    if (shape != shape_) {
        shape_ = shape;
        return announceFormats();
    }
    if (isDmabuf_) announceBuffers();
}

// Only the newest frame waits: an older one that process() did not take yet goes back to Android. It waits for a
// consumer too: Android draws nothing while the screen does not change, so it is the picture a consumer that
// connects later starts with.
void Producer::onFrame(const Message& message) {
    auto found = slots_.find(message.slot);
    if (found == slots_.end() || found->second.isStale) return release(message.slot);
    if (pending_) release(*pending_);
    pending_ = message.slot;
    pendingSequence_ = message.sequence;
    pendingTimeNs_ = message.timeNs;
    if (state_ == PW_STREAM_STATE_STREAMING) pw_stream_trigger_process(stream_);
}

// Android forgot its buffers: those the stream still has go when it lets them go.
void Producer::onClear() {
    if (pending_) pending_.reset();
    std::vector<uint32_t> unbound;
    for (auto& [id, slot] : slots_) {
        slot.isStale = true;
        if (!slot.bound) unbound.push_back(id);
    }
    for (uint32_t id : unbound) eraseSlot(id);
}

void Producer::release(uint32_t slot) {
    if (!sendRelease(socket_, slot)) quit(0);
}

void Producer::eraseSlot(uint32_t id) {
    auto found = slots_.find(id);
    if (found == slots_.end()) return;
    closeSlot(found->second);
    slots_.erase(found);
}

void Producer::closeSlot(Slot& slot) {
    if (slot.map) munmap(slot.map, slot.sizes[0]);
    slot.map = nullptr;
    for (int& fd : slot.fds) {
        if (fd >= 0) close(fd);
        fd = -1;
    }
}

uint32_t Producer::countLiveSlots() const {
    return uint32_t(std::count_if(slots_.begin(), slots_.end(), [](const auto& entry) { return !entry.second.isStale; }));
}

void Producer::onStartTimeout() {
    if (isConnected_) return;
    std::fprintf(stderr, "pc-screencast: Android sent no frame\n");
    quit(1);
}

// ---- the stream ---------------------------------------------------------------------------------

std::vector<const spa_pod*> Producer::buildFormats(spa_pod_builder* builder) const {
    std::vector<const spa_pod*> formats = {buildFormat(builder, shape_, true)};
    if (shape_.modifier == kModifierLinear) formats.push_back(buildFormat(builder, shape_, false));
    return formats;
}

void Producer::connect() {
    uint8_t storage[2048];
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof storage);
    std::vector<const spa_pod*> formats = buildFormats(&builder);
    auto flags = pw_stream_flags(PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_ALLOC_BUFFERS);
    int r = pw_stream_connect(stream_, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, formats.data(), uint32_t(formats.size()));
    if (r < 0) {
        std::fprintf(stderr, "pc-screencast: cannot connect to PipeWire (%s)\n", std::strerror(-r));
        return quit(1);
    }
    isConnected_ = true;
}

void Producer::announceFormats() {
    uint8_t storage[2048];
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof storage);
    std::vector<const spa_pod*> formats = buildFormats(&builder);
    pw_stream_update_params(stream_, formats.data(), uint32_t(formats.size()));
}

// DmaBuf: exactly one stream buffer per buffer of Android's (the count changes as its pool grows). MemFd: our own.
Producer::BufferPlan Producer::planBuffers() const {
    auto live = std::find_if(slots_.begin(), slots_.end(), [](const auto& entry) { return !entry.second.isStale; });
    int count = int(countLiveSlots());
    if (isDmabuf_ && live != slots_.end())
        return {count, count, count, live->second.info.planes, live->second.info.strides[0], SPA_DATA_DmaBuf};
    return {kMemfdBuffers, 2, 8, 1, negotiatedWidth_ * kBytesPerPixel, SPA_DATA_MemFd};
}

// Not between a new size and its format: the plan would mix the new buffers' strides with the old height.
void Producer::announceBuffers() {
    bool isFormatOfShape = negotiatedWidth_ == shape_.width && negotiatedHeight_ == shape_.height;
    if (!hasFormat_ || !isFormatOfShape || (isDmabuf_ && !countLiveSlots())) return;
    uint8_t storage[1024];
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof storage);
    BufferPlan plan = planBuffers();
    const spa_pod* params[] = {
        buildBuffers(&builder, plan.count, plan.minimum, plan.maximum, plan.planes, plan.stride, negotiatedHeight_,
                     plan.dataType),
        buildHeaderMeta(&builder),
    };
    pw_stream_update_params(stream_, params, 2);
}

void Producer::onStateChanged(pw_stream_state state, const char* error) {
    state_ = state;
    if (state == PW_STREAM_STATE_ERROR) {
        std::fprintf(stderr, "pc-screencast: %s\n", error ? error : "stream error");
        return quit(1);
    }
    if (state == PW_STREAM_STATE_UNCONNECTED && isConnected_) return quit(0);
    if (state == PW_STREAM_STATE_STREAMING && pending_) pw_stream_trigger_process(stream_);
    if (state != PW_STREAM_STATE_PAUSED && state != PW_STREAM_STATE_STREAMING) return;
    uint32_t node = pw_stream_get_node_id(stream_);
    if (isNodePrinted_ || node == SPA_ID_INVALID) return;
    // pc-portal answers Start with this node.
    std::printf("node %u\n", node);
    std::fflush(stdout);
    isNodePrinted_ = true;
}

void Producer::onParamChanged(uint32_t id, const spa_pod* param) {
    if (id != SPA_PARAM_Format) return;
    hasFormat_ = false;
    spa_video_info_raw info{};
    if (!param || spa_format_video_raw_parse(param, &info) < 0) return;
    isDmabuf_ = spa_pod_find_prop(param, nullptr, SPA_FORMAT_VIDEO_modifier) != nullptr;
    negotiatedWidth_ = info.size.width;
    negotiatedHeight_ = info.size.height;
    hasFormat_ = true;
    announceBuffers();
}

void Producer::onAddBuffer(pw_buffer* buffer) {
    auto* data = new BufferData();
    buffer->user_data = data;
    if (isDmabuf_) return bindSlot(buffer, *data);
    allocateMemfd(buffer, *data);
}

// The lowest live slot without a buffer becomes this one. More buffers than slots (a consumer that insists on
// more) share a slot's memory and are never queued.
void Producer::bindSlot(pw_buffer* buffer, BufferData& data) {
    auto isLive = [](const auto& entry) { return !entry.second.isStale; };
    auto free = std::find_if(slots_.begin(), slots_.end(), [](const auto& e) { return !e.second.isStale && !e.second.bound; });
    auto chosen = free != slots_.end() ? free : std::find_if(slots_.begin(), slots_.end(), isLive);
    if (chosen == slots_.end()) return;
    Slot& slot = chosen->second;
    if (free != slots_.end()) {
        data.slot = chosen->first;
        slot.bound = buffer;
    }
    if (!data.slot) data.fd = fcntl(slot.fds[0], F_DUPFD_CLOEXEC, 0);
    spa_buffer* b = buffer->buffer;
    for (uint32_t p = 0; p < std::min(slot.info.planes, b->n_datas); p++) {
        spa_data& d = b->datas[p];
        d.type = SPA_DATA_DmaBuf;
        d.flags = SPA_DATA_FLAG_READABLE;
        d.fd = data.slot ? slot.fds[p] : data.fd;
        d.mapoffset = 0;
        d.maxsize = uint32_t(slot.sizes[p]);
        d.data = nullptr;
    }
}

void Producer::allocateMemfd(pw_buffer* buffer, BufferData& data) {
    data.stride = negotiatedWidth_ * kBytesPerPixel;
    data.size = size_t(data.stride) * negotiatedHeight_;
    data.fd = memfd_create("pc-screencast", MFD_CLOEXEC);
    if (data.fd < 0 || ftruncate(data.fd, off_t(data.size)) < 0) return;
    void* map = mmap(nullptr, data.size, PROT_READ | PROT_WRITE, MAP_SHARED, data.fd, 0);
    data.map = map == MAP_FAILED ? nullptr : map;
    spa_data& d = buffer->buffer->datas[0];
    d.type = SPA_DATA_MemFd;
    d.flags = SPA_DATA_FLAG_READWRITE;
    d.fd = data.fd;
    d.mapoffset = 0;
    d.maxsize = uint32_t(data.size);
    d.data = data.map;
}

// A slot the consumer had goes back to Android; a slot from before a clear goes for good.
void Producer::onRemoveBuffer(pw_buffer* buffer) {
    owned_.erase(buffer);
    auto* data = static_cast<BufferData*>(buffer->user_data);
    buffer->user_data = nullptr;
    if (!data) return;
    if (data->map) munmap(data->map, data->size);
    if (data->fd >= 0) close(data->fd);
    std::optional<uint32_t> id = data->slot;
    delete data;
    auto found = id ? slots_.find(*id) : slots_.end();
    if (found == slots_.end()) return;
    found->second.bound = nullptr;
    if (found->second.isQueued) release(*id);
    found->second.isQueued = false;
    if (found->second.isStale) eraseSlot(*id);
}

void Producer::onProcess() { deliver(); }

// Buffers come back from the consumer without an event of their own: they are taken on every frame and tick, and a
// frame that found none tries again.
void Producer::onTick() {
    drain();
    if (pending_ && state_ == PW_STREAM_STATE_STREAMING) pw_stream_trigger_process(stream_);
}

void Producer::drain() {
    if (!hasFormat_) return;
    for (pw_buffer* buffer = pw_stream_dequeue_buffer(stream_); buffer; buffer = pw_stream_dequeue_buffer(stream_)) {
        owned_.insert(buffer);
        auto* data = static_cast<BufferData*>(buffer->user_data);
        auto found = data && data->slot ? slots_.find(*data->slot) : slots_.end();
        if (found == slots_.end() || !found->second.isQueued) continue;
        found->second.isQueued = false;
        release(found->first);
    }
}

pw_buffer* Producer::pickBuffer(const Slot& slot) const {
    if (isDmabuf_) return owned_.count(slot.bound) ? slot.bound : nullptr;
    return owned_.empty() ? nullptr : *owned_.begin();
}

bool Producer::fill(pw_buffer* buffer, Slot& slot) {
    if (!isDmabuf_) return copyFrame(buffer, slot);
    fillDmabuf(buffer, slot);
    return true;
}

// The newest frame to the consumer: with DmaBuf the slot stays the consumer's until its buffer comes back; a copy
// gives it back to Android at once.
void Producer::deliver() {
    drain();
    if (!pending_) return;
    uint32_t id = *pending_;
    pending_.reset();
    auto found = slots_.find(id);
    if (found == slots_.end()) return;
    Slot& slot = found->second;
    pw_buffer* buffer = pickBuffer(slot);
    if (!buffer) {
        pending_ = id;  // no buffer for it yet (the consumer holds them, or they are being negotiated): it waits
        return;
    }
    if (!fill(buffer, slot)) return release(id);
    stamp(buffer);
    owned_.erase(buffer);
    pw_stream_queue_buffer(stream_, buffer);
    slot.isQueued = isDmabuf_;
    if (!isDmabuf_) release(id);
}

void Producer::fillDmabuf(pw_buffer* buffer, const Slot& slot) {
    spa_buffer* b = buffer->buffer;
    for (uint32_t p = 0; p < std::min(slot.info.planes, b->n_datas); p++) {
        spa_chunk* chunk = b->datas[p].chunk;
        chunk->offset = slot.info.offsets[p];
        chunk->stride = int32_t(slot.info.strides[p]);
        chunk->size = slot.info.strides[p] * slot.info.height;
        chunk->flags = SPA_CHUNK_FLAG_NONE;
    }
}

// Linear buffers only (the MemFd format is offered for LINEAR alone): row by row, between the dmabuf's syncs.
bool Producer::copyFrame(pw_buffer* buffer, Slot& slot) {
    auto* data = static_cast<BufferData*>(buffer->user_data);
    if (!data || !data->map) return false;
    if (!slot.map && !slot.isMapFailed) {
        void* map = mmap(nullptr, slot.sizes[0], PROT_READ, MAP_SHARED, slot.fds[0], 0);
        slot.isMapFailed = map == MAP_FAILED;
        slot.map = slot.isMapFailed ? nullptr : map;
        if (slot.isMapFailed) std::fprintf(stderr, "pc-screencast: cannot map buffer %u (%s)\n", slot.info.slot, std::strerror(errno));
    }
    uint32_t rows = std::min(slot.info.height, negotiatedHeight_);
    uint32_t rowBytes = std::min({slot.info.width * kBytesPerPixel, data->stride, slot.info.strides[0]});
    uint64_t end = uint64_t(slot.info.offsets[0]) + uint64_t(rows) * slot.info.strides[0];
    if (!slot.map || !rows || end > slot.sizes[0] || size_t(rows) * data->stride > data->size) return false;
    syncDmabuf(slot.fds[0], DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    const auto* source = static_cast<const uint8_t*>(slot.map) + slot.info.offsets[0];
    auto* target = static_cast<uint8_t*>(data->map);
    for (uint32_t y = 0; y < rows; y++)
        std::memcpy(target + size_t(y) * data->stride, source + size_t(y) * slot.info.strides[0], rowBytes);
    syncDmabuf(slot.fds[0], DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
    spa_chunk* chunk = buffer->buffer->datas[0].chunk;
    chunk->offset = 0;
    chunk->stride = int32_t(data->stride);
    chunk->size = rows * data->stride;
    chunk->flags = SPA_CHUNK_FLAG_NONE;
    return true;
}

void Producer::stamp(pw_buffer* buffer) {
    auto* header = static_cast<spa_meta_header*>(
        spa_buffer_find_meta_data(buffer->buffer, SPA_META_Header, sizeof(spa_meta_header)));
    if (!header) return;
    header->flags = 0;
    header->offset = 0;
    header->pts = int64_t(pendingTimeNs_);
    header->dts_offset = 0;
    header->seq = pendingSequence_;
}

}  // namespace pccast
