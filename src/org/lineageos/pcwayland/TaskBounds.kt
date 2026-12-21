package org.lineageos.pcwayland

import android.app.Activity
import android.app.ActivityManager
import android.app.TaskLocation
import android.graphics.Rect
import android.graphics.RectF
import android.hardware.display.DisplayManager
import android.os.OutcomeReceiver
import android.util.DisplayMetrics
import android.util.Log
import android.view.Display
import android.view.WindowInsets
import android.view.WindowMetrics
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.DisplaySpot

/**
 * Where a Linux window's task is on the display, and moving it (AppTask.moveTaskTo: the desktop
 * windowing shell places it). Bounds are display pixels.
 */
class TaskBounds(private val activity: Activity) {
    fun current(): Bounds = boundsOf(activity.windowManager.currentWindowMetrics.bounds)

    fun display(): Bounds = boundsOf(activity.windowManager.maximumWindowMetrics.bounds)

    fun displayId(): Int = activity.display.displayId

    /** The display without the status bar and the taskbar: what a maximized window fills. */
    fun stable(): Bounds = workAreaOf(activity.windowManager.maximumWindowMetrics)

    fun isMaximized(): Boolean = activity.isInMultiWindowMode && current() == stable()

    /**
     * The displays the mouse can reach, placed as in Android's display topology (the layout set in the
     * display settings). Empty when there is no topology, as with a single display.
     */
    fun displaySpots(): List<DisplaySpot> {
        val manager = activity.getSystemService(DisplayManager::class.java)
        val placed = manager.displayTopology?.absoluteBounds ?: return emptyList()
        return (0 until placed.size()).mapNotNull { i ->
            manager.getDisplay(placed.keyAt(i))?.let { spotOf(it, placed.valueAt(i)) }
        }
    }

    /**
     * Asks for the task at [bounds] on the display [displayId]; [then] runs on the main thread once the
     * system answered.
     */
    fun moveTo(bounds: Bounds, displayId: Int = displayId(), then: () -> Unit = {}) {
        val task = activity.getSystemService(ActivityManager::class.java).appTasks
            .firstOrNull { it.taskInfo?.taskId == activity.taskId }
            ?: return then()
        val location = TaskLocation(displayId, Rect(bounds.left, bounds.top, bounds.right, bounds.bottom))
        task.moveTaskTo(location, activity.mainExecutor, object : OutcomeReceiver<TaskLocation, Exception> {
            override fun onResult(result: TaskLocation) = then()

            override fun onError(error: Exception) {
                Log.w(TAG, "moveTaskTo $displayId $bounds: ${error.message}")
                then()
            }
        })
    }

    private fun boundsOf(rect: Rect) = Bounds(rect.left, rect.top, rect.right, rect.bottom)

    // The topology sizes each display in dp from its own logical density: the same density here.
    private fun spotOf(display: Display, dp: RectF): DisplaySpot? {
        val metrics = DisplayMetrics()
        @Suppress("DEPRECATION")
        display.getRealMetrics(metrics)
        if (dp.width() <= 0f || metrics.widthPixels <= 0) return null
        val density = metrics.widthPixels / dp.width()
        return DisplaySpot(display.displayId, dp.left, dp.top, density, metrics.widthPixels, metrics.heightPixels)
    }

    companion object {
        private const val TAG = "PcWayland"

        /** The display of [metrics] without the status bar, the taskbar and the cutout, in display pixels. */
        fun workAreaOf(metrics: WindowMetrics): Bounds {
            val bars = WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout()
            val insets = metrics.windowInsets.getInsetsIgnoringVisibility(bars)
            val b = metrics.bounds
            return Bounds(b.left + insets.left, b.top + insets.top, b.right - insets.right, b.bottom - insets.bottom)
        }
    }
}
