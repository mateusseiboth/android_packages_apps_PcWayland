// Pixel formats the compositor hands to SurfaceFlinger: DRM fourccs (Wayland) against Android HAL
// formats, which modifiers minigbm's gralloc can describe, and linux-dmabuf's format table.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace pcwl {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return uint32_t(a) | uint32_t(b) << 8 | uint32_t(c) << 16 | uint32_t(d) << 24;
}

constexpr uint32_t kDrmArgb8888 = fourcc('A', 'R', '2', '4');
constexpr uint32_t kDrmXrgb8888 = fourcc('X', 'R', '2', '4');
constexpr uint32_t kDrmAbgr8888 = fourcc('A', 'B', '2', '4');
constexpr uint32_t kDrmXbgr8888 = fourcc('X', 'B', '2', '4');
constexpr uint32_t kDrmRgb565 = fourcc('R', 'G', '1', '6');
constexpr uint32_t kDrmAbgr2101010 = fourcc('A', 'B', '3', '0');
constexpr uint32_t kDrmXbgr2101010 = fourcc('X', 'B', '3', '0');
constexpr uint32_t kDrmAbgr16161616f = fourcc('A', 'B', '4', 'H');

// android_pixel_format_t / AHardwareBuffer_Format values.
constexpr uint32_t kHalRgba8888 = 1;
constexpr uint32_t kHalRgbx8888 = 2;
constexpr uint32_t kHalRgb565 = 4;
constexpr uint32_t kHalBgra8888 = 5;
constexpr uint32_t kHalRgbaFp16 = 0x16;
constexpr uint32_t kHalRgba1010102 = 0x2b;

constexpr uint64_t kModLinear = 0;
constexpr uint64_t kModInvalid = 0x00ffffffffffffffull;

struct FormatInfo {
    uint32_t drmFormat;
    uint32_t halFormat;
    bool isOpaque;  // the alpha channel is padding: SurfaceFlinger must ignore it
    uint32_t bytesPerPixel;
    // The DRM format a gralloc handle states for halFormat. Android has no BGRX, so XRGB8888 travels as
    // ARGB8888 (same bytes, the layer marked opaque): Mesa refuses an image whose handle says XRGB8888
    // over a HAL BGRA buffer, and SurfaceFlinger aborts on a buffer it cannot texture.
    uint32_t handleFormat;
};

struct FormatModifier {
    uint32_t format;
    uint64_t modifier;
    bool operator==(const FormatModifier&) const = default;
};

// wl_shm.format: 0 and 1 are ARGB8888 and XRGB8888, every other value is the DRM fourcc itself.
uint32_t drmFormatOfShm(uint32_t shmFormat);
std::optional<FormatInfo> findFormat(uint32_t drmFormat);
const std::vector<FormatInfo>& knownFormats();

// minigbm's handle has one plane per format plane: modifiers that add compression planes (AMD DCC,
// Intel CCS) cannot travel through it.
bool isSinglePlaneModifier(uint64_t modifier);

// What linux-dmabuf offers: the EGL list (format, modifier) limited to formats we can describe and
// single-plane modifiers, plus LINEAR for every known format.
std::vector<FormatModifier> importableFormats(const std::vector<FormatModifier>& egl);
bool contains(const std::vector<FormatModifier>& list, FormatModifier wanted);

// zwp_linux_dmabuf_feedback_v1.format_table: 16 bytes per entry (format, padding, modifier).
std::vector<uint8_t> buildFormatTable(const std::vector<FormatModifier>& list);

}  // namespace pcwl
