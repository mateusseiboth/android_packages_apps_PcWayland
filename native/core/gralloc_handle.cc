#include "core/gralloc_handle.h"

#include "core/formats.h"

namespace pcwl {

void setPlaneSizes(std::vector<DmabufPlane>& planes) {
    for (size_t i = 0; i < planes.size(); i++) {
        bool isNextInThisDmabuf = i + 1 < planes.size() && planes[i + 1].offset != 0;
        uint64_t end = isNextInThisDmabuf ? planes[i + 1].offset : planes[i].size;
        planes[i].size = end > planes[i].offset ? end - planes[i].offset : 0;
    }
}

CrosHandle buildCrosHandle(const DmabufBuffer& buffer, const HandleExtras& extras) {
    CrosHandle handle{};
    CrosHandleBody& b = handle.body;
    auto info = findFormat(buffer.format);
    for (int i = 0; i <= kCrosMaxPlanes; i++) b.fds[i] = -1;
    uint32_t planes = uint32_t(buffer.planes.size());
    uint64_t total = extras.reservedRegionSize;
    for (uint32_t i = 0; i < planes; i++) {
        const DmabufPlane& plane = buffer.planes[i];
        b.fds[i] = plane.fd;
        b.strides[i] = plane.stride;
        b.offsets[i] = plane.offset;
        b.sizes[i] = uint32_t(plane.size);
        total += plane.size;
    }
    b.fds[planes] = extras.metadataFd;
    uint32_t bytesPerPixel = info ? info->bytesPerPixel : 4;
    b.id = extras.id;
    b.width = uint32_t(buffer.width);
    b.height = uint32_t(buffer.height);
    b.format = info ? info->handleFormat : buffer.format;
    b.format_modifier = buffer.modifier;
    b.use_flags = kBoUseTexture | kBoUseScanout;
    b.magic = kCrosGrallocMagic;
    b.pixel_stride = planes ? buffer.planes[0].stride / bytesPerPixel : 0;
    b.droid_format = info ? int32_t(info->halFormat) : 0;
    b.usage = int64_t(kUsageGpuSampledImage | kUsageComposerOverlay);
    b.num_planes = planes;
    b.reserved_region_size = extras.reservedRegionSize;
    b.total_size = total;
    handle.numFds = int(planes) + 1;
    handle.numInts = int(sizeof(CrosHandleBody) / sizeof(int)) - handle.numFds;
    return handle;
}

uint32_t BufferIds::next() {
    counter_ = (counter_ + 1) & 0x00ffffffu;
    return 0x80000000u | (user_ << 24) | counter_;
}

}  // namespace pcwl
