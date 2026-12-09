package org.lineageos.pcwayland

import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.system.StructPollfd
import android.util.Log
import org.lineageos.pcwayland.core.AudioOutFormat
import org.lineageos.pcwayland.core.PcmFrames
import java.io.FileDescriptor

/**
 * One container's sound: its PipeWire writes PCM ([AudioOutFormat]) into the FIFO at [path]
 * (/run/pc-wayland/audio/<container>.out inside, see [AudioHub]) and one thread plays it through [AudioPlayer].
 * The FIFO is opened as [Fifos.open] does.
 */
class AudioOut(private val path: String) {
    @Volatile
    private var isRunning = false
    private var thread: Thread? = null

    @Synchronized
    fun start() {
        if (thread != null) return
        isRunning = true
        thread = Thread(::run, "audio-out").apply { start() }
    }

    /** The thread ends within a wait ([AudioPlayer.waitMs]). */
    @Synchronized
    fun stop() {
        isRunning = false
        thread = null
    }

    private fun run() {
        val player = AudioPlayer()
        val frames = PcmFrames(AudioOutFormat.PIPE_BYTES)
        while (isRunning) {
            val fd = openFifo()
            if (fd == null) {
                Thread.sleep(RETRY_MS)
                continue
            }
            runCatching { pump(fd, player, frames) }.onFailure { Log.w(TAG, "audio-out: ${it.message}") }
            runCatching { Os.close(fd) }
            frames.clear()
        }
        player.release()
    }

    // Returns at an end of file (the FIFO is then opened again) or when stopped.
    private fun pump(fd: FileDescriptor, player: AudioPlayer, frames: PcmFrames) {
        val poll = StructPollfd().apply {
            this.fd = fd
            events = OsConstants.POLLIN.toShort()
        }
        while (isRunning) {
            if (Os.poll(arrayOf(poll), player.waitMs()) == 0) {
                player.onQuiet()
                continue
            }
            val count = Os.read(fd, frames.bytes, frames.freeOffset, frames.freeBytes)
            if (count <= 0) return
            val ready = frames.add(count)
            if (ready == 0) continue
            player.play(frames.bytes, ready)
            frames.drop(ready)
        }
    }

    private fun openFifo(): FileDescriptor? = try {
        Fifos.open(path, AudioOutFormat.FIFO_MODE).also(::shrinkPipe)
    } catch (e: ErrnoException) {
        Log.w(TAG, "audio-out: $path: ${e.message}")
        null
    }

    // A small pipe keeps what the writer is ahead (the latency) short.
    private fun shrinkPipe(fd: FileDescriptor) {
        runCatching { Os.fcntlInt(fd, F_SETPIPE_SZ, AudioOutFormat.PIPE_BYTES) }
            .onFailure { Log.w(TAG, "audio-out: pipe size: ${it.message}") }
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val RETRY_MS = 5_000L

        /** Linux's fcntl command (fcntl.h); OsConstants does not have it. */
        private const val F_SETPIPE_SZ = 1031
    }
}
