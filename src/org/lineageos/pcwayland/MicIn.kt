package org.lineageos.pcwayland

import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.SystemClock
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.Log
import org.lineageos.pcwayland.core.AudioFormats
import org.lineageos.pcwayland.core.MicChoice
import org.lineageos.pcwayland.core.MicFeed
import org.lineageos.pcwayland.core.MicInFormat
import org.lineageos.pcwayland.core.MicPipe
import org.lineageos.pcwayland.core.PcmFormat
import org.lineageos.pcwayland.core.ReaderProbe
import java.io.FileDescriptor

/**
 * One microphone pipe of [container]: records with AudioRecord into the FIFO at [path] (`<container>.in`, which
 * PipeWire's `android-mic` source reads, or `<container>.in.<id>` of one Android input, [device]) only while that
 * source reads for a Linux app, so Android shows its microphone indicator only then. Idle, a few ms of silence wait in
 * the FIFO ([ReaderProbe]). pc-audio says whether a stream is linked to the source (`audio.source`, kept in
 * [WaylandApp.captureReports]): with nothing linked the source never counts as reading; with a stream linked the first
 * probe it takes does. Without its word (an older pc-audio) the source must take the probe twice in a row (a source
 * that ran for a moment takes it once). Then the container's microphone choice decides ([MicAccess]): allow records,
 * deny feeds silence, ask feeds silence while the person has not answered. It stops when the last stream is unlinked,
 * or when the FIFO stays full ([MicFeed]). AudioRecord is read without waiting, so a microphone that gives nothing
 * never holds the thread.
 */
class MicIn(
    private val context: Context,
    private val path: String,
    private val container: String,
    format: PcmFormat = AudioFormats.MICROPHONE,
    private val device: AudioDeviceInfo? = null,
) {
    private val pipe = MicPipe(format)
    private val access get() = (context.applicationContext as WaylandApp).micAccess
    private val reports get() = (context.applicationContext as WaylandApp).captureReports

    @Volatile
    private var isRunning = false
    private var thread: Thread? = null

    // What feeds the source, by the container's choice; each returns true while the source still reads.
    private val feeders: Map<MicChoice.Decision, (FileDescriptor) -> Boolean> = mapOf(
        MicChoice.Decision.RECORD to ::record,
        MicChoice.Decision.ASK to { fd -> pump(fd, ::readSilence, ASK_RECHECK_MS) },
        MicChoice.Decision.SILENCE to { fd -> pump(fd, ::readSilence) },
    )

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
            if (!waitForReader(fd)) continue
            while (isRunning && feeders.getValue(access.decide(container))(fd)) Unit
        }
    }

    // True once the source keeps taking the probe; false when stopped first.
    private fun waitForReader(fd: FileDescriptor): Boolean {
        drain(fd)
        writeProbe(fd)
        val probe = ReaderProbe(pipe)
        while (isRunning) {
            Thread.sleep(MicInFormat.IDLE_POLL_MS)
            when (probe.onPoll(queued(fd), reports.stateOf(path))) {
                ReaderProbe.Step.RECORD -> return true
                ReaderProbe.Step.PROBE_AGAIN -> writeProbe(fd)
                ReaderProbe.Step.WAIT -> Unit
            }
        }
        return false
    }

    private fun writeProbe(fd: FileDescriptor) = write(fd, ByteArray(pipe.probeBytes), pipe.probeBytes)

    private fun record(fd: FileDescriptor): Boolean {
        val recorder = runCatching(::buildRecord).onFailure { Log.w(TAG, "mic-in: ${it.message}") }.getOrNull()
        if (recorder == null) {
            Thread.sleep(RETRY_MS)
            return false
        }
        val releaseCallLink = holdCallLink()
        try {
            recorder.startRecording()
            return pump(fd, { chunk -> readNow(recorder, chunk) })
        } finally {
            runCatching { recorder.stop() }
            recorder.release()
            releaseCallLink()
        }
    }

    // What the recorder has now; with nothing, a chunk's time passes first, so the caller paces itself.
    private fun readNow(recorder: AudioRecord, chunk: ByteArray): Int {
        val count = recorder.read(chunk, 0, chunk.size, AudioRecord.READ_NON_BLOCKING)
        if (count == 0) Thread.sleep(CHUNK_MS)
        return count
    }

    // Silence at the pace of a recording: the Linux app keeps getting samples, all zero.
    private fun readSilence(chunk: ByteArray): Int {
        Thread.sleep(CHUNK_MS)
        chunk.fill(0)
        return chunk.size
    }

    /**
     * Writes what [read] gives while the source reads ([MicFeed]). False when the source stopped reading, reading
     * failed, or on stop; true when [forMs] passed with the source still reading (the choice is then read again).
     */
    private fun pump(fd: FileDescriptor, read: (ByteArray) -> Int, forMs: Long = Long.MAX_VALUE): Boolean {
        val chunk = ByteArray(pipe.chunkBytes)
        val silence = ByteArray(pipe.chunkBytes)
        val startMs = SystemClock.elapsedRealtime()
        val feed = MicFeed(pipe, startMs)
        val writers: Map<MicFeed.Step, (Int) -> Unit> = mapOf(
            MicFeed.Step.WRITE to { count -> write(fd, chunk, count) },
            MicFeed.Step.SILENCE to { _ -> write(fd, silence, silence.size) },
            MicFeed.Step.SKIP to { _ -> },
        )
        while (isRunning) {
            val count = read(chunk)
            if (count < 0) {
                Log.w(TAG, "mic-in: AudioRecord.read $count")
                return false
            }
            val now = SystemClock.elapsedRealtime()
            val writer = writers[feed.onChunk(now, count, queued(fd), reports.stateOf(path))] ?: return false
            writer(count)
            if (now - startMs >= forMs) return true
        }
        return false
    }

    // A Bluetooth microphone carries sound only while the call link is up: it is asked for while this records, and
    // given back after. Returns what gives it back (nothing to do for other microphones).
    private fun holdCallLink(): () -> Unit {
        val input = device?.takeIf { it.type in CALL_LINK_TYPES } ?: return {}
        val manager = context.getSystemService(AudioManager::class.java)
        val output = manager.availableCommunicationDevices.firstOrNull { it.type == input.type && it.address == input.address }
        if (output == null || !manager.setCommunicationDevice(output)) return {}
        return { manager.clearCommunicationDevice() }
    }

    private fun queued(fd: FileDescriptor) = Os.ioctlInt(fd, OsConstants.FIONREAD)

    // Only this app writes: with room for the chunk (isFull), the write never waits.
    private fun write(fd: FileDescriptor, bytes: ByteArray, count: Int) {
        runCatching { Os.write(fd, bytes, 0, count) }
    }

    // What the source left (stale sound, or the probe) goes, so it never hears an old recording.
    private fun drain(fd: FileDescriptor) {
        val buffer = ByteArray(pipe.pipeBytes)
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
        runCatching { Os.fcntlInt(fd, F_SETPIPE_SZ, pipe.pipeBytes) }
            .onFailure { Log.w(TAG, "mic-in: pipe size: ${it.message}") }
        Os.fcntlInt(fd, OsConstants.F_SETFL, Os.fcntlInt(fd, OsConstants.F_GETFL, 0) or OsConstants.O_NONBLOCK)
    }

    private fun buildRecord(): AudioRecord {
        val format = pipe.format
        val channels = CHANNEL_MASKS[format.channels] ?: AudioFormat.CHANNEL_IN_MONO
        val encoding = AudioFormat.ENCODING_PCM_16BIT
        val minBuffer = AudioRecord.getMinBufferSize(format.rate, channels, encoding)
        val record = AudioRecord.Builder()
            .setContext(context)
            .setAudioSource(SOURCES[device?.type ?: AudioDeviceInfo.TYPE_UNKNOWN] ?: MediaRecorder.AudioSource.MIC)
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(encoding)
                    .setSampleRate(format.rate)
                    .setChannelMask(channels)
                    .build(),
            )
            .setBufferSizeInBytes(maxOf(minBuffer, pipe.chunkBytes * 4))
            .build()
        if (record.state != AudioRecord.STATE_INITIALIZED) {
            record.release()
            throw IllegalStateException("AudioRecord not initialized")
        }
        record.setPreferredDevice(device)
        return record
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val RETRY_MS = 5_000L
        private const val CHUNK_MS = 10L

        /** While the person has not answered the question, how often the choice is read again. */
        private const val ASK_RECHECK_MS = 1_000L

        /** rw for everyone: container users are mapped uids, not Android's. */
        private const val FIFO_MODE = 0b110_110_110

        /** Linux's fcntl command (fcntl.h); OsConstants does not have it. */
        private const val F_SETPIPE_SZ = 1031

        private val CALL_LINK_TYPES = setOf(AudioDeviceInfo.TYPE_BLUETOOTH_SCO, AudioDeviceInfo.TYPE_BLE_HEADSET)

        // A call link's microphone records with the source calls use; every other one with MIC.
        private val SOURCES: Map<Int, Int> = CALL_LINK_TYPES.associateWith { MediaRecorder.AudioSource.VOICE_COMMUNICATION }

        private val CHANNEL_MASKS: Map<Int, Int> = mapOf(
            1 to AudioFormat.CHANNEL_IN_MONO,
            2 to AudioFormat.CHANNEL_IN_STEREO,
        )
    }
}
