package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** The Stop button of a remote control notification (LinuxRemoteInput). */
class RemoteInputStopReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val serial = LinuxRemoteInput.serialOf(intent) ?: return
        (context.applicationContext as WaylandApp).portal.remote.stopFromNotification(serial)
    }
}
