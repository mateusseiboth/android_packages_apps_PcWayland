// A client buffer (wl_shm or linux-dmabuf) as the compositor sees it.
// Two counts keep it alive: refs (a surface state points at it) and locks (the compositor still
// reads it). wl_buffer.release goes out when the last lock goes; the object itself goes when the
// client destroyed the wl_buffer and nothing refers to it any more.
#pragma once

#include <wayland-server-core.h>

#include <cstdint>
#include <functional>
#include <memory>

#include "core/gralloc_handle.h"

namespace pcwl {

class Buffer {
public:
    enum class Kind { Shm, Dmabuf };

    // The Buffer of a wl_buffer resource: dmabuf buffers carry one, shm buffers get one on first use.
    // nullptr for anything else.
    static Buffer* fromResource(wl_resource* resource);
    static Buffer* createDmabuf(wl_client* client, uint32_t id, DmabufBuffer planes);
    static bool isDmabufResource(wl_resource* resource);

    Kind kind() const { return kind_; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    uint32_t drmFormat() const { return drmFormat_; }
    bool isAlive() const { return resource_ != nullptr; }
    wl_resource* resource() const { return resource_; }

    // Reads shm pixels between wl_shm_buffer_begin_access and end_access. False without an shm buffer.
    bool readShm(const std::function<void(const uint8_t* data, int32_t stride)>& reader) const;
    const DmabufBuffer& dmabuf() const { return dmabuf_; }

    void ref();
    void unref();
    void lock();
    void unlock();

    // A presenter's own data for this buffer (an imported AHardwareBuffer); dropped with the buffer.
    std::shared_ptr<void> sceneData;

    ~Buffer();

private:
    Buffer() = default;
    static void onDestroyed(wl_listener* listener, void* data);
    void forgetResource();
    void deleteWhenUnused();

    Kind kind_ = Kind::Shm;
    // wl_container_of needs a standard-layout owner: the listener lives in this small struct.
    struct DestroyListener {
        wl_listener listener;
        Buffer* buffer;
    };

    wl_resource* resource_ = nullptr;
    DestroyListener destroyListener_{{}, this};
    int32_t width_ = 0;
    int32_t height_ = 0;
    uint32_t drmFormat_ = 0;
    DmabufBuffer dmabuf_{};
    int refs_ = 0;
    int locks_ = 0;
};

// Keeps a Buffer referenced while a surface state points at it.
class BufferRef {
public:
    BufferRef() = default;
    explicit BufferRef(Buffer* buffer);
    BufferRef(const BufferRef& other);
    BufferRef& operator=(const BufferRef& other);
    ~BufferRef();

    Buffer* get() const { return buffer_; }
    explicit operator bool() const { return buffer_ != nullptr; }

private:
    Buffer* buffer_ = nullptr;
};

}  // namespace pcwl
