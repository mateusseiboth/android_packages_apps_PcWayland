package org.lineageos.pcwayland

import android.content.Context
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.SystemClock
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.Log
import org.lineageos.pcwayland.core.MicInFormat
import java.io.FileDescriptor

/**
 * One container's microphone: records with AudioRecord into the FIFO at [path] (`<container>.in`, which
 * PipeWire's `android-mic` source reads) only while that source reads, so Android shows its microphone
 * indicator only while a Linux app captures. Idle, a few ms of silence wait in the FIFO; when the source
 * takes them, recording starts. When the FIFO stays full ([MicInFormat.READER_GONE_MS]), it stops.
 */
class MicIn(private val context: Context, private val path: String) {
    @Volatile
    private var isRunning = false
    private var thread: Thread? = null

    @Synchronized
    fun start() {
        if (thread != null) return
        isRunning = true
        thread = Thread(::run, "mic-in").apply { start() }
    }

    /** The thread ends within a poll or a chunk. */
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
            runCatching { serve(fd) }.onFailure { Log.w(TAG, "mic-in: ${it.message}") }
            runCatching { Os.close(fd) }
        }
    }

    private fun serve(fd: FileDescriptor) {
        while (isRunning) {
            if (waitForReader(fd)) record(fd)
        }
    }

    // True once the source took the probe; false when stopped first.
    private fun waitForReader(fd: FileDescriptor): Boolean {
        drain(fd)
        write(fd, ByteArray(MicInFormat.PROBE_BYTES), MicInFormat.PROBE_BYTES)
        while (isRunning) {
            Thread.sleep(MicInFormat.IDLE_POLL_MS)
            if (MicInFormat.isReading(queued(fd))) return true
        }
        return false
    }

    private fun record(fd: FileDescriptor) {
        val recorder = runCatching(::buildRecord).onFailure { Log.w(TAG, "mic-in: ${it.message}") }.getOrNull()
        if (recorder == null) return Thread.sleep(RETRY_MS)
        try {
            recorder.startRecording()
            pump(fd, recorder)
        } finally {
            runCatching { recorder.stop() }
            recorder.release()
        }
    }

    // Returns when the source stopped reading, AudioRecord failed, or on stop.
    private fun pump(fd: FileDescriptor, recorder: AudioRecord) {
        val chunk = ByteArray(MicInFormat.CHUNK_BYTES)
        var fullSinceMs = 0L
        while (isRunning) {
            val count = recorder.read(chunk, 0, chunk.size)
            if (count < 0) {
                Log.w(TAG, "mic-in: AudioRecord.read $count")
                return
            }
            val now = SystemClock.elapsedRealtime()
            fullSinceMs = (fullSinceMs.takeIf { it > 0 } ?: now).takeIf { MicInFormat.isFull(queued(fd)) } ?: 0L
            if (fullSinceMs == 0L) write(fd, chunk, count)
            if (fullSinceMs > 0 && now - fullSinceMs >= MicInFormat.READER_GONE_MS) return
        }
    }

    private fun queued(fd: FileDescriptor) = Os.ioctlInt(fd, OsConstants.FIONREAD)

    // Only this app writes: with room for the chunk (isFull), the write never waits.
    private fun write(fd: FileDescriptor, bytes: ByteArray, count: Int) {
        runCatching { Os.write(fd, bytes, 0, count) }
    }

    // What the source left (stale sound, or the probe) goes, so it never hears an old recording.
    private fun drain(fd: FileDescriptor) {
        val buffer = ByteArray(MicInFormat.PIPE_BYTES)
        while (queued(fd) > 0 && runCatching { Os.read(fd, buffer, 0, buffer.size) }.getOrDefault(0) > 0) Unit
    }

    private fun openFifo(): FileDescriptor? = try {
        Fifos.open(path, FIFO_MODE).also(::prepare)
    } catch (e: ErrnoException) {
        Log.w(TAG, "mic-in: $path: ${e.message}")
        null
    }

    // The smallest pipe keeps the delay short; non-blocking, so a read racing the source never waits.
    private fun prepare(fd: FileDescriptor) {
        runCatching { Os.fcntlInt(fd, F_SETPIPE_SZ, MicInFormat.PIPE_BYTES) }
            .onFailure { Log.w(TAG, "mic-in: pipe size: ${it.message}") }
        Os.fcntlInt(fd, OsConstants.F_SETFL, Os.fcntlInt(fd, OsConstants.F_GETFL, 0) or OsConstants.O_NONBLOCK)
    }

    private fun buildRecord(): AudioRecord {
        val channels = AudioFormat.CHANNEL_IN_MONO
        val encoding = AudioFormat.ENCODING_PCM_16BIT
        val minBuffer = AudioRecord.getMinBufferSize(MicInFormat.SAMPLE_RATE, channels, encoding)
        val record = AudioRecord.Builder()
            .setContext(context)
            .setAudioSource(MediaRecorder.AudioSource.MIC)
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(encoding)
                    .setSampleRate(MicInFormat.SAMPLE_RATE)
                    .setChannelMask(channels)
                    .build(),
            )
            .setBufferSizeInBytes(maxOf(minBuffer, MicInFormat.CHUNK_BYTES * 4))
            .build()
        if (record.state == AudioRecord.STATE_INITIALIZED) return record
        record.release()
        throw IllegalStateException("AudioRecord not initialized")
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val RETRY_MS = 5_000L

        /** rw for everyone: container users are mapped uids, not Android's. */
        private const val FIFO_MODE = 0b110_110_110

        /** Linux's fcntl command (fcntl.h); OsConstants does not have it. */
        private const val F_SETPIPE_SZ = 1031
    }
}
