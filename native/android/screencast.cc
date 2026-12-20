#include "android/screencast.h"

#include <android/hardware_buffer.h>
#include <android/hardware_buffer_jni.h>
#include <cros_gralloc_handle.h>
#include <log/log.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vndk/hardware_buffer.h>

#include <cerrno>
#include <cstdint>
#include <cstring>

#include "core/gralloc_handle.h"

namespace pcwl {
namespace {

constexpr char kClassName[] = "org/lineageos/pcwayland/ScreenCastNative";

// x11/pc-screencast/cast_socket.h, the container's side: the same 80 bytes, the same numbers.
constexpr uint32_t kMessageBuffer = 1;
constexpr uint32_t kMessageFrame = 2;
constexpr uint32_t kMessageRelease = 3;
constexpr uint32_t kMessageClear = 4;
constexpr uint32_t kMaxPlanes = 4;

struct CastMessage {
    uint32_t type;
    uint32_t slot;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t planes;
    uint64_t modifier;
    uint32_t strides[kMaxPlanes];
    uint32_t offsets[kMaxPlanes];
    uint64_t sequence;
    uint64_t timeNs;
};
static_assert(sizeof(CastMessage) == 80, "the cast socket's message is 80 bytes on both sides");
static_assert(kMaxPlanes == DRV_MAX_PLANES);

bool sendMessage(int socket, const CastMessage& message, const int* fds, uint32_t count) {
    iovec part = {const_cast<CastMessage*>(&message), sizeof message};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxPlanes)] = {};
    msghdr header{};
    header.msg_iov = &part;
    header.msg_iovlen = 1;
    if (count > 0) {
        header.msg_control = control;
        header.msg_controllen = CMSG_SPACE(sizeof(int) * count);
        cmsghdr* c = CMSG_FIRSTHDR(&header);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * count);
        std::memcpy(CMSG_DATA(c), fds, sizeof(int) * count);
    }
    for (;;) {
        ssize_t n = sendmsg(socket, &header, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        return n == ssize_t(sizeof message);
    }
}

// The buffer's dmabufs and layout from minigbm's handle (the reverse of importer.cc). The fds stay the handle's:
// SCM_RIGHTS gives the container its own.
jboolean nativeSendBuffer(JNIEnv* env, jclass, jint socket, jint slot, jobject hardwareBuffer) {
    AHardwareBuffer* buffer = AHardwareBuffer_fromHardwareBuffer(env, hardwareBuffer);
    const native_handle_t* native = buffer ? AHardwareBuffer_getNativeHandle(buffer) : nullptr;
    const auto* handle = reinterpret_cast<const cros_gralloc_handle*>(native);
    if (!handle || handle->magic != kCrosGrallocMagic) {
        ALOGW("screen cast: buffer %d is not minigbm's", slot);
        return false;
    }
    uint32_t planes = handle->num_planes;
    if (planes == 0 || planes > kMaxPlanes || native->numFds < int(planes)) {
        ALOGW("screen cast: buffer %d has %u planes, %d fds", slot, planes, native->numFds);
        return false;
    }
    CastMessage message{};
    message.type = kMessageBuffer;
    message.slot = uint32_t(slot);
    message.width = handle->width;
    message.height = handle->height;
    message.format = handle->format;
    message.planes = planes;
    message.modifier = handle->format_modifier;
    int fds[kMaxPlanes] = {-1, -1, -1, -1};
    for (uint32_t p = 0; p < planes; p++) {
        message.strides[p] = handle->strides[p];
        message.offsets[p] = handle->offsets[p];
        fds[p] = handle->fds[p];
    }
    return sendMessage(socket, message, fds, planes);
}

jboolean nativeSendFrame(JNIEnv*, jclass, jint socket, jint slot, jlong sequence, jlong timeNs) {
    CastMessage message{};
    message.type = kMessageFrame;
    message.slot = uint32_t(slot);
    message.sequence = uint64_t(sequence);
    message.timeNs = uint64_t(timeNs);
    return sendMessage(socket, message, nullptr, 0);
}

jboolean nativeSendClear(JNIEnv*, jclass, jint socket) {
    CastMessage message{};
    message.type = kMessageClear;
    return sendMessage(socket, message, nullptr, 0);
}

// Blocks for the container's next release: its slot, or -1 once the socket ends (the container closed it, or
// ScreenCastSession shut it down).
jint nativeReadRelease(JNIEnv*, jclass, jint socket) {
    for (;;) {
        CastMessage message{};
        ssize_t n = recv(socket, &message, sizeof message, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        if (size_t(n) == sizeof message && message.type == kMessageRelease) return jint(message.slot);
    }
}

const JNINativeMethod kMethods[] = {
    {"nativeSendBuffer", "(IILandroid/hardware/HardwareBuffer;)Z", reinterpret_cast<void*>(nativeSendBuffer)},
    {"nativeSendFrame", "(IIJJ)Z", reinterpret_cast<void*>(nativeSendFrame)},
    {"nativeSendClear", "(I)Z", reinterpret_cast<void*>(nativeSendClear)},
    {"nativeReadRelease", "(I)I", reinterpret_cast<void*>(nativeReadRelease)},
};

}  // namespace

bool registerScreenCast(JNIEnv* env) {
    jclass local = env->FindClass(kClassName);
    if (!local) {
        env->ExceptionClear();
        return false;
    }
    bool isRegistered = env->RegisterNatives(local, kMethods, jint(sizeof kMethods / sizeof kMethods[0])) == 0;
    if (!isRegistered) env->ExceptionClear();
    env->DeleteLocalRef(local);
    return isRegistered;
}

}  // namespace pcwl
