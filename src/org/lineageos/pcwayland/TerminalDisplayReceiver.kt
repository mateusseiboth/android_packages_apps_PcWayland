package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * PcTerminal's focused window is on [EXTRA_DISPLAY] (absent: no Terminal window has the focus). An app typed in a
 * Terminal has no launch of ours to match, so its window opens on that display (WindowHub). Signature permission:
 * only PcTerminal may say it.
 */
class TerminalDisplayReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val displayId = intent.takeIf { it.hasExtra(EXTRA_DISPLAY) }?.getIntExtra(EXTRA_DISPLAY, 0)
        (context.applicationContext as WaylandApp).windows.onTerminalDisplay(displayId)
    }

    companion object {
        const val EXTRA_DISPLAY = "org.lineageos.pcterminal.extra.DISPLAY"
    }
}
