package org.lineageos.pcwayland

import android.os.Handler
import android.os.Looper
import android.view.SurfaceControl
import org.lineageos.pcwayland.core.WindowRequest

/**
 * The compositor in libpcwayland_jni. The native side runs its own thread: these calls only queue work
 * there. Its callbacks arrive on that thread and are moved to the main thread for [listener].
 */
object NativeCompositor {
    interface Listener {
        fun onWindowMapped(window: Int, title: String, appId: String, parent: Int, width: Int, height: Int, isSelfDecorated: Boolean)
        fun onWindowChanged(window: Int, title: String, appId: String)
        fun onWindowUnmapped(window: Int)
        fun onWindowRequest(window: Int, request: WindowRequest)
        fun onWindowDrag(window: Int, edges: Int)
        // A cursor image of width x height pixels shown at surfaceWidth x surfaceHeight logical, hotspot logical.
        fun onCursor(window: Int, pixels: IntArray?, width: Int, height: Int, surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int)
        fun onPointerLock(window: Int, isLocked: Boolean)
    }

    @Volatile
    var listener: Listener? = null

    private val main = Handler(Looper.getMainLooper())

    init {
        System.loadLibrary("pcwayland_jni")
    }

    private fun onMain(block: Listener.() -> Unit) {
        main.post { listener?.block() }
    }

    @JvmStatic
    fun onWindowMapped(window: Int, title: ByteArray, appId: ByteArray, parent: Int, width: Int, height: Int, isSelfDecorated: Boolean) =
        onMain { onWindowMapped(window, title.decodeToString(), appId.decodeToString(), parent, width, height, isSelfDecorated) }

    @JvmStatic
    fun onWindowChanged(window: Int, title: ByteArray, appId: ByteArray) =
        onMain { onWindowChanged(window, title.decodeToString(), appId.decodeToString()) }

    @JvmStatic
    fun onWindowUnmapped(window: Int) = onMain { onWindowUnmapped(window) }

    @JvmStatic
    fun onWindowRequest(window: Int, request: Int) {
        val known = WindowRequest.of(request) ?: return
        onMain { onWindowRequest(window, known) }
    }

    @JvmStatic
    fun onWindowDrag(window: Int, edges: Int) = onMain { onWindowDrag(window, edges) }

    @JvmStatic
    fun onCursor(window: Int, pixels: IntArray?, width: Int, height: Int, surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int) =
        onMain { onCursor(window, pixels, width, height, surfaceWidth, surfaceHeight, hotX, hotY) }

    @JvmStatic
    fun onPointerLock(window: Int, isLocked: Boolean) = onMain { onPointerLock(window, isLocked) }

    /** Null when serving, else why the socket could not be opened (for the log). */
    @JvmStatic
    external fun nativeStart(
        socketRoot: String, user: Int, density: Float, displayWidth: Int, displayHeight: Int,
        refreshMilliHz: Int, renderNode: String, repeatRate: Int, repeatDelayMs: Int,
    ): String?

    @JvmStatic external fun nativeStop()
    @JvmStatic external fun nativeAttach(window: Int, surfaceControl: SurfaceControl, width: Int, height: Int)
    @JvmStatic external fun nativeResize(window: Int, width: Int, height: Int)
    @JvmStatic external fun nativeDetach(window: Int)
    @JvmStatic external fun nativeFocus(window: Int, isFocused: Boolean)
    @JvmStatic external fun nativeStates(window: Int, isMaximized: Boolean, isFullscreen: Boolean, isSuspended: Boolean)
    @JvmStatic external fun nativeClose(window: Int)
    @JvmStatic external fun nativeMotion(window: Int, x: Float, y: Float, timeMs: Long)
    @JvmStatic external fun nativeButton(window: Int, button: Int, isPressed: Boolean, timeMs: Long)
    @JvmStatic external fun nativeAxis(window: Int, axis: Int, value: Float, value120: Int, source: Int, timeMs: Long)
    @JvmStatic external fun nativeLeave(window: Int)
    @JvmStatic external fun nativeRelative(window: Int, dx: Float, dy: Float, dxRaw: Float, dyRaw: Float, timeUs: Long)
    @JvmStatic external fun nativeKey(window: Int, code: Int, isPressed: Boolean, timeMs: Long)
    @JvmStatic external fun nativeSetKeymap(table: IntArray)
    @JvmStatic external fun nativeSetDensity(density: Float)
}
