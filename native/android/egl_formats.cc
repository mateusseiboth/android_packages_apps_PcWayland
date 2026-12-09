#include "android/egl_formats.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace pcwl {
namespace {

// YUV is sampled only as an external texture, which is how SurfaceFlinger samples it: its
// external-only modifiers count. RGB keeps the modifiers a plain texture can take.
std::vector<FormatModifier> modifiersOf(EGLDisplay display, EGLint format,
                                        PFNEGLQUERYDMABUFMODIFIERSEXTPROC queryModifiers) {
    bool isYuv = findFormat(uint32_t(format))->isYuv;
    EGLint count = 0;
    queryModifiers(display, format, 0, nullptr, nullptr, &count);
    std::vector<EGLuint64KHR> modifiers(size_t(count > 0 ? count : 0));
    std::vector<EGLBoolean> externalOnly(modifiers.size());
    if (count > 0) queryModifiers(display, format, count, modifiers.data(), externalOnly.data(), &count);
    std::vector<FormatModifier> out;
    for (size_t i = 0; i < modifiers.size(); i++) {
        if (isYuv || !externalOnly[i]) out.push_back({uint32_t(format), modifiers[i]});
    }
    // No explicit modifiers: the driver imports with the buffer's implicit layout.
    if (modifiers.empty()) out.push_back({uint32_t(format), kModInvalid});
    return out;
}

}  // namespace

std::vector<FormatModifier> queryEglFormats() {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) return {};
    auto queryFormats = reinterpret_cast<PFNEGLQUERYDMABUFFORMATSEXTPROC>(
        eglGetProcAddress("eglQueryDmaBufFormatsEXT"));
    auto queryModifiers = reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(
        eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    if (!queryFormats || !queryModifiers) return {};
    EGLint count = 0;
    queryFormats(display, 0, nullptr, &count);
    std::vector<EGLint> formats(size_t(count > 0 ? count : 0));
    if (count > 0) queryFormats(display, count, formats.data(), &count);
    std::vector<FormatModifier> out;
    for (EGLint format : formats) {
        if (!findFormat(uint32_t(format))) continue;
        for (const FormatModifier& fm : modifiersOf(display, format, queryModifiers)) out.push_back(fm);
    }
    return out;
}

}  // namespace pcwl
