package org.lineageos.pcwayland.core

/**
 * The audio contract with the containers: PipeWire's default sink writes raw PCM, S16LE, 48 kHz,
 * stereo interleaved, into the container's own FIFO in the audio folder next to the Wayland socket
 * (/run/pc-wayland/audio/<container>.out inside the containers); pc-containerd makes the folder and the
 * FIFOs before PipeWire starts. The microphone goes the other way ([MicInFormat]).
 */
object AudioOutFormat {
    const val SAMPLE_RATE = 48_000
    const val CHANNELS = 2
    const val FRAME_BYTES = 2 * CHANNELS
    const val DIR_NAME = "audio"
    const val OUT_SUFFIX = ".out"

    /** rw for everyone: container users are mapped uids, not Android's. */
    const val FIFO_MODE = 0b110_110_110

    /** What the AudioTrack holds at least: low latency, without underruns at every scheduling hiccup. */
    const val TRACK_BUFFER_MS = 60

    /** The FIFO's pipe size (F_SETPIPE_SZ): what a writer can be ahead of the speakers, about 85 ms. */
    const val PIPE_BYTES = 16_384

    fun dirPath(socketRoot: String, user: Int) = "$socketRoot/$user/$DIR_NAME"

    fun bytesForMs(ms: Int) = SAMPLE_RATE / 1000 * ms * FRAME_BYTES

    fun trackBufferBytes(minBufferBytes: Int) = maxOf(minBufferBytes, bytesForMs(TRACK_BUFFER_MS))
}

/**
 * The microphone: the app writes raw PCM, S16LE, 48 kHz, mono, into the container's `<container>.in`
 * FIFO, which PipeWire's default source reads, and records only while the source reads it (a Linux app
 * captures): data left in the FIFO for [READER_GONE_MS] means nobody does.
 */
object MicInFormat {
    const val SAMPLE_RATE = 48_000
    const val FRAME_BYTES = 2
    const val IN_SUFFIX = ".in"

    /** One page, the smallest pipe: about 42 ms waits in it at most. */
    const val PIPE_BYTES = 4_096

    /** What is read from AudioRecord and written at a time: 10 ms. */
    const val CHUNK_BYTES = SAMPLE_RATE / 1000 * 10 * FRAME_BYTES

    /** Silence left in the FIFO while idle: once the source takes it, a Linux app records. */
    const val PROBE_BYTES = SAMPLE_RATE / 1000 * 5 * FRAME_BYTES

    const val IDLE_POLL_MS = 100L
    const val READER_GONE_MS = 300L

    /** The pipe has no room for the next chunk: the source is not reading. */
    fun isFull(queuedBytes: Int) = queuedBytes > PIPE_BYTES - CHUNK_BYTES

    /** The probe was taken: the source reads. */
    fun isReading(queuedBytes: Int) = queuedBytes < PROBE_BYTES
}

/**
 * Bytes read from the FIFO, cut at whole frames: a read can end inside a frame, and that part waits
 * for the next read. Read into [bytes] at [freeOffset], at most [freeBytes].
 */
class PcmFrames(capacity: Int, private val frameBytes: Int = AudioOutFormat.FRAME_BYTES) {
    val bytes = ByteArray(capacity)
    var pending = 0
        private set
    val freeOffset get() = pending
    val freeBytes get() = bytes.size - pending

    /** [count] bytes were read; returns how many bytes from the start make whole frames. */
    fun add(count: Int): Int {
        pending += count
        return pending / frameBytes * frameBytes
    }

    /** The first [count] bytes were played. */
    fun drop(count: Int) {
        bytes.copyInto(bytes, 0, count, pending)
        pending -= count
    }

    /** A writer went away: a half frame of it must not start the next writer's stream. */
    fun clear() {
        pending = 0
    }
}

/**
 * When the AudioTrack plays, pauses and goes away. A short gap keeps it playing; a longer one pauses it
 * (no underrun reports while the source is silent); two seconds of quiet release it until new data. Digital
 * silence is quiet too ([onPcm]): a container's sink that writes only zeros (PipeWire 0.3.48 runs it with nothing
 * linked) does not keep Android's mixer, and so the PC, awake.
 */
class AudioIdle(private val pauseAfterMs: Long = 200, private val releaseAfterMs: Long = 2_000) {
    sealed interface Step {
        object Keep : Step
        object Play : Step
        object Pause : Step
        object Release : Step
    }

    private sealed interface Track {
        object Gone : Track
        object Playing : Track
        object Paused : Track
    }

    private var track: Track = Track.Gone
    private var lastDataMs = 0L

    /** The track plays: what comes is written to it (silence too, so the sound keeps its timing). */
    val isPlaying get() = track == Track.Playing

    /** The first [length] bytes of [pcm] came: sound is data, silence is quiet. */
    fun onPcm(nowMs: Long, pcm: ByteArray, length: Int): Step =
        if (isSilent(pcm, length)) onQuiet(nowMs) else onData(nowMs)

    fun onData(nowMs: Long): Step {
        lastDataMs = nowMs
        if (track == Track.Playing) return Step.Keep
        track = Track.Playing
        return Step.Play
    }

    fun onQuiet(nowMs: Long): Step {
        val quietMs = nowMs - lastDataMs
        if (track == Track.Gone) return Step.Keep
        if (quietMs >= releaseAfterMs) return Step.Release.also { track = Track.Gone }
        if (quietMs >= pauseAfterMs && track == Track.Playing) return Step.Pause.also { track = Track.Paused }
        return Step.Keep
    }

    /** The track failed or was released from outside: the next data makes a new one. */
    fun onTrackLost() {
        track = Track.Gone
    }

    /** How long the reader waits for data before calling [onQuiet] (also how soon it sees a stop). */
    fun waitMs(): Int = if (track == Track.Gone) IDLE_WAIT_MS else BUSY_WAIT_MS

    companion object {
        const val BUSY_WAIT_MS = 50
        const val IDLE_WAIT_MS = 1_000

        /** Only zeros in the first [length] bytes. */
        fun isSilent(pcm: ByteArray, length: Int) = (0 until length).all { pcm[it] == 0.toByte() }
    }
}
