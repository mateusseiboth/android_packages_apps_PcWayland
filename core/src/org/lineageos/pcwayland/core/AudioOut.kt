package org.lineageos.pcwayland.core

/**
 * The audio contract with the containers: PipeWire's default sink writes raw PCM, S16LE, 48 kHz,
 * stereo interleaved, into a FIFO the app makes next to the Wayland socket (/run/pc-wayland/audio-out
 * inside every container).
 */
object AudioOutFormat {
    const val SAMPLE_RATE = 48_000
    const val CHANNELS = 2
    const val FRAME_BYTES = 2 * CHANNELS
    const val FIFO_NAME = "audio-out"

    /** rw for everyone: container users are mapped uids, not Android's. */
    const val FIFO_MODE = 0b110_110_110

    /** What the AudioTrack holds at least: low latency, without underruns at every scheduling hiccup. */
    const val TRACK_BUFFER_MS = 60

    /** The FIFO's pipe size (F_SETPIPE_SZ): what a writer can be ahead of the speakers, about 85 ms. */
    const val PIPE_BYTES = 16_384

    fun fifoPath(socketRoot: String, user: Int) = "$socketRoot/$user/$FIFO_NAME"

    fun bytesForMs(ms: Int) = SAMPLE_RATE / 1000 * ms * FRAME_BYTES

    fun trackBufferBytes(minBufferBytes: Int) = maxOf(minBufferBytes, bytesForMs(TRACK_BUFFER_MS))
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
 * (no underrun reports while the source is silent); some seconds of quiet release it until new data.
 */
class AudioIdle(private val pauseAfterMs: Long = 200, private val releaseAfterMs: Long = 5_000) {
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
    }
}
