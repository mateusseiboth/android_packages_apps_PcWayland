#include "core/dmabuf_check.h"
#include "core/formats.h"
#include "tests/check.hh"

using namespace pcwl;

static DmabufBuffer linearXrgb(uint64_t size) {
    return {64, 32, kDrmXrgb8888, kModLinear, {{5, 0, 256, size}}};
}

static void aWellFormedBufferPasses() {
    CHECK_EQ(checkDmabuf(linearXrgb(256 * 32)), DmabufProblem::None);
}

static void aTooSmallBufferFails() {
    CHECK_EQ(checkDmabuf(linearXrgb(256 * 31)), DmabufProblem::OutOfBounds);
}

static void anOffsetPastTheEndFails() {
    DmabufBuffer b = linearXrgb(256 * 32);
    b.planes[0].offset = 16;
    CHECK_EQ(checkDmabuf(b), DmabufProblem::OutOfBounds);
}

static void unknownFormatsFail() {
    DmabufBuffer b = linearXrgb(256 * 32);
    b.format = fourcc('N', 'V', '1', '2');
    CHECK_EQ(checkDmabuf(b), DmabufProblem::BadFormat);
}

static void extraPlanesFail() {
    DmabufBuffer b = linearXrgb(256 * 32);
    b.planes.push_back({6, 0, 64, 4096});
    CHECK_EQ(checkDmabuf(b), DmabufProblem::BadPlanes);
}

static void noPlanesFail() {
    DmabufBuffer b = linearXrgb(0);
    b.planes.clear();
    CHECK_EQ(checkDmabuf(b), DmabufProblem::BadPlanes);
}

static void emptySizesFail() {
    DmabufBuffer b = linearXrgb(256 * 32);
    b.width = 0;
    CHECK_EQ(checkDmabuf(b), DmabufProblem::BadSize);
}

static void auxPlaneModifiersFail() {
    DmabufBuffer b = linearXrgb(256 * 32);
    b.modifier = (uint64_t(0x02) << 56) | (uint64_t(1) << 13);
    CHECK_EQ(checkDmabuf(b), DmabufProblem::BadModifier);
}

static void aStrideTooSmallForTheWidthFails() {
    DmabufBuffer b = linearXrgb(256 * 32);
    b.planes[0].stride = 128;
    CHECK_EQ(checkDmabuf(b), DmabufProblem::OutOfBounds);
}

int main() {
    RUN(aWellFormedBufferPasses);
    RUN(aTooSmallBufferFails);
    RUN(anOffsetPastTheEndFails);
    RUN(unknownFormatsFail);
    RUN(extraPlanesFail);
    RUN(noPlanesFail);
    RUN(emptySizesFail);
    RUN(auxPlaneModifiersFail);
    RUN(aStrideTooSmallForTheWidthFails);
    return CHECK_DONE();
}
