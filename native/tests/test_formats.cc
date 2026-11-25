#include <cstring>

#include "core/formats.h"
#include "core/gralloc_handle.h"
#include "tests/check.hh"

using namespace pcwl;

static void shmCodesMapToDrmFourccs() {
    CHECK_EQ(drmFormatOfShm(0), kDrmArgb8888);
    CHECK_EQ(drmFormatOfShm(1), kDrmXrgb8888);
    CHECK_EQ(drmFormatOfShm(kDrmAbgr8888), kDrmAbgr8888);
}

static void argbIsAndroidBgra() {
    auto info = findFormat(kDrmArgb8888);
    CHECK(info.has_value());
    CHECK_EQ(info->halFormat, kHalBgra8888);
    CHECK(!info->isOpaque);
    CHECK_EQ(info->bytesPerPixel, 4u);
}

static void xrgbIsBgraShownOpaque() {
    auto info = findFormat(kDrmXrgb8888);
    CHECK(info.has_value());
    CHECK_EQ(info->halFormat, kHalBgra8888);
    CHECK(info->isOpaque);
}

static void unknownFormatsAreNotImportable() {
    CHECK(!findFormat(0x3231564e /* NV12 */).has_value());
}

static void compressedModifiersWithAuxPlanesAreDropped() {
    const uint64_t amdDcc = (uint64_t(0x02) << 56) | (uint64_t(1) << 13) | 0x5;
    const uint64_t amdTiled = (uint64_t(0x02) << 56) | 0x5;
    const uint64_t intelYCcs = (uint64_t(0x01) << 56) | 4;
    const uint64_t intelY = (uint64_t(0x01) << 56) | 2;
    CHECK(!isSinglePlaneModifier(amdDcc));
    CHECK(isSinglePlaneModifier(amdTiled));
    CHECK(!isSinglePlaneModifier(intelYCcs));
    CHECK(isSinglePlaneModifier(intelY));
    CHECK(isSinglePlaneModifier(kModLinear));
}

static void importableFormatsAlwaysOfferLinear() {
    std::vector<FormatModifier> egl = {
        {kDrmArgb8888, (uint64_t(0x02) << 56) | 0x5},
        {kDrmArgb8888, (uint64_t(0x02) << 56) | (uint64_t(1) << 13)},
        {0x3231564e, kModLinear},
    };
    auto out = importableFormats(egl);
    CHECK(contains(out, {kDrmArgb8888, (uint64_t(0x02) << 56) | 0x5}));
    CHECK(contains(out, {kDrmArgb8888, kModLinear}));
    CHECK(contains(out, {kDrmXrgb8888, kModLinear}));
    CHECK(!contains(out, {kDrmArgb8888, (uint64_t(0x02) << 56) | (uint64_t(1) << 13)}));
    CHECK(!contains(out, {0x3231564e, kModLinear}));
}

static void theFormatTableIsSixteenBytesAnEntry() {
    std::vector<FormatModifier> list = {{kDrmArgb8888, kModLinear}, {kDrmXrgb8888, 0x0102030405060708}};
    auto table = buildFormatTable(list);
    CHECK_EQ(table.size(), size_t(32));
    uint32_t format;
    uint64_t modifier;
    std::memcpy(&format, table.data() + 16, 4);
    std::memcpy(&modifier, table.data() + 24, 8);
    CHECK_EQ(format, kDrmXrgb8888);
    CHECK_EQ(modifier, uint64_t(0x0102030405060708));
}

static void theHandleCarriesOnePlaneAndTheMetadataRegion() {
    DmabufBuffer buffer{640, 480, kDrmXrgb8888, kModLinear, {{11, 0, 2560, 640 * 480 * 4}}};
    CrosHandle handle = buildCrosHandle(buffer, {0x80000001u, 12, 4096});
    CHECK_EQ(handle.numFds, 2);
    CHECK_EQ(handle.numInts, int(sizeof(CrosHandleBody) / 4) - 2);
    CHECK_EQ(handle.body.fds[0], 11);
    CHECK_EQ(handle.body.fds[1], 12);
    CHECK_EQ(handle.body.fds[2], -1);
    CHECK_EQ(handle.body.magic, kCrosGrallocMagic);
    CHECK_EQ(handle.body.width, 640u);
    CHECK_EQ(handle.body.strides[0], 2560u);
    CHECK_EQ(handle.body.pixel_stride, 640u);
    CHECK_EQ(handle.body.droid_format, int32_t(kHalBgra8888));
    CHECK_EQ(handle.body.num_planes, 1u);
    CHECK_EQ(handle.body.reserved_region_size, uint64_t(4096));
    CHECK_EQ(handle.body.total_size, uint64_t(4096 + 640 * 480 * 4));
    CHECK_EQ(handle.body.id, 0x80000001u);
}

static void bufferIdsNeverReachTheAllocatorsRange() {
    BufferIds ids(10);
    uint32_t first = ids.next();
    uint32_t second = ids.next();
    CHECK(first & 0x80000000u);
    CHECK(first != second);
    CHECK_EQ((first >> 24) & 0x7f, 10u);
    BufferIds other(11);
    CHECK(other.next() != first);
}

int main() {
    RUN(shmCodesMapToDrmFourccs);
    RUN(argbIsAndroidBgra);
    RUN(xrgbIsBgraShownOpaque);
    RUN(unknownFormatsAreNotImportable);
    RUN(compressedModifiersWithAuxPlanesAreDropped);
    RUN(importableFormatsAlwaysOfferLinear);
    RUN(theFormatTableIsSixteenBytesAnEntry);
    RUN(theHandleCarriesOnePlaneAndTheMetadataRegion);
    RUN(bufferIdsNeverReachTheAllocatorsRange);
    return CHECK_DONE();
}
