package org.lineageos.pcwayland

import android.os.Handler
import android.os.Looper
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.WindowPlacement

/**
 * Keeps a Linux window's task the size of the client's content. A client may settle on a size of its
 * own after acking the window's (a minimum size, a terminal's character grid, an app or an X11 window
 * resizing itself): once that size holds for a moment, the task takes it, so no black band shows at
 * the window's right and bottom. Not while the window is dragged, maximized or full screen.
 */
class TaskFit(private val task: TaskBounds, private val view: () -> WaylandView?, private val canResize: () -> Boolean) {
    private data class Sized(val width: Int, val height: Int, val frameWidth: Int, val frameHeight: Int)

    private val main = Handler(Looper.getMainLooper())
    private val check = Runnable { fit() }
    private var sized: Sized? = null
    private var lastTry: Pair<Bounds, Bounds>? = null

    /** The client's size and the window's when the compositor compared them, in pixels. */
    fun onSized(width: Int, height: Int, frameWidth: Int, frameHeight: Int) {
        main.removeCallbacks(check)
        sized = Sized(width, height, frameWidth, frameHeight).takeUnless { width == frameWidth && height == frameHeight }
        if (sized != null) main.postDelayed(check, SETTLE_MS)
    }

    fun stop() {
        main.removeCallbacks(check)
        sized = null
    }

    private fun fit() {
        val wanted = sized ?: return
        val shown = view() ?: return
        if (shown.isDragging) {
            main.postDelayed(check, SETTLE_MS)
            return
        }
        // The window changed size since: the client is configured again and reports anew.
        if (shown.width != wanted.frameWidth || shown.height != wanted.frameHeight || !canResize()) return
        val from = task.current()
        val dw = wanted.width - wanted.frameWidth
        val dh = wanted.height - wanted.frameHeight
        val to = WindowPlacement.resizedBy(from, dw, dh, task.display())
        // Once from each size: the system may keep the task larger (its minimum size) or smaller (the display).
        if (to == from || lastTry == (from to to)) return
        lastTry = from to to
        task.moveTo(to)
    }

    companion object {
        // Long enough for a client that catches up over a few frames, or a resize still under way.
        private const val SETTLE_MS = 300L
    }
}
