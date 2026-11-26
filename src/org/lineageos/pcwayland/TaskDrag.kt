package org.lineageos.pcwayland

import kotlin.math.roundToInt
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.WindowDrag

/**
 * A window following the pointer after its own title bar asked for it (xdg_toplevel.move, or resize
 * with [edges]), from the pointer at ([startX], [startY]) in display pixels.
 */
class TaskDrag(private val task: TaskBounds, private val edges: Int, private val startX: Float, private val startY: Float, density: Float) {
    private val start = task.current()
    private val display = task.display()
    private val minSize = (MIN_TASK_DP * density).roundToInt()
    private var wanted: Bounds? = null
    private var sent = start
    private var isSending = false

    fun onPointer(x: Float, y: Float) {
        wanted = WindowDrag.boundsFor(start, edges, (x - startX).roundToInt(), (y - startY).roundToInt(), minSize, display)
        sendWanted()
    }

    // One request at a time: each is a shell transition, and only the newest position matters.
    private fun sendWanted() {
        val next = wanted ?: return
        if (isSending || next == sent) return
        wanted = null
        sent = next
        isSending = true
        task.moveTo(next) {
            isSending = false
            sendWanted()
        }
    }

    companion object {
        // The smallest resizable task the system accepts (config default_minimal_size_resizable_task).
        private const val MIN_TASK_DP = 220
    }
}
