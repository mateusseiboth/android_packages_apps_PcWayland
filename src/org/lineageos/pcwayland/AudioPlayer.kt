package org.lineageos.pcwayland

import android.media.AudioAttributes
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.SystemClock
import android.util.Log
import org.lineageos.pcwayland.core.AudioFormats
import org.lineageos.pcwayland.core.AudioIdle
import org.lineageos.pcwayland.core.PcmFormat

/**
 * What another thread may change on a playing [AudioPlayer]: its output ([device], null for the system's) and its
 * [gain]. The audio thread applies a change at its next write. [onPlayerChanged] runs on the audio thread when the
 * track playing changes ([playerId]), so a list of the players is not left with an old id.
 */
class PlayerControl(device: AudioDeviceInfo? = null, gain: Float = 1f, private val onPlayerChanged: () -> Unit = {}) {
    @Volatile
    var device: AudioDeviceInfo? = device
        set(value) {
            field = value
            version++
        }

    @Volatile
    var gain: Float = gain
        set(value) {
            field = value
            version++
        }

    @Volatile
    var version = 0
        private set

    /** The interface id of the track playing now (AudioPlaybackConfiguration's), 0 while there is none. */
    @Volatile
    var playerId = 0
        set(value) {
            if (field == value) return
            field = value
            onPlayerChanged()
        }
}

/**
 * The AudioTrack a sound pipe plays on (media usage), started on the first sound, paused on a gap or on silence and
 * released after two seconds of either ([AudioIdle]). [format] is the pipe's; [control] holds its output and gain.
 * Used from the audio thread only.
 */
class AudioPlayer(
    private val format: PcmFormat = AudioFormats.PLAYBACK,
    private val control: PlayerControl = PlayerControl(),
    private val idle: AudioIdle = AudioIdle(),
) {
    private var track: AudioTrack? = null
    private var appliedVersion = -1

    private val steps: Map<AudioIdle.Step, () -> Unit> = mapOf(
        AudioIdle.Step.Keep to {},
        AudioIdle.Step.Play to ::startTrack,
        AudioIdle.Step.Pause to { track?.pause() },
        AudioIdle.Step.Release to ::release,
    )

    /**
     * Plays the first [length] bytes of [pcm] (whole frames); blocks while the track is full. Silence is played only
     * while the track plays: a paused track would block the write.
     */
    fun play(pcm: ByteArray, length: Int) {
        steps.getValue(idle.onPcm(SystemClock.elapsedRealtime(), pcm, length))()
        if (!idle.isPlaying) return
        val playing = track ?: return
        applyControl(playing)
        val written = playing.write(pcm, 0, length, AudioTrack.WRITE_BLOCKING)
        if (written >= 0) return
        Log.w(TAG, "audio-out: AudioTrack.write $written")
        lose()
    }

    fun onQuiet() = steps.getValue(idle.onQuiet(SystemClock.elapsedRealtime()))()

    /** How long to wait for data before [onQuiet]. */
    fun waitMs() = idle.waitMs()

    fun release() {
        track?.release()
        track = null
        control.playerId = 0
    }

    private fun startTrack() {
        val playing = track ?: runCatching(::buildTrack).onFailure { Log.w(TAG, "audio-out: ${it.message}") }.getOrNull()
        track = playing
        if (playing == null) return idle.onTrackLost()
        appliedVersion = -1
        applyControl(playing)
        control.playerId = playing.getPlayerIId()
        runCatching { playing.play() }.onFailure { lose() }
    }

    // The preferred device is explicit routing: the audio policy honors it while the device is there, and plays on
    // the system's output when it is gone.
    private fun applyControl(playing: AudioTrack) {
        val version = control.version
        if (version == appliedVersion) return
        appliedVersion = version
        playing.setPreferredDevice(control.device)
        playing.setVolume(control.gain)
    }

    private fun lose() {
        release()
        idle.onTrackLost()
    }

    private fun buildTrack(): AudioTrack {
        val channels = CHANNEL_MASKS[format.channels] ?: AudioFormat.CHANNEL_OUT_STEREO
        val encoding = AudioFormat.ENCODING_PCM_16BIT
        val minBuffer = AudioTrack.getMinBufferSize(format.rate, channels, encoding)
        return AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build(),
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(encoding)
                    .setSampleRate(format.rate)
                    .setChannelMask(channels)
                    .build(),
            )
            .setBufferSizeInBytes(format.trackBufferBytes(minBuffer))
            .setPerformanceMode(PERFORMANCE_MODES[format.channels] ?: AudioTrack.PERFORMANCE_MODE_NONE)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
    }

    companion object {
        private const val TAG = "PcWayland"

        /** By the pipe's channel count ([PcmFormat.positions] has the same order). */
        private val CHANNEL_MASKS: Map<Int, Int> = mapOf(
            1 to AudioFormat.CHANNEL_OUT_MONO,
            2 to AudioFormat.CHANNEL_OUT_STEREO,
            6 to AudioFormat.CHANNEL_OUT_5POINT1,
            8 to AudioFormat.CHANNEL_OUT_7POINT1_SURROUND,
        )

        // Android's fast mixer takes mono and stereo only; more channels go to the normal or a direct output.
        private val PERFORMANCE_MODES: Map<Int, Int> = mapOf(
            1 to AudioTrack.PERFORMANCE_MODE_LOW_LATENCY,
            2 to AudioTrack.PERFORMANCE_MODE_LOW_LATENCY,
        )
    }
}
