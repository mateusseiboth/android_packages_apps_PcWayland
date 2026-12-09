package org.lineageos.pcwayland

import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.system.Os
import android.system.OsConstants
import android.system.StructPollfd
import android.util.Log
import org.lineageos.pcwayland.core.Bridge
import org.lineageos.pcwayland.core.BridgeMessage
import org.lineageos.pcwayland.core.BridgePeers
import java.io.Closeable
import java.io.FileDescriptor
import java.util.concurrent.ConcurrentHashMap

/**
 * The containers' bridge to Android (BRIDGE.md): serves [path] (/run/pc-wayland/bridge inside every
 * container), lets in only processes of this user's containers (SO_PEERCRED, then the cgroup), and hands
 * each line to the handler of its service: one [BridgeHandler] per service, by name.
 */
class LinuxBridgeService(private val path: String, private val user: Int, handlers: List<BridgeHandler>) {
    private class Listener(val bound: LocalSocket, val server: LocalServerSocket) : Closeable {
        override fun close() = bound.close()
    }

    private val handlers = handlers.associateBy { it.service }
    private val peers = ConcurrentHashMap<BridgeConnection, BridgePeer>()
    private val ownTypes: Map<String, (BridgePeer, BridgeMessage) -> Unit> = mapOf(Bridge.HELLO to ::hello)

    @Volatile
    private var isRunning = false
    private var thread: Thread? = null

    @Synchronized
    fun start() {
        if (thread != null) return
        isRunning = true
        thread = Thread(::run, "linux-bridge").apply { start() }
    }

    /** The threads end within a wait ([WAIT_MS]); every peer gets onDisconnected. */
    @Synchronized
    fun stop() {
        isRunning = false
        thread = null
        peers.keys.forEach(BridgeConnection::close)
    }

    private fun run() {
        while (isRunning) {
            val listener = listen()
            if (listener == null) {
                Thread.sleep(RETRY_MS)
                continue
            }
            runCatching { acceptAll(listener) }.onFailure { Log.w(TAG, "bridge: ${it.message}") }
            runCatching { listener.close() }
        }
    }

    // Android services run with umask 077: the mode is set after bind. A socket left by an earlier
    // process is removed first, or bind fails.
    private fun listen(): Listener? {
        val bound = LocalSocket(LocalSocket.SOCKET_STREAM)
        return try {
            runCatching { Os.lstat(path) }.getOrNull()?.takeIf { OsConstants.S_ISSOCK(it.st_mode) }?.let { Os.remove(path) }
            bound.bind(LocalSocketAddress(path, LocalSocketAddress.Namespace.FILESYSTEM))
            Os.chmod(path, Bridge.SOCKET_MODE)
            Listener(bound, LocalServerSocket(bound.fileDescriptor))
        } catch (e: Exception) {
            Log.w(TAG, "bridge: $path: ${e.message}")
            runCatching { bound.close() }
            null
        }
    }

    private fun acceptAll(listener: Listener) {
        val poll = StructPollfd().apply {
            fd = listener.bound.fileDescriptor
            events = OsConstants.POLLIN.toShort()
        }
        while (isRunning) {
            if (Os.poll(arrayOf(poll), WAIT_MS) == 0) continue
            welcome(listener.server.accept())
        }
    }

    private fun welcome(socket: LocalSocket) {
        val credentials = runCatching { socket.peerCredentials }.getOrNull()
        val uid = credentials?.uid?.toLong()?.and(UID_MASK) ?: -1L
        val container = credentials?.takeIf { BridgePeers.isContainerUid(uid, user) }?.let { PeerContainers.containerOf(it.pid, user) }
        if (credentials == null || container == null) {
            Log.w(TAG, "bridge: refused uid ${credentials?.uid} pid ${credentials?.pid}")
            runCatching { socket.close() }
            return
        }
        val connection = BridgeConnection(socket, ::onLine, ::onClosed)
        peers[connection] = BridgePeer(container, credentials.uid, credentials.pid, connection)
        connection.start(container)
    }

    private fun onLine(connection: BridgeConnection, message: BridgeMessage, fds: List<FileDescriptor>) {
        val peer = peers[connection] ?: return
        ownTypes[message.type]?.let { return it(peer, message) }
        val handler = handlers[message.service]?.takeIf { message.service in peer.services }
        if (handler == null) {
            Log.w(TAG, "bridge: $peer: ${message.type} not taken")
            return
        }
        handler.onMessage(peer, message, fds)
    }

    // The services both sides know; each one's handler learns that the peer now speaks for its container.
    private fun hello(peer: BridgePeer, message: BridgeMessage) {
        val taken = message.list("services").filterIsInstance<String>().filter { it in handlers }.toSet()
        val added = taken - peer.services
        peer.services = peer.services + taken
        peer.send(BridgeMessage(Bridge.HELLO, mapOf("version" to Bridge.VERSION, "services" to taken.toList())))
        added.forEach { handlers.getValue(it).onHello(peer) }
    }

    private fun onClosed(connection: BridgeConnection) {
        val peer = peers.remove(connection) ?: return
        peer.services.mapNotNull(handlers::get).forEach { it.onDisconnected(peer) }
    }

    private companion object {
        const val TAG = "PcWayland"
        const val RETRY_MS = 5_000L
        const val WAIT_MS = 1_000
        const val UID_MASK = 0xffff_ffffL
    }
}
