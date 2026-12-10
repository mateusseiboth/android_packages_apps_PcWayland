package org.lineageos.pcwayland

import android.content.Context
import android.provider.Settings
import android.util.Log
import org.lineageos.pcwayland.core.A11y
import org.lineageos.pcwayland.core.BridgeMessage
import java.io.FileDescriptor
import java.util.concurrent.ConcurrentHashMap

/**
 * Screen readers of the containers (the bridge's "a11y" service, BRIDGE.md; pc-a11y in the containers). Orca
 * asks, through org.freedesktop.a11y.KeyboardMonitor, to see keys before the focused Linux app: the compositor
 * takes those keys and they come back here, to be sent to the container's monitor. While a container has a
 * screen reader, TalkBack stays quiet in that container's windows (setting [QUIET_KEY]).
 */
class LinuxA11y(private val context: Context) : BridgeHandler {
    override val service = A11y.SERVICE

    private val peers = ConcurrentHashMap<String, BridgePeer>()

    override fun onHello(peer: BridgePeer) {
        peers[peer.container] = peer
    }

    override fun onMessage(peer: BridgePeer, message: BridgeMessage, fds: List<FileDescriptor>) {
        if (message.type != A11y.GRABS) {
            Log.w(TAG, "a11y: $peer: ${message.type} refused")
            return
        }
        val grabs = A11y.grabsOf(message)
        NativeCompositor.nativeSetKeyGrabs(peer.container.encodeToByteArray(), grabs.isAllKeys, grabs.isWatching, grabs.modifiers, grabs.keystrokes)
    }

    // Its grabs go with it: the keys are the app's again.
    override fun onDisconnected(peer: BridgePeer) {
        if (!peers.remove(peer.container, peer)) return
        NativeCompositor.nativeSetKeyGrabs(peer.container.encodeToByteArray(), false, false, IntArray(0), IntArray(0))
    }

    /** A key the compositor took for [container]'s screen reader (main thread). */
    fun onKey(container: String, isReleased: Boolean, state: Int, keysym: Int, unichar: Int, keycode: Int) {
        peers[container]?.send(A11y.keyOf(isReleased, state, keysym, unichar, keycode))
    }

    /** A screen reader of [container] is running, and the person wants TalkBack quiet over its windows. */
    fun isTalkBackQuietFor(container: String): Boolean =
        peers.containsKey(container) && Settings.Secure.getInt(context.contentResolver, QUIET_KEY, 1) != 0

    companion object {
        private const val TAG = "PcWayland"

        /** Settings.Secure, 1 (default) or 0: TalkBack stays quiet in the windows of a container that has a screen reader. */
        const val QUIET_KEY = "pc_linux_quiet_talkback"
    }
}
