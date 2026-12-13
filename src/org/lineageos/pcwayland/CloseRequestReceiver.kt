package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * A user close of a Linux window's task. frameworks/base (AppCloseRequest) sends it instead of removing the task
 * of an activity that declares PROPERTY_HANDLES_CLOSE_REQUEST: [WindowHub] asks the client to close.
 */
class CloseRequestReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val taskId = intent.getIntExtra(EXTRA_TASK_ID, 0)
        if (taskId == 0) return
        (context.applicationContext as WaylandApp).windows.onCloseRequested(taskId)
    }

    private companion object {
        // frameworks/base AppCloseRequest.EXTRA_TASK_ID: change both together.
        const val EXTRA_TASK_ID = "org.lineageos.window.extra.TASK_ID"
    }
}
