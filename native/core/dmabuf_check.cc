#include "core/dmabuf_check.h"


#include "core/formats.h"

namespace pcwl {
namespace {

struct PlaneShape {
    uint64_t rowBytes;
    uint64_t rows;
};

// Plane 0 is the picture (luma for YUV); plane 1 the 4:2:0 chroma, a Cb Cr pair per two pixels.
PlaneShape shapeOf(const DmabufBuffer& buffer, const FormatInfo& info, size_t plane) {
    uint64_t width = uint64_t(buffer.width);
    uint64_t height = uint64_t(buffer.height);
    if (plane == 0) return {width * info.bytesPerPixel, height};
    return {(width + 1) / 2 * 2 * info.bytesPerPixel, (height + 1) / 2};
}

bool fits(const DmabufPlane& plane, PlaneShape shape) {
    uint64_t needed = uint64_t(plane.offset) + uint64_t(plane.stride) * (shape.rows - 1) + shape.rowBytes;
    return plane.stride >= shape.rowBytes && needed <= plane.size;
}

// Mesa (u_gralloc) reads plane i from the handle's fd number "planes before it at offset 0": a plane at
// a non-zero offset must be in the same dmabuf as that fd.
bool isReadFromItsDmabuf(const std::vector<DmabufPlane>& planes) {
    size_t fdIndex = 0;
    for (size_t i = 1; i < planes.size(); i++) {
        if (planes[i].offset == 0) fdIndex++;
        if (planes[i].inode != planes[fdIndex].inode) return false;
    }
    return true;
}

bool isInBounds(const DmabufBuffer& buffer, const FormatInfo& info, bool isLinear) {
    for (size_t i = 0; i < buffer.planes.size(); i++) {
        const DmabufPlane& plane = buffer.planes[i];
        if (plane.offset >= plane.size) return false;
        if (isLinear && !fits(plane, shapeOf(buffer, info, i))) return false;
    }
    return true;
}

}  // namespace

DmabufProblem checkDmabuf(const DmabufBuffer& buffer) {
    if (buffer.width <= 0 || buffer.height <= 0) return DmabufProblem::BadSize;
    auto info = findFormat(buffer.format);
    if (!info) return DmabufProblem::BadFormat;
    if (buffer.planes.size() != planeCountOf(*info)) return DmabufProblem::BadPlanes;
    if (!isSinglePlaneModifier(buffer.modifier)) return DmabufProblem::BadModifier;
    // Tiled layouts pad rows and tiles in ways only the driver knows: check linear buffers exactly.
    bool isLinear = buffer.modifier == kModLinear || buffer.modifier == kModInvalid;
    if (!isInBounds(buffer, *info, isLinear)) return DmabufProblem::OutOfBounds;
    if (!isReadFromItsDmabuf(buffer.planes)) return DmabufProblem::SplitPlanes;
    return DmabufProblem::None;
}

}  // namespace pcwl
