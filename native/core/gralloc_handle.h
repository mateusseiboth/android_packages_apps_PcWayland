// minigbm's buffer handle (external/minigbm/cros_gralloc/cros_gralloc_handle.h) built around a
// client's dmabuf, so AHardwareBuffer_createFromHandle and SurfaceFlinger's mapper can import it.
// CrosHandleBody mirrors everything after native_handle_t; android/ checks the layout against the
// real header at compile time.
#pragma once

#include <cstdint>
#include <vector>

namespace pcwl {

constexpr uint32_t kCrosGrallocMagic = 0xABCDDCBA;
constexpr int kCrosMaxPlanes = 4;

struct DmabufPlane {
    int fd;
    uint32_t offset;
    uint32_t stride;
    uint64_t size;  // the whole dmabuf's bytes, until setPlaneSizes makes them the plane's
    uint64_t inode = 0;  // the dmabuf's: two fds of one dmabuf have the same
};

struct DmabufBuffer {
    int32_t width;
    int32_t height;
    uint32_t format;
    uint64_t modifier;
    std::vector<DmabufPlane> planes;
};

struct CrosHandleBody {
    int32_t fds[kCrosMaxPlanes + 1];
    uint32_t strides[kCrosMaxPlanes];
    uint32_t offsets[kCrosMaxPlanes];
    uint32_t sizes[kCrosMaxPlanes];
    uint32_t id;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t tiling;
    uint64_t format_modifier;
    uint64_t use_flags;
    uint32_t magic;
    uint32_t pixel_stride;
    int32_t droid_format;
    int64_t usage;
    uint32_t num_planes;
    uint64_t reserved_region_size;
    uint64_t total_size;
} __attribute__((packed));

struct CrosHandle {
    int numFds;
    int numInts;
    CrosHandleBody body;
};

struct HandleExtras {
    uint32_t id;
    int metadataFd;  // a zero-filled memfd of reservedRegionSize bytes: minigbm's shared metadata
    uint64_t reservedRegionSize;
};

// minigbm BO_USE_* and Android usage bits the imported buffer declares.
constexpr uint64_t kBoUseScanout = 1ull << 0;
constexpr uint64_t kBoUseTexture = 1ull << 5;
constexpr uint64_t kUsageGpuSampledImage = 1ull << 8;
constexpr uint64_t kUsageComposerOverlay = 1ull << 11;

// minigbm's plane sizes, from the dmabuf sizes: a plane runs up to the next plane when that one sits
// at an offset in the same dmabuf, else to the end of its own dmabuf.
void setPlaneSizes(std::vector<DmabufPlane>& planes);

CrosHandle buildCrosHandle(const DmabufBuffer& buffer, const HandleExtras& extras);

// Buffer ids for imported buffers. minigbm keys buffers by id in every process that imports
// them, so these stay apart from the allocator's counter (low values) and from other users.
class BufferIds {
public:
    explicit BufferIds(uint32_t androidUser) : user_(androidUser & 0x7f) {}
    uint32_t next();

private:
    uint32_t user_;
    uint32_t counter_ = 0;
};

}  // namespace pcwl
