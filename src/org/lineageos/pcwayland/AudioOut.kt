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
 * The containers' sound: PipeWire writes PCM ([AudioOutFormat]) into the FIFO at [path]
 * (/run/pc-wayland/audio-out inside the containers) and one thread plays it through [AudioPlayer].
 * The FIFO is opened for reading and writing, so writers can come and go without an end of file and
 * a writer never waits for a reader.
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
        makeFifo()
        Os.open(path, OsConstants.O_RDWR or OsConstants.O_CLOEXEC, 0).also(::shrinkPipe)
    } catch (e: ErrnoException) {
        Log.w(TAG, "audio-out: $path: ${e.message}")
        null
    }

    // Android services run with umask 077: the mode is set again after mkfifo.
    private fun makeFifo() {
        val stat = runCatching { Os.lstat(path) }.getOrNull()
        if (stat != null && !OsConstants.S_ISFIFO(stat.st_mode)) Os.remove(path)
        if (stat == null || !OsConstants.S_ISFIFO(stat.st_mode)) Os.mkfifo(path, AudioOutFormat.FIFO_MODE)
        Os.chmod(path, AudioOutFormat.FIFO_MODE)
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
