// Client buffers as AHardwareBuffers. A dmabuf is wrapped (no copy) in a minigbm handle; wl_shm
// pixels are copied into buffers the presenter owns.
#pragma once

#include <android/hardware_buffer.h>

#include "core/gralloc_handle.h"
#include "core/region.h"

namespace pcwl {

class Buffer;

// Wraps the client's dmabuf; nullptr when the gralloc refuses it. The caller releases the result.
AHardwareBuffer* importDmabuf(const Buffer& buffer, BufferIds& ids);

// The GPU work the client queued on the dmabuf, as a sync_file fence for SurfaceFlinger (-1: none).
int exportReadFence(const Buffer& buffer);

// A CPU-writable buffer for shm copies, in the HAL format of `drmFormat`.
AHardwareBuffer* allocateShmTarget(int32_t width, int32_t height, uint32_t drmFormat);

// Copies `damage` (buffer pixels) from the shm buffer into `target`. `fence` is the target's release
// fence (-1 when free); it is consumed. `acquireFence` gets the fence SurfaceFlinger waits on (-1: ready).
bool copyShm(const Buffer& buffer, AHardwareBuffer* target, const Region& damage, int fence,
             int* acquireFence);

}  // namespace pcwl
