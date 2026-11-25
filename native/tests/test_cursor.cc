#include "core/cursor.h"
#include "core/formats.h"
#include "tests/check.hh"

using namespace pcwl;

static void premultipliedArgbIsUnpremultiplied() {
    // Little-endian ARGB8888 bytes: B, G, R, A. Half transparent red, premultiplied.
    uint8_t pixels[] = {0, 0, 128, 128};
    auto out = cursorPixelsOf(pixels, 4, 1, 1, kDrmArgb8888);
    CHECK_EQ(out.size(), size_t(1));
    CHECK_EQ(out[0], 0x80ff0000u);
}

static void xrgbIsOpaque() {
    uint8_t pixels[] = {1, 2, 3, 0};
    auto out = cursorPixelsOf(pixels, 4, 1, 1, kDrmXrgb8888);
    CHECK_EQ(out[0], 0xff030201u);
}

static void abgrSwapsRedAndBlue() {
    uint8_t pixels[] = {10, 20, 30, 255};  // R, G, B, A
    auto out = cursorPixelsOf(pixels, 4, 1, 1, kDrmAbgr8888);
    CHECK_EQ(out[0], 0xff0a141eu);
}

static void theStrideSkipsPadding() {
    uint8_t pixels[] = {0, 0, 0, 255, 9, 9, 9, 9, 255, 255, 255, 255, 9, 9, 9, 9};
    auto out = cursorPixelsOf(pixels, 8, 1, 2, kDrmArgb8888);
    CHECK_EQ(out[0], 0xff000000u);
    CHECK_EQ(out[1], 0xffffffffu);
}

static void unknownFormatsGiveNothing() {
    uint8_t pixels[] = {0, 0};
    CHECK(cursorPixelsOf(pixels, 2, 1, 1, kDrmRgb565).empty());
}

int main() {
    RUN(premultipliedArgbIsUnpremultiplied);
    RUN(xrgbIsOpaque);
    RUN(abgrSwapsRedAndBlue);
    RUN(theStrideSkipsPadding);
    RUN(unknownFormatsGiveNothing);
    return CHECK_DONE();
}
