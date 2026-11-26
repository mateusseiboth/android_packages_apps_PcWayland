package org.lineageos.pcwayland

import android.app.Activity
import android.app.ActivityManager
import android.app.TaskLocation
import android.graphics.Rect
import android.os.OutcomeReceiver
import android.util.Log
import org.lineageos.pcwayland.core.Bounds

/**
 * Where a Linux window's task is on the display, and moving it (AppTask.moveTaskTo: the desktop
 * windowing shell places it). Bounds are display pixels.
 */
class TaskBounds(private val activity: Activity) {
    fun current(): Bounds = boundsOf(activity.windowManager.currentWindowMetrics.bounds)

    fun display(): Bounds = boundsOf(activity.windowManager.maximumWindowMetrics.bounds)

    /** Asks for the task at [bounds]; [then] runs on the main thread once the system answered. */
    fun moveTo(bounds: Bounds, then: () -> Unit = {}) {
        val task = activity.getSystemService(ActivityManager::class.java).appTasks
            .firstOrNull { it.taskInfo?.taskId == activity.taskId }
            ?: return then()
        val location = TaskLocation(activity.display.displayId, Rect(bounds.left, bounds.top, bounds.right, bounds.bottom))
        task.moveTaskTo(location, activity.mainExecutor, object : OutcomeReceiver<TaskLocation, Exception> {
            override fun onResult(result: TaskLocation) = then()

            override fun onError(error: Exception) {
                Log.w(TAG, "moveTaskTo $bounds: ${error.message}")
                then()
            }
        })
    }

    private fun boundsOf(rect: Rect) = Bounds(rect.left, rect.top, rect.right, rect.bottom)

    companion object {
        private const val TAG = "PcWayland"
    }
}
