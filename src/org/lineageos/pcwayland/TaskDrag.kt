package org.lineageos.pcwayland

import kotlin.math.roundToInt
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.DisplayLayout
import org.lineageos.pcwayland.core.Landing
import org.lineageos.pcwayland.core.WindowDrag

/**
 * A window following the pointer after its own title bar asked for it (xdg_toplevel.move, or resize
 * with [edges]), from the pointer at ([startX], [startY]) in display pixels.
 *
 * While the button is held the window stays on its display. A move released with the pointer on
 * another display (Android keeps sending the drag there, in this display's coordinates) puts the window
 * on that display, as the shell does for windows with Android's caption.
 */
class TaskDrag(private val task: TaskBounds, private val edges: Int, private val startX: Float, private val startY: Float, density: Float) {
    private val start = task.current()
    private val display = task.display()
    private val displayId = task.displayId()
    private val displays = task.displaySpots()
    private val minSize = (MIN_TASK_DP * density).roundToInt()
    private var wanted: Landing? = null
    private var sent = Landing(displayId, start)
    private var isSending = false

    fun onPointer(x: Float, y: Float) {
        want(onThisDisplay(x, y))
    }

    /** The button went up at ([x], [y]): the last position, maybe on another display. */
    fun onRelease(x: Float, y: Float) {
        want(onOtherDisplay(x, y) ?: onThisDisplay(x, y))
    }

    private fun onThisDisplay(x: Float, y: Float) =
        Landing(displayId, WindowDrag.boundsFor(start, edges, (x - startX).roundToInt(), (y - startY).roundToInt(), minSize, display))

    private fun onOtherDisplay(x: Float, y: Float): Landing? {
        if (edges != 0) return null
        val from = displays.firstOrNull { it.id == displayId } ?: return null
        val dx = (x - startX).roundToInt()
        val dy = (y - startY).roundToInt()
        val moved = Bounds(start.left + dx, start.top + dy, start.right + dx, start.bottom + dy)
        return DisplayLayout.landing(moved, x, y, from, displays)
    }

    private fun want(landing: Landing) {
        wanted = landing
        sendWanted()
    }

    // One request at a time: each is a shell transition, and only the newest position matters.
    private fun sendWanted() {
        val next = wanted ?: return
        if (isSending || next == sent) return
        wanted = null
        sent = next
        isSending = true
        task.moveTo(next.bounds, next.displayId) {
            isSending = false
            sendWanted()
        }
    }

    companion object {
        // The smallest resizable task the system accepts (config default_minimal_size_resizable_task).
        private const val MIN_TASK_DP = 220
    }
}
