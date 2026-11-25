#include "wl/buffer.h"

#include <unistd.h>
#include <wayland-server-protocol.h>
#include <wayland-server.h>

#include "core/formats.h"

namespace pcwl {
namespace {

void destroyBuffer(wl_client*, wl_resource* resource) { wl_resource_destroy(resource); }

const struct wl_buffer_interface kDmabufBufferImpl = {destroyBuffer};

}  // namespace

Buffer* Buffer::fromResource(wl_resource* resource) {
    if (!resource) return nullptr;
    if (isDmabufResource(resource)) return static_cast<Buffer*>(wl_resource_get_user_data(resource));
    wl_listener* listener = wl_resource_get_destroy_listener(resource, &Buffer::onDestroyed);
    if (listener) {
        DestroyListener* owner = wl_container_of(listener, owner, listener);
        return owner->buffer;
    }
    wl_shm_buffer* shm = wl_shm_buffer_get(resource);
    if (!shm) return nullptr;
    auto* buffer = new Buffer();
    buffer->kind_ = Kind::Shm;
    buffer->resource_ = resource;
    buffer->width_ = wl_shm_buffer_get_width(shm);
    buffer->height_ = wl_shm_buffer_get_height(shm);
    buffer->drmFormat_ = drmFormatOfShm(wl_shm_buffer_get_format(shm));
    buffer->destroyListener_.listener.notify = &Buffer::onDestroyed;
    wl_resource_add_destroy_listener(resource, &buffer->destroyListener_.listener);
    return buffer;
}

bool Buffer::isDmabufResource(wl_resource* resource) {
    return wl_resource_instance_of(resource, &wl_buffer_interface, &kDmabufBufferImpl);
}

Buffer* Buffer::createDmabuf(wl_client* client, uint32_t id, DmabufBuffer planes) {
    wl_resource* resource = wl_resource_create(client, &wl_buffer_interface, 1, id);
    if (!resource) return nullptr;
    auto* buffer = new Buffer();
    buffer->kind_ = Kind::Dmabuf;
    buffer->resource_ = resource;
    buffer->width_ = planes.width;
    buffer->height_ = planes.height;
    buffer->drmFormat_ = planes.format;
    buffer->dmabuf_ = std::move(planes);
    wl_resource_set_implementation(resource, &kDmabufBufferImpl, buffer, nullptr);
    buffer->destroyListener_.listener.notify = &Buffer::onDestroyed;
    wl_resource_add_destroy_listener(resource, &buffer->destroyListener_.listener);
    return buffer;
}

void Buffer::onDestroyed(wl_listener* listener, void*) {
    DestroyListener* owner = wl_container_of(listener, owner, listener);
    owner->buffer->forgetResource();
}

void Buffer::forgetResource() {
    wl_list_remove(&destroyListener_.listener.link);
    resource_ = nullptr;
    deleteWhenUnused();
}

bool Buffer::readShm(const std::function<void(const uint8_t*, int32_t)>& reader) const {
    if (kind_ != Kind::Shm || !resource_) return false;
    wl_shm_buffer* shm = wl_shm_buffer_get(resource_);
    if (!shm) return false;
    wl_shm_buffer_begin_access(shm);
    reader(static_cast<const uint8_t*>(wl_shm_buffer_get_data(shm)), wl_shm_buffer_get_stride(shm));
    wl_shm_buffer_end_access(shm);
    return true;
}

void Buffer::ref() { refs_++; }

void Buffer::unref() {
    refs_--;
    deleteWhenUnused();
}

void Buffer::lock() { locks_++; }

void Buffer::unlock() {
    if (--locks_ == 0 && resource_) wl_buffer_send_release(resource_);
    deleteWhenUnused();
}

void Buffer::deleteWhenUnused() {
    if (!resource_ && refs_ <= 0 && locks_ <= 0) delete this;
}

Buffer::~Buffer() {
    for (const DmabufPlane& plane : dmabuf_.planes) close(plane.fd);
}

BufferRef::BufferRef(Buffer* buffer) : buffer_(buffer) {
    if (buffer_) buffer_->ref();
}

BufferRef::BufferRef(const BufferRef& other) : BufferRef(other.buffer_) {}

BufferRef& BufferRef::operator=(const BufferRef& other) {
    if (other.buffer_) other.buffer_->ref();
    if (buffer_) buffer_->unref();
    buffer_ = other.buffer_;
    return *this;
}

BufferRef::~BufferRef() {
    if (buffer_) buffer_->unref();
}

}  // namespace pcwl
