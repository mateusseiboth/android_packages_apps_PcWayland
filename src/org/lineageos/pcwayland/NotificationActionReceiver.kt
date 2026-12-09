package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** What the person did with a Linux notification (its PendingIntents): handed to [LinuxNotifications]. */
class NotificationActionReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        (context.applicationContext as WaylandApp).notifications.onIntent(intent)
    }
}
