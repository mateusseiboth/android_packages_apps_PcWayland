package org.lineageos.pcwayland

import android.net.LocalSocket
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.system.StructPollfd
import android.util.Log
import org.lineageos.pcwayland.core.Bridge
import org.lineageos.pcwayland.core.BridgeMessage
import org.lineageos.pcwayland.core.RequestLines
import java.io.FileDescriptor
import java.io.IOException
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * One peer's connection: a thread reads its lines, and the files that came with them (SCM_RIGHTS, taken
 * in order by the lines that count them, "fds"); one more thread writes, so a peer that stops reading
 * never stalls the caller.
 */
class BridgeConnection(
    private val socket: LocalSocket,
    private val onLine: (BridgeConnection, BridgeMessage, List<FileDescriptor>) -> Unit,
    private val onClosed: (BridgeConnection) -> Unit,
) {
    @Volatile
    private var isOpen = true
    private val writer: ExecutorService = Executors.newSingleThreadExecutor()
    private val queuedFds = ArrayDeque<FileDescriptor>()

    fun start(name: String) {
        Thread(::run, "bridge-$name").start()
    }

    fun send(message: BridgeMessage) {
        if (!isOpen) return
        val bytes = message.encode().toByteArray(Charsets.UTF_8)
        if (bytes.size > Bridge.MAX_LINE_BYTES) {
            Log.w(TAG, "bridge: ${message.type} too long, not sent")
            return
        }
        runCatching {
            writer.execute {
                try {
                    socket.outputStream.write(bytes)
                } catch (e: IOException) {
                    close()
                }
            }
        }
    }

    /** The reading thread notices within a wait ([WAIT_MS]) and closes the socket. */
    fun close() {
        isOpen = false
        runCatching { socket.shutdownInput() }
    }

    private fun run() {
        try {
            read()
        } catch (e: IOException) {
            Log.w(TAG, "bridge: ${e.message}")
        } catch (e: ErrnoException) {
            Log.w(TAG, "bridge: ${e.message}")
        } finally {
            isOpen = false
            writer.shutdownNow()
            queuedFds.forEach(::closeQuietly)
            runCatching { socket.close() }
            onClosed(this)
        }
    }

    private fun read() {
        val poll = StructPollfd().apply {
            fd = socket.fileDescriptor
            events = OsConstants.POLLIN.toShort()
        }
        val bytes = ByteArray(READ_BYTES)
        val lines = RequestLines(Bridge.MAX_LINE_BYTES)
        while (isOpen) {
            if (Os.poll(arrayOf(poll), WAIT_MS) == 0) continue
            val count = socket.inputStream.read(bytes)
            if (count <= 0) return
            takeFds()
            lines.add(bytes, count).forEach(::dispatch)
        }
    }

    // LocalSocket keeps only the files of the last read: they are queued at once.
    private fun takeFds() {
        socket.ancillaryFileDescriptors?.forEach { queuedFds.addLast(it) }
        if (queuedFds.size <= Bridge.MAX_QUEUED_FDS) return
        isOpen = false
        Log.w(TAG, "bridge: too many files without a line, connection closed")
    }

    private fun dispatch(line: String) {
        val message = BridgeMessage.parse(line)
        if (message == null) {
            Log.w(TAG, "bridge: not a message: ${line.take(LOGGED_CHARS)}")
            return
        }
        val fds = List(minOf(message.fdCount, queuedFds.size)) { queuedFds.removeFirst() }
        try {
            onLine(this, message, fds)
        } catch (e: RuntimeException) {
            Log.w(TAG, "bridge: ${message.type}: ${e.message}")
        } finally {
            fds.forEach(::closeQuietly)
        }
    }

    private fun closeQuietly(fd: FileDescriptor) {
        runCatching { Os.close(fd) }
    }

    private companion object {
        const val TAG = "PcWayland"
        const val READ_BYTES = 16_384
        const val WAIT_MS = 1_000
        const val LOGGED_CHARS = 200
    }
}
