// JNI for org.lineageos.pcwayland.NativeCompositor: Android's calls go to the compositor thread through
// Compositor::post, the compositor's calls come back as static Kotlin callbacks.
#include <android/surface_control_jni.h>
#include <dirent.h>
#include <jni.h>
#include <log/log.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "android/camera.h"
#include "android/compositor.h"
#include "android/egl_formats.h"
#include "android/presenter.h"
#include "android/screencast.h"
#include "core/keymap.h"
#include "wl/activation.h"
#include "wl/dnd.h"
#include "wl/gestures.h"
#include "wl/seat.h"
#include "wl/selection.h"
#include "wl/shortcuts_inhibit.h"
#include "wl/tablet.h"
#include "wl/text_input.h"
#include "wl/tray.h"

namespace pcwl {
namespace {

constexpr char kClassName[] = "org/lineageos/pcwayland/NativeCompositor";

JavaVM* gVm = nullptr;
jclass gClass = nullptr;
std::mutex gMutex;
std::unique_ptr<Compositor> gCompositor;
// What nativeSetInputDevices last said, for a compositor started after it.
bool gHasTouchScreen = false;
bool gHasStylus = false;

struct Callbacks {
    jmethodID mapped, changed, unmapped, request, drag, sized, cursor, lock, trayItem, trayRemoved, clipboard, textInput,
        inputPanel, dragStart, keyMonitor, clientPid, displayRequest, idleInhibit, icon, capture, handleWindow,
        popupArea;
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

jintArray intsOf(JNIEnv* env, const std::vector<jint>& values) {
    jintArray array = env->NewIntArray(jsize(values.size()));
    env->SetIntArrayRegion(array, 0, jsize(values.size()), values.data());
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

    void onWindowDisplayRequest(WindowId window, DisplayId display) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.displayRequest, jint(window), jint(display));
        clearException(env);
    }

    void onWindowDrag(WindowId window, uint32_t edges) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.drag, jint(window), jint(edges));
        clearException(env);
    }

    void onWindowSized(WindowId window, Size clientPx, Size framePx) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.sized, jint(window), jint(clientPx.width), jint(clientPx.height),
                                  jint(framePx.width), jint(framePx.height));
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
                                  jint(shape.hotspotX), jint(shape.hotspotY), jint(shape.shape));
        clearException(env);
        if (pixels) env->DeleteLocalRef(pixels);
    }

    void onPointerLock(WindowId window, bool isLocked) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.lock, jint(window), jboolean(isLocked));
        clearException(env);
    }

    // The name as UTF-8 bytes (empty: none) and the pixels of the largest buffer (null: none), size x size.
    void onWindowIcon(WindowId window, const WindowIcon& icon) override {
        JNIEnv* env = envForThisThread();
        jbyteArray name = bytesOf(env, icon.name);
        jintArray pixels = nullptr;
        if (!icon.pixels.empty()) {
            pixels = env->NewIntArray(jsize(icon.pixels.size()));
            env->SetIntArrayRegion(pixels, 0, jsize(icon.pixels.size()), reinterpret_cast<const jint*>(icon.pixels.data()));
        }
        env->CallStaticVoidMethod(gClass, gCallbacks.icon, jint(window), name, pixels, jint(icon.size));
        clearException(env);
        env->DeleteLocalRef(name);
        if (pixels) env->DeleteLocalRef(pixels);
    }

    void onKeyboardCapture(WindowId window, bool isCaptured) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.capture, jint(window), jboolean(isCaptured));
        clearException(env);
    }

    // The menu goes as parallel arrays, the labels in one array, each ended by a 0 byte (clampTrayText
    // leaves none inside a label).
    void onTrayItemChanged(TrayItemId item, const TrayItemState& state) override {
        JNIEnv* env = envForThisThread();
        jbyteArray title = bytesOf(env, state.title);
        jbyteArray tooltip = bytesOf(env, state.tooltip);
        jbyteArray icon = bytesOf(env, std::string(state.icon.bytes.begin(), state.icon.bytes.end()));
        std::vector<jint> ids, parents, flags;
        std::string labels;
        for (const TrayMenuEntry& entry : state.menu) {
            ids.push_back(entry.id);
            parents.push_back(entry.parent);
            flags.push_back(jint(entry.flags));
            labels += entry.label;
            labels += '\0';
        }
        jintArray menuIds = intsOf(env, ids);
        jintArray menuParents = intsOf(env, parents);
        jintArray menuFlags = intsOf(env, flags);
        jbyteArray menuLabels = bytesOf(env, labels);
        env->CallStaticVoidMethod(gClass, gCallbacks.trayItem, jint(item), title, tooltip, jint(state.status),
                                  jboolean(state.isMenu), jint(state.icon.format), jint(state.icon.width),
                                  jint(state.icon.height), icon, menuIds, menuParents, menuFlags, menuLabels);
        clearException(env);
        for (jobject ref : {jobject(title), jobject(tooltip), jobject(icon), jobject(menuIds), jobject(menuParents),
                            jobject(menuFlags), jobject(menuLabels)})
            env->DeleteLocalRef(ref);
    }

    void onTrayItemRemoved(TrayItemId item) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.trayRemoved, jint(item));
        clearException(env);
    }

    void onClipboard(ClipKind kind, const std::vector<uint8_t>& bytes) override {
        JNIEnv* env = envForThisThread();
        jbyteArray data = env->NewByteArray(jsize(bytes.size()));
        env->SetByteArrayRegion(data, 0, jsize(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
        env->CallStaticVoidMethod(gClass, gCallbacks.clipboard, jint(kind), data);
        clearException(env);
        env->DeleteLocalRef(data);
    }

    // A key a container's screen reader took: the container as UTF-8 bytes.
    void onKeyMonitor(const std::string& container, const KeyReport& report) override {
        JNIEnv* env = envForThisThread();
        jbyteArray name = bytesOf(env, container);
        env->CallStaticVoidMethod(gClass, gCallbacks.keyMonitor, name, jboolean(report.isReleased),
                                  jint(report.state), jint(report.keysym), jint(report.unichar), jint(report.keycode));
        clearException(env);
        env->DeleteLocalRef(name);
    }

    // The types the app offers go as one string, newline separated; the text and the file list as bytes (null
    // when the app does not offer them).
    void onDragStart(WindowId window, const DragStart& start) override {
        JNIEnv* env = envForThisThread();
        std::string mimes;
        for (const std::string& mime : start.mimes) mimes += mime + "\n";
        jbyteArray mimeBytes = bytesOf(env, mimes);
        auto bytesOrNull = [&](const std::optional<std::vector<uint8_t>>& value) -> jbyteArray {
            if (!value) return nullptr;
            return bytesOf(env, std::string(value->begin(), value->end()));
        };
        jbyteArray text = bytesOrNull(start.text);
        jbyteArray uriList = bytesOrNull(start.uriList);
        // The icon the app drew, as the cursor image goes: pixels, size, logical size and hotspot (none: empty).
        jintArray pixels = nullptr;
        if (start.icon) {
            pixels = env->NewIntArray(jsize(start.icon->pixels.size()));
            env->SetIntArrayRegion(pixels, 0, jsize(start.icon->pixels.size()),
                                   reinterpret_cast<const jint*>(start.icon->pixels.data()));
        }
        CursorImage icon = start.icon.value_or(CursorImage{});
        env->CallStaticVoidMethod(gClass, gCallbacks.dragStart, jint(window), mimeBytes, text, uriList, pixels,
                                  jint(icon.width), jint(icon.height), jint(icon.surfaceWidth),
                                  jint(icon.surfaceHeight), jint(icon.hotspotX), jint(icon.hotspotY),
                                  jfloat(start.density));
        clearException(env);
        if (pixels) env->DeleteLocalRef(pixels);
        env->DeleteLocalRef(mimeBytes);
        if (text) env->DeleteLocalRef(text);
        if (uriList) env->DeleteLocalRef(uriList);
    }

    // The surrounding text goes as UTF-8 bytes (null when the client sends none), the cursor rectangle in
    // window pixels (width -1 when the client sends none).
    void onTextInput(WindowId window, const TextInputReport& report) override {
        JNIEnv* env = envForThisThread();
        jbyteArray surrounding = report.hasSurrounding ? bytesOf(env, report.surrounding) : nullptr;
        Rect cursor = report.cursorPx.value_or(Rect{0, 0, -1, -1});
        env->CallStaticVoidMethod(gClass, gCallbacks.textInput, jint(window), jboolean(report.isEnabled),
                                  jint(report.hint), jint(report.purpose), surrounding, jint(report.cursor),
                                  jint(report.anchor), jint(cursor.x), jint(cursor.y), jint(cursor.w), jint(cursor.h),
                                  jboolean(report.canSubmit), jboolean(report.isChangedOutside),
                                  jboolean(report.isNewField));
        clearException(env);
        if (surrounding) env->DeleteLocalRef(surrounding);
    }

    void onInputPanel(WindowId window, bool isShown) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.inputPanel, jint(window), jboolean(isShown));
        clearException(env);
    }

    void onWindowIdleInhibit(WindowId window, bool isInhibited) override {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.idleInhibit, jint(window), jboolean(isInhibited));
        clearException(env);
    }

    // Four ints per rectangle: x, y, width, height.
    void onPopupArea(WindowId window, DisplayId display, const std::vector<Rect>& rectsPx, bool hasGrab) override {
        JNIEnv* env = envForThisThread();
        std::vector<jint> values;
        for (const Rect& r : rectsPx) values.insert(values.end(), {jint(r.x), jint(r.y), jint(r.w), jint(r.h)});
        jintArray rects = intsOf(env, values);
        env->CallStaticVoidMethod(gClass, gCallbacks.popupArea, jint(window), jint(display), rects, jboolean(hasGrab));
        clearException(env);
        env->DeleteLocalRef(rects);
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
    if (!gCompositor) return env->NewStringUTF(error.c_str());
    bool hasTouchScreen = gHasTouchScreen;
    bool hasStylus = gHasStylus;
    gCompositor->post([=](Server& server, Presenter&) { server.seat().setInputDevices(hasTouchScreen, hasStylus); });
    return nullptr;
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

// A display's popup overlay (PopupOverlay's SurfaceView): its layer, and its going.
void nativeAttachOverlay(JNIEnv* env, jclass, jint display, jobject surfaceControl) {
    ASurfaceControl* root = ASurfaceControl_fromJava(env, surfaceControl);
    post([display, root](Server&, Presenter& presenter) { presenter.attachOverlay(DisplayId(display), root); });
}

void nativeDetachOverlay(JNIEnv*, jclass, jint display) {
    post([=](Server&, Presenter& presenter) { presenter.detachOverlay(DisplayId(display)); });
}

// Where a window's content is in its display's overlay, and that display's work area relative to it (pixels).
void nativeSetPopupPlace(JNIEnv*, jclass, jint window, jint display, jint x, jint y, jint workLeft, jint workTop,
                         jint workRight, jint workBottom) {
    Rect work{workLeft, workTop, workRight - workLeft, workBottom - workTop};
    post([=](Server&, Presenter& presenter) { presenter.setWindowPlace(WindowId(window), DisplayId(display), x, y, work); });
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

// Android took the keyboard capture of the window back (the user held Esc): the inhibitor goes inactive.
void nativeKeyboardCaptureEnded(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter&) { server.shortcutsInhibit().onCaptureEnded(WindowId(window)); });
}

void nativeStates(JNIEnv*, jclass, jint window, jboolean isMaximized, jboolean isFullscreen, jboolean isSuspended) {
    post([=](Server& server, Presenter&) {
        server.setWindowStates(WindowId(window), isMaximized, isFullscreen, isSuspended);
    });
}

void nativeClose(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter&) { server.closeWindow(WindowId(window)); });
}

// The pid comes back through onWindowClientPid: the compositor thread owns the connection.
void nativeAskClientPid(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter&) {
        JNIEnv* env = envForThisThread();
        env->CallStaticVoidMethod(gClass, gCallbacks.clientPid, window, jint(server.clientPidOf(WindowId(window))));
        clearException(env);
    });
}

// The window an xdg-foreign handle names (a portal's parent_window "wayland:<handle>"), 0 when none: answered through
// onHandleWindow with the caller's ticket, the compositor thread owns the handles.
void nativeAskHandleWindow(JNIEnv* env, jclass, jint ticket, jstring handle) {
    std::string name = stringOf(env, handle);
    post([=](Server& server, Presenter&) {
        JNIEnv* callbackEnv = envForThisThread();
        callbackEnv->CallStaticVoidMethod(gClass, gCallbacks.handleWindow, ticket, jint(server.windowOfHandle(name)));
        clearException(callbackEnv);
    });
}

void nativeForceClose(JNIEnv*, jclass, jint window) {
    post([=](Server& server, Presenter&) { server.forceCloseWindow(WindowId(window)); });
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

void nativeScrollStop(JNIEnv*, jclass, jint window, jint source, jlong timeMs) {
    post([=](Server& server, Presenter&) {
        server.seat().pointerScrollStop(WindowId(window), uint32_t(source), uint32_t(timeMs));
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

// A touch screen finger (WaylandView's TOUCH_* codes index this table).
using TouchHandler = void (*)(Seat& seat, WindowId window, int32_t id, double x, double y, uint32_t timeMs);
const TouchHandler kTouchActions[] = {
    [](Seat& s, WindowId w, int32_t id, double x, double y, uint32_t t) { s.touchDown(w, id, x, y, t); },
    [](Seat& s, WindowId w, int32_t id, double x, double y, uint32_t t) { s.touchMotion(w, id, x, y, t); },
    [](Seat& s, WindowId w, int32_t id, double, double, uint32_t t) { s.touchUp(w, id, t); },
    [](Seat& s, WindowId, int32_t, double, double, uint32_t) { s.touchFrame(); },
    [](Seat& s, WindowId w, int32_t, double, double, uint32_t) { s.touchCancel(w); },
};

void nativeTouch(JNIEnv*, jclass, jint window, jint action, jint id, jfloat x, jfloat y, jlong timeMs) {
    if (action < 0 || size_t(action) >= sizeof kTouchActions / sizeof kTouchActions[0]) return;
    TouchHandler handler = kTouchActions[action];
    post([=](Server& server, Presenter&) { handler(server.seat(), WindowId(window), id, x, y, uint32_t(timeMs)); });
}

bool isGestureKind(jint kind) { return kind >= 0 && kind <= jint(GestureKind::Hold); }

void nativeGestureBegin(JNIEnv*, jclass, jint window, jint kind, jint fingers, jlong timeMs) {
    if (!isGestureKind(kind)) return;
    post([=](Server& server, Presenter&) {
        server.seat().gestures().begin(WindowId(window), GestureKind(kind), uint32_t(fingers), uint32_t(timeMs));
    });
}

// Indexed by GestureKind: a hold has no updates.
using GestureUpdate = void (*)(Gestures& g, WindowId window, double dx, double dy, double scale, double rotation,
                               uint32_t timeMs);
const GestureUpdate kGestureUpdates[] = {
    [](Gestures& g, WindowId w, double dx, double dy, double, double, uint32_t t) { g.swipeUpdate(w, dx, dy, t); },
    [](Gestures& g, WindowId w, double dx, double dy, double scale, double rotation, uint32_t t) {
        g.pinchUpdate(w, dx, dy, scale, rotation, t);
    },
    [](Gestures&, WindowId, double, double, double, double, uint32_t) {},
};

void nativeGestureUpdate(JNIEnv*, jclass, jint window, jint kind, jfloat dx, jfloat dy, jfloat scale, jfloat rotation,
                         jlong timeMs) {
    if (!isGestureKind(kind)) return;
    GestureUpdate update = kGestureUpdates[kind];
    post([=](Server& server, Presenter&) {
        update(server.seat().gestures(), WindowId(window), dx, dy, scale, rotation, uint32_t(timeMs));
    });
}

void nativeGestureEnd(JNIEnv*, jclass, jint window, jint kind, jboolean isCancelled, jlong timeMs) {
    if (!isGestureKind(kind)) return;
    post([=](Server& server, Presenter&) {
        server.seat().gestures().end(WindowId(window), GestureKind(kind), isCancelled, uint32_t(timeMs));
    });
}

bool isToolKind(jint tool) { return tool >= 0 && tool <= jint(ToolKind::Eraser); }

void nativeTool(JNIEnv*, jclass, jint window, jint tool, jfloat x, jfloat y, jboolean isDown, jfloat pressure,
                jfloat distance, jfloat tiltX, jfloat tiltY, jint buttons, jlong timeMs) {
    if (!isToolKind(tool)) return;
    ToolSample sample{x, y, bool(isDown), pressure, distance, tiltX, tiltY, uint32_t(buttons)};
    post([=](Server& server, Presenter&) {
        server.seat().tablet().toolSample(WindowId(window), ToolKind(tool), sample, uint32_t(timeMs));
    });
}

void nativeToolOut(JNIEnv*, jclass, jint window, jint tool, jlong timeMs) {
    if (!isToolKind(tool)) return;
    post([=](Server& server, Presenter&) {
        server.seat().tablet().toolOut(WindowId(window), ToolKind(tool), uint32_t(timeMs));
    });
}

void nativeSetInputDevices(JNIEnv*, jclass, jboolean hasTouchScreen, jboolean hasStylus) {
    std::lock_guard<std::mutex> lock(gMutex);
    gHasTouchScreen = hasTouchScreen;
    gHasStylus = hasStylus;
    if (!gCompositor) return;
    gCompositor->post([=](Server& server, Presenter&) { server.seat().setInputDevices(hasTouchScreen, hasStylus); });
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

// One Android display (its size, density, refresh rate and place in dp), added or changed; and gone.
void nativeSetDisplay(JNIEnv*, jclass, jint id, jint widthPx, jint heightPx, jfloat density, jint refreshMilliHz,
                      jint leftDp, jint topDp, jint workWidthPx, jint workHeightPx) {
    DisplayInfo info;
    info.id = DisplayId(id);
    info.widthPx = widthPx;
    info.heightPx = heightPx;
    info.density = density;
    info.refreshMilliHz = refreshMilliHz;
    info.leftDp = leftDp;
    info.topDp = topDp;
    info.workWidthPx = workWidthPx;
    info.workHeightPx = workHeightPx;
    post([info](Server& server, Presenter&) { server.setDisplay(info); });
}

void nativeRemoveDisplay(JNIEnv*, jclass, jint id) {
    post([=](Server& server, Presenter&) { server.removeDisplay(DisplayId(id)); });
}

// The Android display a window's Activity is on.
void nativeSetWindowDisplay(JNIEnv*, jclass, jint window, jint display) {
    post([=](Server& server, Presenter&) { server.setWindowDisplay(WindowId(window), DisplayId(display)); });
}

void nativeSetAlwaysServerSide(JNIEnv*, jclass, jboolean isAlwaysServerSide) {
    post([=](Server& server, Presenter&) { server.setAlwaysServerSide(isAlwaysServerSide); });
}

void nativeSetDensity(JNIEnv*, jclass, jfloat density) {
    post([=](Server& server, Presenter&) { server.setDensity(density); });
}

// Android's keyboard repeat changed: every bound wl_keyboard hears it now, not only the ones made later.
void nativeSetKeyRepeat(JNIEnv*, jclass, jint rate, jint delayMs) {
    post([=](Server& server, Presenter&) { server.setKeyRepeat(rate, delayMs); });
}

// What Android did with a tray icon (NativeCompositor.TrayAction): the codes index this table.
using TrayActionHandler = void (*)(Tray& tray, TrayItemId item, int32_t argument);
const TrayActionHandler kTrayActions[] = {
    [](Tray& t, TrayItemId item, int32_t) { t.activate(item); },
    [](Tray& t, TrayItemId item, int32_t) { t.secondaryActivate(item); },
    [](Tray& t, TrayItemId item, int32_t) { t.contextMenu(item); },
    [](Tray& t, TrayItemId item, int32_t delta) { t.scroll(item, delta, 0); },
    [](Tray& t, TrayItemId item, int32_t delta) { t.scroll(item, delta, 1); },
    [](Tray& t, TrayItemId item, int32_t) { t.menuOpened(item); },
    [](Tray& t, TrayItemId item, int32_t entry) { t.menuClicked(item, entry); },
};

void nativeTrayAction(JNIEnv*, jclass, jint item, jint action, jint argument) {
    if (action < 0 || size_t(action) >= sizeof kTrayActions / sizeof kTrayActions[0]) return;
    TrayActionHandler handler = kTrayActions[action];
    post([=](Server& server, Presenter&) { handler(server.tray(), TrayItemId(item), argument); });
}

// Android's primary clip changed: kind is a ClipKind (NativeCompositor.ClipKind).
void nativeSetClip(JNIEnv* env, jclass, jint kind, jbyteArray data) {
    if (kind < 0 || kind > int(ClipKind::ImageGif)) return;
    jsize length = env->GetArrayLength(data);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    env->GetByteArrayRegion(data, 0, length, reinterpret_cast<jbyte*>(bytes.data()));
    post([kind, bytes = std::move(bytes)](Server& server, Presenter&) mutable {
        server.selection().setAndroidClip(ClipKind(kind), std::move(bytes));
    });
}

std::string utf8Of(JNIEnv* env, jbyteArray bytes) {
    if (!bytes) return {};
    jsize length = env->GetArrayLength(bytes);
    std::string out(static_cast<size_t>(length), '\0');
    env->GetByteArrayRegion(bytes, 0, length, reinterpret_cast<jbyte*>(out.data()));
    return out;
}

// Drag and drop from Android's side (WaylandView's drag listener): where the drag is in a window, what it
// offers (types joined by newlines; null during a Linux app's own drag), and the bytes of a drop.
std::vector<uint8_t> bytesFrom(JNIEnv* env, jbyteArray array) {
    jsize length = env->GetArrayLength(array);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    env->GetByteArrayRegion(array, 0, length, reinterpret_cast<jbyte*>(bytes.data()));
    return bytes;
}

std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    for (size_t end; (end = text.find('\n', start)) != std::string::npos; start = end + 1) {
        if (end > start) lines.push_back(text.substr(start, end - start));
    }
    if (start < text.size()) lines.push_back(text.substr(start));
    return lines;
}

void nativeDragOver(JNIEnv* env, jclass, jint window, jfloat x, jfloat y, jbyteArray mimes) {
    std::vector<std::string> types = linesOf(utf8Of(env, mimes));
    post([=, types = std::move(types)](Server& server, Presenter&) {
        server.dnd().onOver(WindowId(window), x, y, types);
    });
}

void nativeDragLeave(JNIEnv*, jclass) {
    post([](Server& server, Presenter&) { server.dnd().onLeave(); });
}

void nativeDragDrop(JNIEnv* env, jclass, jint window, jfloat x, jfloat y, jbyteArray text, jbyteArray uriList) {
    std::optional<std::vector<uint8_t>> textBytes;
    std::optional<std::vector<uint8_t>> uriBytes;
    if (text) textBytes = bytesFrom(env, text);
    if (uriList) uriBytes = bytesFrom(env, uriList);
    post([=, textBytes = std::move(textBytes), uriBytes = std::move(uriBytes)](Server& server, Presenter&) mutable {
        server.dnd().onDrop(WindowId(window), x, y, std::move(textBytes), std::move(uriBytes));
    });
}

void nativeDragEnd(JNIEnv*, jclass, jboolean isDropped) {
    post([=](Server& server, Presenter&) { server.dnd().onEnded(isDropped); });
}

void nativeDragFailed(JNIEnv*, jclass) {
    post([](Server& server, Presenter&) { server.dnd().onStartFailed(); });
}

// The container a window's app runs in.
void nativeSetWindowContainer(JNIEnv* env, jclass, jint window, jbyteArray container) {
    post([window, name = utf8Of(env, container)](Server& server, Presenter&) mutable {
        server.setWindowContainer(WindowId(window), std::move(name));
    });
}

// What a container's screen reader grabbed: all keys, or its modifiers (keysyms) and its key combinations
// (keysym and modifiers in pairs). Nothing grabbed clears it.
void nativeSetKeyGrabs(JNIEnv* env, jclass, jbyteArray container, jboolean isAllKeys, jboolean isWatching,
                       jintArray modifiers, jintArray keystrokes) {
    KeyGrabs grabs;
    grabs.isAllKeys = isAllKeys;
    grabs.isWatching = isWatching;
    auto read = [&](jintArray array) {
        jsize length = env->GetArrayLength(array);
        std::vector<jint> values(static_cast<size_t>(length));
        env->GetIntArrayRegion(array, 0, length, values.data());
        return values;
    };
    for (jint keysym : read(modifiers)) grabs.modifiers.insert(uint32_t(keysym));
    std::vector<jint> pairs = read(keystrokes);
    for (size_t i = 0; i + 1 < pairs.size(); i += 2) grabs.keystrokes.insert({uint32_t(pairs[i]), uint32_t(pairs[i + 1])});
    post([name = utf8Of(env, container), grabs = std::move(grabs)](Server& server, Presenter&) mutable {
        server.setKeyGrabs(name, std::move(grabs));
    });
}

// Remote control (LinuxRemoteInput): a session's keys for the focused window of its container. [isKeysym]
// says whether [value] is an X keysym or an evdev code.
void nativeInjectKey(JNIEnv* env, jclass, jbyteArray container, jlong source, jint value, jboolean isKeysym,
                     jboolean isPressed) {
    post([=, name = utf8Of(env, container)](Server& server, Presenter&) {
        if (isKeysym) return server.seat().injectKeysym(name, uint64_t(source), uint32_t(value), isPressed);
        server.seat().injectKey(name, uint64_t(source), uint32_t(value), isPressed);
    });
}

// The session ended: every key it holds is released.
void nativeReleaseInjected(JNIEnv*, jclass, jlong source) {
    post([=](Server& server, Presenter&) { server.seat().releaseInjected(uint64_t(source)); });
}

// A token Android made for a click on a Linux notification (LinuxNotifications): the app raises its window
// with it, as with a token it asked for.
void nativeAddActivationToken(JNIEnv* env, jclass, jstring token) {
    post([text = stringOf(env, token)](Server& server, Presenter&) mutable { server.activation().tokens().add(std::move(text)); });
}

// One step of Android's input method for the window's text field (WaylandView's InputConnection): a
// null preedit hides it, byte offsets and lengths are UTF-8; Backspaces and Deletes go first, as keys.
void nativeImeEdit(JNIEnv* env, jclass, jint window, jbyteArray preedit, jint cursorBegin, jint cursorEnd,
                   jbyteArray commit, jint deleteBefore, jint deleteAfter, jboolean isSubmit, jint keysBefore,
                   jint keysAfter) {
    ImeEdit edit;
    if (preedit) edit.preedit = Preedit{utf8Of(env, preedit), cursorBegin, cursorEnd};
    edit.commit = utf8Of(env, commit);
    edit.deleteBefore = uint32_t(std::max(deleteBefore, 0));
    edit.deleteAfter = uint32_t(std::max(deleteAfter, 0));
    edit.isSubmit = isSubmit;
    edit.keysBefore = uint32_t(std::max(keysBefore, 0));
    edit.keysAfter = uint32_t(std::max(keysAfter, 0));
    post([window, edit = std::move(edit)](Server& server, Presenter&) {
        server.seat().textInput().sendEdit(WindowId(window), edit);
    });
}

const JNINativeMethod kMethods[] = {
    {"nativeStart", "(Ljava/lang/String;IFIIILjava/lang/String;II)Ljava/lang/String;", reinterpret_cast<void*>(nativeStart)},
    {"nativeStop", "()V", reinterpret_cast<void*>(nativeStop)},
    {"nativeAttach", "(ILandroid/view/SurfaceControl;II)V", reinterpret_cast<void*>(nativeAttach)},
    {"nativeResize", "(III)V", reinterpret_cast<void*>(nativeResize)},
    {"nativeDetach", "(I)V", reinterpret_cast<void*>(nativeDetach)},
    {"nativeAttachOverlay", "(ILandroid/view/SurfaceControl;)V", reinterpret_cast<void*>(nativeAttachOverlay)},
    {"nativeDetachOverlay", "(I)V", reinterpret_cast<void*>(nativeDetachOverlay)},
    {"nativeSetPopupPlace", "(IIIIIIII)V", reinterpret_cast<void*>(nativeSetPopupPlace)},
    {"nativeFocus", "(IZ)V", reinterpret_cast<void*>(nativeFocus)},
    {"nativeKeyboardCaptureEnded", "(I)V", reinterpret_cast<void*>(nativeKeyboardCaptureEnded)},
    {"nativeStates", "(IZZZ)V", reinterpret_cast<void*>(nativeStates)},
    {"nativeClose", "(I)V", reinterpret_cast<void*>(nativeClose)},
    {"nativeForceClose", "(I)V", reinterpret_cast<void*>(nativeForceClose)},
    {"nativeAskClientPid", "(I)V", reinterpret_cast<void*>(nativeAskClientPid)},
    {"nativeAskHandleWindow", "(ILjava/lang/String;)V", reinterpret_cast<void*>(nativeAskHandleWindow)},
    {"nativeMotion", "(IFFJ)V", reinterpret_cast<void*>(nativeMotion)},
    {"nativeButton", "(IIZJ)V", reinterpret_cast<void*>(nativeButton)},
    {"nativeAxis", "(IIFIIJ)V", reinterpret_cast<void*>(nativeAxis)},
    {"nativeScrollStop", "(IIJ)V", reinterpret_cast<void*>(nativeScrollStop)},
    {"nativeLeave", "(I)V", reinterpret_cast<void*>(nativeLeave)},
    {"nativeRelative", "(IFFFFJ)V", reinterpret_cast<void*>(nativeRelative)},
    {"nativeKey", "(IIZJ)V", reinterpret_cast<void*>(nativeKey)},
    {"nativeSetKeymap", "([I)V", reinterpret_cast<void*>(nativeSetKeymap)},
    {"nativeSetDensity", "(F)V", reinterpret_cast<void*>(nativeSetDensity)},
    {"nativeSetKeyRepeat", "(II)V", reinterpret_cast<void*>(nativeSetKeyRepeat)},
    {"nativeSetDisplay", "(IIIFIIIII)V", reinterpret_cast<void*>(nativeSetDisplay)},
    {"nativeRemoveDisplay", "(I)V", reinterpret_cast<void*>(nativeRemoveDisplay)},
    {"nativeSetWindowDisplay", "(II)V", reinterpret_cast<void*>(nativeSetWindowDisplay)},
    {"nativeSetAlwaysServerSide", "(Z)V", reinterpret_cast<void*>(nativeSetAlwaysServerSide)},
    {"nativeTrayAction", "(III)V", reinterpret_cast<void*>(nativeTrayAction)},
    {"nativeSetClip", "(I[B)V", reinterpret_cast<void*>(nativeSetClip)},
    {"nativeTouch", "(IIIFFJ)V", reinterpret_cast<void*>(nativeTouch)},
    {"nativeGestureBegin", "(IIIJ)V", reinterpret_cast<void*>(nativeGestureBegin)},
    {"nativeGestureUpdate", "(IIFFFFJ)V", reinterpret_cast<void*>(nativeGestureUpdate)},
    {"nativeGestureEnd", "(IIZJ)V", reinterpret_cast<void*>(nativeGestureEnd)},
    {"nativeTool", "(IIFFZFFFFIJ)V", reinterpret_cast<void*>(nativeTool)},
    {"nativeToolOut", "(IIJ)V", reinterpret_cast<void*>(nativeToolOut)},
    {"nativeSetInputDevices", "(ZZ)V", reinterpret_cast<void*>(nativeSetInputDevices)},
    {"nativeAddActivationToken", "(Ljava/lang/String;)V", reinterpret_cast<void*>(nativeAddActivationToken)},
    {"nativeDragOver", "(IFF[B)V", reinterpret_cast<void*>(nativeDragOver)},
    {"nativeDragLeave", "()V", reinterpret_cast<void*>(nativeDragLeave)},
    {"nativeDragDrop", "(IFF[B[B)V", reinterpret_cast<void*>(nativeDragDrop)},
    {"nativeDragEnd", "(Z)V", reinterpret_cast<void*>(nativeDragEnd)},
    {"nativeDragFailed", "()V", reinterpret_cast<void*>(nativeDragFailed)},
    {"nativeSetWindowContainer", "(I[B)V", reinterpret_cast<void*>(nativeSetWindowContainer)},
    {"nativeSetKeyGrabs", "([BZZ[I[I)V", reinterpret_cast<void*>(nativeSetKeyGrabs)},
    {"nativeInjectKey", "([BJIZZ)V", reinterpret_cast<void*>(nativeInjectKey)},
    {"nativeReleaseInjected", "(J)V", reinterpret_cast<void*>(nativeReleaseInjected)},
    {"nativeImeEdit", "(I[BII[BIIZII)V", reinterpret_cast<void*>(nativeImeEdit)},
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
    gCallbacks.clientPid = env->GetStaticMethodID(gClass, "onWindowClientPid", "(II)V");
    gCallbacks.handleWindow = env->GetStaticMethodID(gClass, "onHandleWindow", "(II)V");
    gCallbacks.request = env->GetStaticMethodID(gClass, "onWindowRequest", "(II)V");
    gCallbacks.displayRequest = env->GetStaticMethodID(gClass, "onWindowDisplayRequest", "(II)V");
    gCallbacks.drag = env->GetStaticMethodID(gClass, "onWindowDrag", "(II)V");
    gCallbacks.sized = env->GetStaticMethodID(gClass, "onWindowSized", "(IIIII)V");
    gCallbacks.cursor = env->GetStaticMethodID(gClass, "onCursor", "(I[IIIIIIII)V");
    gCallbacks.icon = env->GetStaticMethodID(gClass, "onWindowIcon", "(I[B[II)V");
    gCallbacks.capture = env->GetStaticMethodID(gClass, "onKeyboardCapture", "(IZ)V");
    gCallbacks.lock = env->GetStaticMethodID(gClass, "onPointerLock", "(IZ)V");
    gCallbacks.trayItem = env->GetStaticMethodID(gClass, "onTrayItem", "(I[B[BIZIII[B[I[I[I[B)V");
    gCallbacks.trayRemoved = env->GetStaticMethodID(gClass, "onTrayItemRemoved", "(I)V");
    gCallbacks.clipboard = env->GetStaticMethodID(gClass, "onClipboard", "(I[B)V");
    gCallbacks.textInput = env->GetStaticMethodID(gClass, "onTextInput", "(IZII[BIIIIIIZZZ)V");
    gCallbacks.dragStart = env->GetStaticMethodID(gClass, "onDragStart", "(I[B[B[B[IIIIIIIF)V");
    gCallbacks.keyMonitor = env->GetStaticMethodID(gClass, "onKeyMonitor", "([BZIIII)V");
    gCallbacks.inputPanel = env->GetStaticMethodID(gClass, "onInputPanel", "(IZ)V");
    gCallbacks.idleInhibit = env->GetStaticMethodID(gClass, "onWindowIdleInhibit", "(IZ)V");
    gCallbacks.popupArea = env->GetStaticMethodID(gClass, "onPopupArea", "(II[IZ)V");
    if (env->RegisterNatives(gClass, kMethods, jint(sizeof kMethods / sizeof kMethods[0])) != 0) return JNI_ERR;
    if (!registerScreenCast(env)) ALOGW("screen cast: ScreenCastNative not registered");
    if (!registerCamera(env)) ALOGW("camera: CameraNative not registered");
    return JNI_VERSION_1_6;
}
