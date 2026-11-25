#include "core/dmabuf_check.h"

#include "core/formats.h"

namespace pcwl {
namespace {

bool fits(const DmabufPlane& plane, const DmabufBuffer& buffer, uint32_t bytesPerPixel) {
    uint64_t rowBytes = uint64_t(buffer.width) * bytesPerPixel;
    uint64_t needed = uint64_t(plane.offset) + uint64_t(plane.stride) * uint64_t(buffer.height - 1) + rowBytes;
    return plane.stride >= rowBytes && needed <= plane.size;
}

}  // namespace

DmabufProblem checkDmabuf(const DmabufBuffer& buffer) {
    if (buffer.width <= 0 || buffer.height <= 0) return DmabufProblem::BadSize;
    auto info = findFormat(buffer.format);
    if (!info) return DmabufProblem::BadFormat;
    if (buffer.planes.size() != 1) return DmabufProblem::BadPlanes;
    if (!isSinglePlaneModifier(buffer.modifier)) return DmabufProblem::BadModifier;
    // Tiled layouts pad rows and tiles in ways only the driver knows: check linear buffers exactly.
    bool isLinear = buffer.modifier == kModLinear || buffer.modifier == kModInvalid;
    const DmabufPlane& plane = buffer.planes[0];
    if (plane.offset >= plane.size) return DmabufProblem::OutOfBounds;
    if (isLinear && !fits(plane, buffer, info->bytesPerPixel)) return DmabufProblem::OutOfBounds;
    return DmabufProblem::None;
}

}  // namespace pcwl
