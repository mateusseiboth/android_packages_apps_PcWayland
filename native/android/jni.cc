// JNI for org.lineageos.pcwayland.NativeCompositor: Android's calls go to the compositor thread through
// Compositor::post, the compositor's calls come back as static Kotlin callbacks.
#include <android/surface_control_jni.h>
#include <dirent.h>
#include <jni.h>
#include <log/log.h>
#include <sys/stat.h>

#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "android/compositor.h"
#include "android/egl_formats.h"
#include "android/presenter.h"
#include "core/keymap.h"
#include "wl/seat.h"

namespace pcwl {
namespace {

constexpr char kClassName[] = "org/lineageos/pcwayland/NativeCompositor";

JavaVM* gVm = nullptr;
jclass gClass = nullptr;
std::mutex gMutex;
std::unique_ptr<Compositor> gCompositor;

struct Callbacks {
    jmethodID mapped, changed, unmapped, request, drag, cursor, lock;
} gCallbacks;

JNIEnv* envForThisThread() {
    JNIEnv* env = nullptr;
    if (gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return env;
    JavaVMAttachArgs args{JNI_VERSION_1_6, "pc-wayland", nullptr};
    gVm->AttachCurrentThread(&env, &args);
    return env;
}

jbyteArray bytesOf(JNIEnv* env, const std::string& text) {
    jbyteArray array = env->NewByteArray(jsize(text.size()));
    env->SetByteArrayRegion(array, 0, jsize(text.size()), reinterpret_cast<const jbyte*>(text.data()));
    return array;
}

void clearException(JNIEnv* env) {
    if (!env->ExceptionCheck()) return;
    env->ExceptionDescribe();
    env->ExceptionClear();
}

class KotlinBridge : public JavaBridge {
public:
    void onWindowMapped(WindowId window, const WindowInfo& info) override {
        JNIEnv* env = envForThisThread();
        jbyteArray title = bytesOf(env, info.title);
        jbyteArray appId = bytesOf(env, info.appId);
        env->CallStaticVoidMethod(gClass, gCallbacks.mapped, jint(window), title, appId, jint(info.parent),
                                  jint(info.size.width), jint(info.size.height),
                                  jboolean(info.isSelfDecorated));
        clearException(env);
        env->DeleteLocalRef(title);
        env->DeleteLocalRef(appId);
    }

    void onWindowChanged(WindowId window, const WindowInfo& info) override {
        JNIEnv* env = envForThisThread();
        jbyteArray title = bytesOf(env, info.title);
        jbyteArray appId = bytesOf(env, info.appId);
        env->CallStaticVoidMethod(gClass, gCallbacks.changed, jint(window), title, appId);
        clearException(env);
        env->DeleteLocalRef(title);
        env->DeleteLocalRef(appId);
    }

    void onWindowUnmapped(WindowId window) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.unmapped, jint(window));
        clearException(env);
    }

    void onWindowRequest(WindowId window, WindowRequest request) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.request, jint(window), jint(request));
        clearException(env);
    }

    void onWindowDrag(WindowId window, uint32_t edges) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.drag, jint(window), jint(edges));
        clearException(env);
    }

    void onCursor(WindowId window, const std::optional<CursorImage>& image) override {
        JNIEnv* env = envForThisThread();
        jintArray pixels = nullptr;
        if (image) {
            pixels = env->NewIntArray(jsize(image->pixels.size()));
            env->SetIntArrayRegion(pixels, 0, jsize(image->pixels.size()),
                                   reinterpret_cast<const jint*>(image->pixels.data()));
        }
        CursorImage shape = image.value_or(CursorImage{});
        env->CallStaticVoidMethod(gClass, gCallbacks.cursor, jint(window), pixels, jint(shape.width),
                                  jint(shape.height), jint(shape.surfaceWidth), jint(shape.surfaceHeight),
                                  jint(shape.hotspotX), jint(shape.hotspotY));
        clearException(env);
        if (pixels) env->DeleteLocalRef(pixels);
    }

    void onPointerLock(WindowId window, bool isLocked) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.lock, jint(window), jboolean(isLocked));
        clearException(env);
    }

    void onThreadExit() override { gVm->DetachCurrentThread(); }
};

KotlinBridge gBridge;

std::string stringOf(JNIEnv* env, jstring value) {
    if (!value) return {};
    const char* chars = env->GetStringUTFChars(value, nullptr);
    std::string out(chars);
    env->ReleaseStringUTFChars(value, chars);
    return out;
}

// The GPU's render node (what Mesa opens in the container): the given path, or the first renderD*.
dev_t findRenderDevice(const std::string& path) {
    struct stat st {};
    if (!path.empty() && stat(path.c_str(), &st) == 0) return st.st_rdev;
    DIR* dir = opendir("/dev/dri");
    if (!dir) return 0;
    dev_t found = 0;
    while (dirent* entry = readdir(dir)) {
        if (std::strncmp(entry->d_name, "renderD", 7) != 0) continue;
        std::string candidate = std::string("/dev/dri/") + entry->d_name;
        if (stat(candidate.c_str(), &st) == 0) {
            found = st.st_rdev;
            break;
        }
    }
    closedir(dir);
    return found;
}

void post(std::function<void(Server&, Presenter&)> task) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gCompositor) gCompositor->post(std::move(task));
}

jstring nativeStart(JNIEnv* env, jclass, jstring socketRoot, jint user, jfloat density, jint width, jint height,
                    jint refreshMilliHz, jstring renderNode, jint repeatRate, jint repeatDelay) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gCompositor) return nullptr;
    StartOptions options;
    options.socketRoot = stringOf(env, socketRoot);
    options.config.androidUser = user;
    options.config.density = density;
    options.config.displayWidthPx = width;
    options.config.displayHeightPx = height;
    options.config.refreshMilliHz = refreshMilliHz;
    options.config.renderDevice = findRenderDevice(stringOf(env, renderNode));
    options.config.eglFormats = queryEglFormats();
    options.config.repeatRate = repeatRate;
    options.config.repeatDelayMs = repeatDelay;
    std::string error;
    gCompositor = Compositor::start(options, gBridge, error);
    return gCompositor ? nullptr : env->NewStringUTF(error.c_str());
}

void nativeStop(JNIEnv*, jclass) {
    std::unique_ptr<Compositor> stopping;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        stopping = std::move(gCompositor);
    }
}

void nativeAttach(JNIEnv* env, jclass, jint window, jobject surfaceControl, jint width, jint height) {
    ASurfaceControl* root = ASurfaceControl_fromJava(env, surfaceControl);
    post([window, root, width, height](Server& server, Presenter& presenter) {
        presenter.attachWindow(WindowId(window), root);
        server.attachWindow(WindowId(window), width, height);
    });
}

void nativeResize(JNIEnv*, jclass, jint window, jint width, jint height) {
    post([=](Server& server, Presenter&) { server.resizeWindow(WindowId(window), width, height); });
}

void nativeDetach(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter& presenter) {
        server.detachWindow(WindowId(window));
        presenter.detachWindow(WindowId(window));
    });
}

void nativeFocus(JNIEnv*, jclass, jint window, jboolean isFocused) {
    post([=](Server& server, Presenter&) { server.setWindowFocus(WindowId(window), isFocused); });
}

void nativeStates(JNIEnv*, jclass, jint window, jboolean isMaximized, jboolean isFullscreen, jboolean isSuspended) {
    post([=](Server& server, Presenter&) {
        server.setWindowStates(WindowId(window), isMaximized, isFullscreen, isSuspended);
    });
}

void nativeClose(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter&) { server.closeWindow(WindowId(window)); });
}

void nativeMotion(JNIEnv*, jclass, jint window, jfloat x, jfloat y, jlong timeMs) {
    post([=](Server& server, Presenter&) { server.seat().pointerMotion(WindowId(window), x, y, uint32_t(timeMs)); });
}

void nativeButton(JNIEnv*, jclass, jint window, jint button, jboolean isPressed, jlong timeMs) {
    post([=](Server& server, Presenter&) {
        server.seat().pointerButton(WindowId(window), uint32_t(button), isPressed, uint32_t(timeMs));
    });
}

void nativeAxis(JNIEnv*, jclass, jint window, jint axis, jfloat value, jint value120, jint source, jlong timeMs) {
    post([=](Server& server, Presenter&) {
        server.seat().pointerAxis(WindowId(window), uint32_t(axis), value, value120, uint32_t(source), uint32_t(timeMs));
    });
}

void nativeLeave(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter&) { server.seat().pointerLeave(WindowId(window)); });
}

void nativeRelative(JNIEnv*, jclass, jint window, jfloat dx, jfloat dy, jfloat dxRaw, jfloat dyRaw, jlong timeUs) {
    post([=](Server& server, Presenter&) {
        server.seat().relativeMotion(WindowId(window), dx, dy, dxRaw, dyRaw, uint64_t(timeUs));
    });
}

void nativeKey(JNIEnv*, jclass, jint window, jint code, jboolean isPressed, jlong timeMs) {
    post([=](Server& server, Presenter&) {
        server.seat().key(WindowId(window), uint32_t(code), isPressed, uint32_t(timeMs));
    });
}

// Five ints per key: evdev code, then the four levels; bit 31 marks a dead key (combining accent).
void nativeSetKeymap(JNIEnv* env, jclass, jintArray table) {
    jsize length = env->GetArrayLength(table);
    std::vector<jint> values(static_cast<size_t>(length));
    env->GetIntArrayRegion(table, 0, length, values.data());
    std::vector<KeyLevels> keys;
    for (size_t i = 0; i + 4 < values.size(); i += 5) {
        KeyLevels key{uint32_t(values[i]), {}};
        for (size_t level = 0; level < 4; level++) {
            uint32_t value = uint32_t(values[i + 1 + level]);
            key.levels[level] = {value & 0x7fffffffu, (value & 0x80000000u) != 0};
        }
        keys.push_back(key);
    }
    post([keys = std::move(keys)](Server& server, Presenter&) { server.setKeymap(keys); });
}

void nativeSetDensity(JNIEnv*, jclass, jfloat density) {
    post([=](Server& server, Presenter&) { server.setDensity(density); });
}

const JNINativeMethod kMethods[] = {
    {"nativeStart", "(Ljava/lang/String;IFIIILjava/lang/String;II)Ljava/lang/String;", reinterpret_cast<void*>(nativeStart)},
    {"nativeStop", "()V", reinterpret_cast<void*>(nativeStop)},
    {"nativeAttach", "(ILandroid/view/SurfaceControl;II)V", reinterpret_cast<void*>(nativeAttach)},
    {"nativeResize", "(III)V", reinterpret_cast<void*>(nativeResize)},
    {"nativeDetach", "(I)V", reinterpret_cast<void*>(nativeDetach)},
    {"nativeFocus", "(IZ)V", reinterpret_cast<void*>(nativeFocus)},
    {"nativeStates", "(IZZZ)V", reinterpret_cast<void*>(nativeStates)},
    {"nativeClose", "(I)V", reinterpret_cast<void*>(nativeClose)},
    {"nativeMotion", "(IFFJ)V", reinterpret_cast<void*>(nativeMotion)},
    {"nativeButton", "(IIZJ)V", reinterpret_cast<void*>(nativeButton)},
    {"nativeAxis", "(IIFIIJ)V", reinterpret_cast<void*>(nativeAxis)},
    {"nativeLeave", "(I)V", reinterpret_cast<void*>(nativeLeave)},
    {"nativeRelative", "(IFFFFJ)V", reinterpret_cast<void*>(nativeRelative)},
    {"nativeKey", "(IIZJ)V", reinterpret_cast<void*>(nativeKey)},
    {"nativeSetKeymap", "([I)V", reinterpret_cast<void*>(nativeSetKeymap)},
    {"nativeSetDensity", "(F)V", reinterpret_cast<void*>(nativeSetDensity)},
};

}  // namespace
}  // namespace pcwl

using namespace pcwl;

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass local = env->FindClass(kClassName);
    if (!local) return JNI_ERR;
    gClass = static_cast<jclass>(env->NewGlobalRef(local));
    gCallbacks.mapped = env->GetStaticMethodID(gClass, "onWindowMapped", "(I[B[BIIIZ)V");
    gCallbacks.changed = env->GetStaticMethodID(gClass, "onWindowChanged", "(I[B[B)V");
    gCallbacks.unmapped = env->GetStaticMethodID(gClass, "onWindowUnmapped", "(I)V");
    gCallbacks.request = env->GetStaticMethodID(gClass, "onWindowRequest", "(II)V");
    gCallbacks.drag = env->GetStaticMethodID(gClass, "onWindowDrag", "(II)V");
    gCallbacks.cursor = env->GetStaticMethodID(gClass, "onCursor", "(I[IIIIIII)V");
    gCallbacks.lock = env->GetStaticMethodID(gClass, "onPointerLock", "(IZ)V");
    if (env->RegisterNatives(gClass, kMethods, jint(sizeof kMethods / sizeof kMethods[0])) != 0) return JNI_ERR;
    return JNI_VERSION_1_6;
}
