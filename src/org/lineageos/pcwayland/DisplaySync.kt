package org.lineageos.pcwayland

import android.content.Context
import android.hardware.display.DisplayManager
import android.os.Handler
import android.os.Looper
import android.util.DisplayMetrics
import android.view.Display
import android.view.WindowManager
import org.lineageos.pcwayland.core.Bounds
import kotlin.math.roundToInt

/**
 * Android's displays as the compositor's outputs (one wl_output each): their size, density, refresh rate and
 * place among the others (the display topology, in dp), kept up to date as displays come, change and go. A Linux
 * window shows on the display its Activity is on and sees that display's scale (README, "Several displays").
 */
class DisplaySync(private val context: Context) : DisplayManager.DisplayListener {
    private val manager = context.getSystemService(DisplayManager::class.java)
    private val known = mutableSetOf<Int>()

    /** Main thread. */
    fun start() {
        manager.registerDisplayListener(this, Handler(Looper.getMainLooper()))
        pushAll()
    }

    fun stop() = manager.unregisterDisplayListener(this)

    override fun onDisplayAdded(displayId: Int) = pushAll()

    override fun onDisplayChanged(displayId: Int) = pushAll()

    override fun onDisplayRemoved(displayId: Int) = pushAll()

    // The whole set every time: a topology change moves displays that did not change themselves.
    private fun pushAll() {
        val places = manager.displayTopology?.absoluteBounds
        // A screen cast's mirror (ScreenCastSession) is ours too, but it is not a place for windows.
        val displays = manager.displays.filter { it.state != Display.STATE_OFF && !ScreenCastSession.isMirror(it) }
        displays.forEach { display ->
            val metrics = DisplayMetrics()
            @Suppress("DEPRECATION")
            display.getRealMetrics(metrics)
            val place = places?.get(display.displayId)
            val work = workAreaOf(display)
            NativeCompositor.nativeSetDisplay(
                display.displayId, metrics.widthPixels, metrics.heightPixels, metrics.density,
                (display.refreshRate * 1000).roundToInt(), place?.left?.roundToInt() ?: 0, place?.top?.roundToInt() ?: 0,
                work?.let { it.right - it.left } ?: 0, work?.let { it.bottom - it.top } ?: 0,
            )
        }
        val present = displays.map { it.displayId }.toSet()
        (known - present).forEach(NativeCompositor::nativeRemoveDisplay)
        known.clear()
        known.addAll(present)
    }

    // The display without its bars, what a client sizing its own window must fit in; null when it cannot be read.
    private fun workAreaOf(display: Display): Bounds? = runCatching {
        TaskBounds.workAreaOf(context.createDisplayContext(display).getSystemService(WindowManager::class.java).maximumWindowMetrics)
    }.getOrNull()
}
