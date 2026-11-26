package org.lineageos.pcwayland

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.SystemClock
import android.util.Log
import org.lineageos.pcwayland.core.AudioIdle
import org.lineageos.pcwayland.core.AudioOutFormat

/**
 * The AudioTrack the containers' sound plays on (media usage), started on the first data, paused on a
 * gap and released after some quiet ([AudioIdle]). Used from the audio thread only.
 */
class AudioPlayer(private val idle: AudioIdle = AudioIdle()) {
    private var track: AudioTrack? = null

    private val steps: Map<AudioIdle.Step, () -> Unit> = mapOf(
        AudioIdle.Step.Keep to {},
        AudioIdle.Step.Play to ::startTrack,
        AudioIdle.Step.Pause to { track?.pause() },
        AudioIdle.Step.Release to ::release,
    )

    /** Plays the first [length] bytes of [pcm] (whole frames); blocks while the track is full. */
    fun play(pcm: ByteArray, length: Int) {
        steps.getValue(idle.onData(SystemClock.elapsedRealtime()))()
        val written = track?.write(pcm, 0, length, AudioTrack.WRITE_BLOCKING) ?: return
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
    }

    private fun startTrack() {
        val playing = track ?: runCatching(::buildTrack).onFailure { Log.w(TAG, "audio-out: ${it.message}") }.getOrNull()
        track = playing
        if (playing == null) return idle.onTrackLost()
        runCatching { playing.play() }.onFailure { lose() }
    }

    private fun lose() {
        release()
        idle.onTrackLost()
    }

    private fun buildTrack(): AudioTrack {
        val channels = AudioFormat.CHANNEL_OUT_STEREO
        val encoding = AudioFormat.ENCODING_PCM_16BIT
        val minBuffer = AudioTrack.getMinBufferSize(AudioOutFormat.SAMPLE_RATE, channels, encoding)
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
                    .setSampleRate(AudioOutFormat.SAMPLE_RATE)
                    .setChannelMask(channels)
                    .build(),
            )
            .setBufferSizeInBytes(AudioOutFormat.trackBufferBytes(minBuffer))
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
    }

    companion object {
        private const val TAG = "PcWayland"
    }
}
