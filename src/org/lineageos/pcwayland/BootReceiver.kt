package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** Starts the compositor when the user's session is up (any component starting runs WaylandApp). */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (CompositorService.isForThisUser()) context.startService(Intent(context, CompositorService::class.java))
    }
}
