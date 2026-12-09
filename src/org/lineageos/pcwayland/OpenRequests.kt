package org.lineageos.pcwayland

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.system.StructPollfd
import android.util.Log
import org.lineageos.pcwayland.core.OpenRequest
import org.lineageos.pcwayland.core.RequestLines
import java.io.FileDescriptor

/**
 * The containers' xdg-open: one thread reads the FIFO at [path] (/run/pc-wayland/open inside the
 * containers) and hands each request ([OpenRequest]) to [LinkOpener] on the main thread.
 */
class OpenRequests(context: Context, private val path: String) {
    @Volatile
    private var isRunning = false
    private var thread: Thread? = null
    private val opener = LinkOpener(context)
    private val main = Handler(Looper.getMainLooper())

    @Synchronized
    fun start() {
        if (thread != null) return
        isRunning = true
        thread = Thread(::run, "open-requests").apply { start() }
    }

    /** The thread ends within a wait ([WAIT_MS]). */
    @Synchronized
    fun stop() {
        isRunning = false
        thread = null
    }

    private fun run() {
        while (isRunning) {
            val fd = openFifo()
            if (fd == null) {
                Thread.sleep(RETRY_MS)
                continue
            }
            runCatching { pump(fd) }.onFailure { Log.w(TAG, "open: ${it.message}") }
            runCatching { Os.close(fd) }
        }
    }

    private fun pump(fd: FileDescriptor) {
        val poll = StructPollfd().apply {
            this.fd = fd
            events = OsConstants.POLLIN.toShort()
        }
        val bytes = ByteArray(OpenRequest.MAX_LINE_BYTES)
        val lines = RequestLines()
        while (isRunning) {
            if (Os.poll(arrayOf(poll), WAIT_MS) == 0) continue
            val count = Os.read(fd, bytes, 0, bytes.size)
            if (count <= 0) return
            lines.add(bytes, count).forEach(::dispatch)
        }
    }

    private fun dispatch(line: String) {
        val target = OpenRequest.parse(line)
        if (target == null) {
            Log.w(TAG, "open: refused ${line.take(LOGGED_CHARS)}")
            return
        }
        main.post { opener.open(target) }
    }

    private fun openFifo(): FileDescriptor? = try {
        Fifos.open(path, FIFO_MODE)
    } catch (e: ErrnoException) {
        Log.w(TAG, "open: $path: ${e.message}")
        null
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val RETRY_MS = 5_000L
        private const val WAIT_MS = 1_000
        private const val LOGGED_CHARS = 200

        /** Written by every container user (mapped uids, not Android's). */
        private const val FIFO_MODE = 0b110_110_110
    }
}
