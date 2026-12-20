package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** The Stop button of a screen cast's notification (ScreenCastSession): handed to [LinuxPortal]. */
class ScreenCastStopReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val serial = ScreenCastSession.serialOf(intent) ?: return
        (context.applicationContext as WaylandApp).portal.stopCast(serial)
    }
}
