#include "android/importer.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cros_gralloc_handle.h>
#include <cutils/native_handle.h>
#include <linux/dma-buf.h>
#include <log/log.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vndk/hardware_buffer.h>

#include <cstddef>
#include <cstring>

#include "core/formats.h"
#include "wl/buffer.h"

namespace pcwl {
namespace {

// minigbm's shared metadata (name, dataspace, blend mode, HDR data) plus room for client metadata.
// A zero-filled region is valid metadata: no name, unknown dataspace, no HDR.
constexpr uint64_t kMetadataRegionSize = 16 * 1024;

static_assert(sizeof(cros_gralloc_handle) - sizeof(native_handle_t) == sizeof(CrosHandleBody),
              "CrosHandleBody no longer mirrors minigbm's cros_gralloc_handle");
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(cros_gralloc_handle, magic) - sizeof(native_handle_t) ==
              offsetof(CrosHandleBody, magic));
static_assert(offsetof(cros_gralloc_handle, total_size) - sizeof(native_handle_t) ==
              offsetof(CrosHandleBody, total_size));
#pragma clang diagnostic pop

constexpr uint64_t kComposerUsage =
    AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;

int createMetadataRegion() {
    int fd = memfd_create("pc-wayland gralloc metadata", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, off_t(kMetadataRegionSize)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

native_handle_t* nativeHandleOf(const CrosHandle& handle) {
    native_handle_t* nh = native_handle_create(handle.numFds, handle.numInts);
    if (nh) std::memcpy(&nh->data[0], &handle.body, sizeof handle.body);
    return nh;
}

// SurfaceFlinger aborts on a buffer its GPU cannot sample, taking the whole screen down. Each imported
// buffer is turned into an EGLImage here first, by the same driver, and refused when that fails.
bool isSampleable(AHardwareBuffer* buffer) {
    static EGLDisplay display = [] {
        EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        return d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr) ? d : EGL_NO_DISPLAY;
    }();
    static auto getClientBuffer = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
        eglGetProcAddress("eglGetNativeClientBufferANDROID"));
    static auto createImage = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    static auto destroyImage = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    if (display == EGL_NO_DISPLAY || !getClientBuffer || !createImage || !destroyImage) return false;
    const EGLint attributes[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLImageKHR image = createImage(display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, getClientBuffer(buffer),
                                    attributes);
    if (image == EGL_NO_IMAGE_KHR) return false;
    destroyImage(display, image);
    return true;
}

}  // namespace

AHardwareBuffer* importDmabuf(const Buffer& buffer, BufferIds& ids) {
    auto info = findFormat(buffer.drmFormat());
    if (!info) return nullptr;
    int metadataFd = createMetadataRegion();
    if (metadataFd < 0) return nullptr;
    DmabufBuffer planes = buffer.dmabuf();
    setPlaneSizes(planes.planes);
    CrosHandle handle = buildCrosHandle(planes, {ids.next(), metadataFd, kMetadataRegionSize});
    native_handle_t* nh = nativeHandleOf(handle);
    AHardwareBuffer_Desc desc{};
    desc.width = uint32_t(buffer.width());
    desc.height = uint32_t(buffer.height());
    desc.layers = 1;
    desc.format = info->halFormat;
    desc.usage = kComposerUsage;
    desc.stride = handle.body.pixel_stride;
    AHardwareBuffer* out = nullptr;
    int error = nh ? AHardwareBuffer_createFromHandle(&desc, nh, AHARDWAREBUFFER_CREATE_FROM_HANDLE_METHOD_CLONE, &out)
                   : -1;
    if (nh) native_handle_delete(nh);  // the plane fds stay with the Buffer, the clone has its own
    close(metadataFd);
    if (error != 0) ALOGW("dmabuf %dx%d format 0x%x modifier 0x%llx: the gralloc refused it (%d)",
                          buffer.width(), buffer.height(), buffer.drmFormat(),
                          static_cast<unsigned long long>(planes.modifier), error);
    if (error != 0) return nullptr;
    // Mesa converts YUV with the dataspace in minigbm's metadata (BT.601 when it is unknown).
    int32_t dataSpace = dataSpaceOf(buffer.drmFormat(), buffer.width(), buffer.height());
    if (dataSpace != kDataSpaceUnknown) AHardwareBuffer_setDataSpace(out, static_cast<ADataSpace>(dataSpace));
    if (!isSampleable(out)) {
        ALOGW("dmabuf %dx%d format 0x%x modifier 0x%llx: the GPU cannot sample it, not shown",
              buffer.width(), buffer.height(), buffer.drmFormat(), static_cast<unsigned long long>(planes.modifier));
        AHardwareBuffer_release(out);
        return nullptr;
    }
    return out;
}

int exportReadFence(const Buffer& buffer) {
    const auto& planes = buffer.dmabuf().planes;
    if (planes.empty()) return -1;
    dma_buf_export_sync_file request{};
    request.flags = DMA_BUF_SYNC_READ;
    request.fd = -1;
    if (ioctl(planes[0].fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &request) != 0) return -1;
    return request.fd;
}

AHardwareBuffer* allocateShmTarget(int32_t width, int32_t height, uint32_t drmFormat) {
    auto info = findFormat(drmFormat);
    if (!info) return nullptr;
    AHardwareBuffer_Desc desc{};
    desc.width = uint32_t(width);
    desc.height = uint32_t(height);
    desc.layers = 1;
    desc.format = info->halFormat;
    desc.usage = kComposerUsage | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
    AHardwareBuffer* out = nullptr;
    return AHardwareBuffer_allocate(&desc, &out) == 0 ? out : nullptr;
}

bool copyShm(const Buffer& buffer, AHardwareBuffer* target, const Region& damage, int fence,
             int* acquireFence) {
    *acquireFence = -1;
    AHardwareBuffer_Desc desc{};
    AHardwareBuffer_describe(target, &desc);
    auto info = findFormat(buffer.drmFormat());
    uint32_t bpp = info ? info->bytesPerPixel : 4;
    void* address = nullptr;
    if (AHardwareBuffer_lock(target, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, fence, nullptr, &address) != 0) {
        return false;
    }
    auto* out = static_cast<uint8_t*>(address);
    size_t outStride = size_t(desc.stride) * bpp;
    bool isRead = buffer.readShm([&](const uint8_t* data, int32_t stride) {
        for (const Rect& r : damage.rects()) {
            for (int32_t y = r.y; y < r.y + r.h; y++) {
                std::memcpy(out + size_t(y) * outStride + size_t(r.x) * bpp,
                            data + size_t(y) * size_t(stride) + size_t(r.x) * bpp, size_t(r.w) * bpp);
            }
        }
    });
    int32_t unlockFence = -1;
    AHardwareBuffer_unlock(target, &unlockFence);
    *acquireFence = unlockFence;
    return isRead;
}

}  // namespace pcwl
