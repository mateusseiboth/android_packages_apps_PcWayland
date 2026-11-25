// Checks a linux-dmabuf buffer before it becomes a wl_buffer: a format minigbm's handle can
// describe, one plane, a single-plane modifier, and planes that fit in their dmabufs.
// DmabufPlane::size holds the whole dmabuf size here (from lseek).
#pragma once

#include "core/gralloc_handle.h"

namespace pcwl {

enum class DmabufProblem { None, BadSize, BadFormat, BadPlanes, BadModifier, OutOfBounds };

DmabufProblem checkDmabuf(const DmabufBuffer& buffer);

}  // namespace pcwl
