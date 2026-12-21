package org.lineageos.pcwayland.core

import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

data class Bounds(val left: Int, val top: Int, val right: Int, val bottom: Int)

/** Where a Linux window's Activity opens, and what happens after its close button. */
object WindowPlacement {
    /**
     * Centered on the display at the client's logical size times the density, the caption above the
     * content; a client that names no size gets two thirds of the display.
     */
    fun launchBounds(width: Int, height: Int, density: Double, displayWidth: Int, displayHeight: Int, captionPx: Int): Bounds =
        launchBoundsIn(width, height, density, Bounds(0, 0, displayWidth, displayHeight), captionPx)

    /**
     * [launchBounds] inside [area] (display pixels): the display without its status bar and taskbar, so no edge
     * of a new window, nor the resize handle on it, starts under a bar.
     */
    fun launchBoundsIn(width: Int, height: Int, density: Double, area: Bounds, captionPx: Int): Bounds {
        val areaWidth = max(1, area.right - area.left)
        val areaHeight = max(1, area.bottom - area.top)
        val wanted = width > 0 && height > 0
        val w = if (wanted) (width * density).roundToInt() else areaWidth * 2 / 3
        val h = if (wanted) (height * density).roundToInt() + captionPx else areaHeight * 2 / 3
        val shownW = min(w, areaWidth)
        val shownH = min(h, areaHeight)
        val left = area.left + (areaWidth - shownW) / 2
        val top = area.top + (areaHeight - shownH) / 2
        return Bounds(left, top, left + shownW, top + shownH)
    }

    /**
     * A window with a parent (xdg_toplevel.set_parent: a dialog) at the size [launchBounds] gives it,
     * centered over its parent's task and kept inside the parent's display. All bounds are pixels of
     * that display.
     */
    fun boundsOverParent(width: Int, height: Int, density: Double, parent: Bounds, display: Bounds, captionPx: Int): Bounds {
        val size = launchBounds(width, height, density, display.right - display.left, display.bottom - display.top, captionPx)
        val w = size.right - size.left
        val h = size.bottom - size.top
        val left = ((parent.left + parent.right - w) / 2).coerceIn(display.left, display.right - w)
        val top = ((parent.top + parent.bottom - h) / 2).coerceIn(display.top, display.bottom - h)
        return Bounds(left, top, left + w, top + h)
    }

    /**
     * [task] with its content [dw] x [dh] pixels larger (smaller when negative): the top left corner
     * stays, and the size stays within [display].
     */
    fun resizedBy(task: Bounds, dw: Int, dh: Int, display: Bounds): Bounds {
        val width = (task.right - task.left + dw).coerceIn(1, max(1, display.right - display.left))
        val height = (task.bottom - task.top + dh).coerceIn(1, max(1, display.bottom - display.top))
        return Bounds(task.left, task.top, task.left + width, task.top + height)
    }

    /**
     * The close button asks the app to close (xdg_toplevel.close). An app that keeps its window (it asks
     * to save first, or refuses) gets its Activity back.
     */
    fun shouldReopen(isClosedByUser: Boolean, isStillMapped: Boolean) = isClosedByUser && isStillMapped
}
