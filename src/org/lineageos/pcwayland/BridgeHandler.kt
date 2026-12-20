package org.lineageos.pcwayland

import android.os.ParcelFileDescriptor
import org.lineageos.pcwayland.core.BridgeMessage
import java.io.FileDescriptor

/**
 * One service of the bridge (BRIDGE.md), such as "notifications": [LinuxBridgeService] hands it the lines
 * whose type starts with "<service>." from the peers that asked for it in their hello.
 */
interface BridgeHandler {
    val service: String

    /** The peer said hello asking for this service: what an earlier peer of its container left is stale. */
    fun onHello(peer: BridgePeer) {}

    /**
     * A line of the peer, on its connection's thread. [fds] are the line's files, in order; they are closed
     * once this returns, so read them here.
     */
    fun onMessage(peer: BridgePeer, message: BridgeMessage, fds: List<FileDescriptor>)

    /** The connection ended (the peer went away, or the service stopped). */
    fun onDisconnected(peer: BridgePeer) {}
}

/** A connected process of a container: its container, its host uid and pid, and the services it uses. */
class BridgePeer(
    val container: String,
    val uid: Int,
    val pid: Int,
    private val connection: BridgeConnection,
) {
    @Volatile
    var services: Set<String> = emptySet()
        internal set

    /** Queued for the peer's connection with [fds] (closed once sent); dropped when it is gone. */
    fun send(message: BridgeMessage, fds: List<ParcelFileDescriptor> = emptyList()) = connection.send(message, fds)

    override fun toString() = "$container (uid $uid, pid $pid)"
}
