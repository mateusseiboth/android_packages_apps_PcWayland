// Checks a linux-dmabuf buffer before it becomes a wl_buffer: a format minigbm's handle can
// describe, its planes (one for RGB, two for YUV), a single-plane modifier, and planes that fit in
// their dmabufs.
// DmabufPlane::size holds the whole dmabuf size here (from lseek).
#pragma once

#include "core/gralloc_handle.h"

namespace pcwl {

// SplitPlanes: a plane at an offset in another dmabuf than the plane Mesa would read it from.
enum class DmabufProblem { None, BadSize, BadFormat, BadPlanes, BadModifier, OutOfBounds, SplitPlanes };

DmabufProblem checkDmabuf(const DmabufBuffer& buffer);

}  // namespace pcwl
