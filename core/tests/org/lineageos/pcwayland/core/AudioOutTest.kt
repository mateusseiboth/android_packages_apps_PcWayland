package org.lineageos.pcwayland.core

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

class AudioOutFormatTest {
    @Test
    fun theContractIsS16leStereoAt48k() {
        assertEquals(48_000, AudioOutFormat.SAMPLE_RATE)
        assertEquals(2, AudioOutFormat.CHANNELS)
        assertEquals(4, AudioOutFormat.FRAME_BYTES)
    }

    @Test
    fun theFifoSitsNextToTheWaylandSocket() {
        assertEquals("/data/misc/pc-wayland/10/audio", AudioOutFormat.dirPath("/data/misc/pc-wayland", 10))
        // Container users are mapped uids, and Android services create files with umask 077.
        assertEquals(0b110_110_110, AudioOutFormat.FIFO_MODE)
    }

    @Test
    fun millisecondsBecomeWholeFrames() {
        assertEquals(192 * 20, AudioOutFormat.bytesForMs(20))
        assertEquals(0, AudioOutFormat.bytesForMs(0))
    }

    @Test
    fun theTrackBufferIsTheLargerOfAndroidsMinimumAndTheTarget() {
        assertEquals(AudioOutFormat.bytesForMs(AudioOutFormat.TRACK_BUFFER_MS), AudioOutFormat.trackBufferBytes(1024))
        assertEquals(64_000, AudioOutFormat.trackBufferBytes(64_000))
    }

    @Test
    fun thePipeHoldsLittleSoLatencyStaysLow() {
        assertEquals(true, AudioOutFormat.PIPE_BYTES <= AudioOutFormat.bytesForMs(100))
        assertEquals(0, AudioOutFormat.PIPE_BYTES % 4096)
    }
}

class PcmFramesTest {
    @Test
    fun wholeFramesAreReadyAndTheRestWaits() {
        val frames = PcmFrames(capacity = 16)
        byteArrayOf(1, 2, 3, 4, 5, 6).copyInto(frames.bytes, frames.freeOffset)
        assertEquals(4, frames.add(6))
        frames.drop(4)
        assertEquals(2, frames.pending)
        assertArrayEquals(byteArrayOf(5, 6), frames.bytes.copyOfRange(0, 2))
        assertEquals(14, frames.freeBytes)
    }

    @Test
    fun theRestCompletesAFrameWithTheNextRead() {
        val frames = PcmFrames(capacity = 16)
        byteArrayOf(1, 2, 3, 4, 5, 6).copyInto(frames.bytes, frames.freeOffset)
        frames.drop(frames.add(6))
        byteArrayOf(7, 8).copyInto(frames.bytes, frames.freeOffset)
        assertEquals(4, frames.add(2))
        assertArrayEquals(byteArrayOf(5, 6, 7, 8), frames.bytes.copyOfRange(0, 4))
    }

    @Test
    fun lessThanAFrameIsNotReady() {
        val frames = PcmFrames(capacity = 16)
        assertEquals(0, frames.add(3))
        assertEquals(3, frames.pending)
    }

    @Test
    fun clearForgetsAHalfFrame() {
        val frames = PcmFrames(capacity = 16)
        frames.add(3)
        frames.clear()
        assertEquals(0, frames.pending)
        assertEquals(16, frames.freeBytes)
    }
}

class AudioIdleTest {
    private val idle = AudioIdle(pauseAfterMs = 200, releaseAfterMs = 5_000)

    @Test
    fun theFirstDataStartsTheTrack() {
        assertEquals(AudioIdle.Step.Play, idle.onData(nowMs = 0))
        assertEquals(AudioIdle.Step.Keep, idle.onData(nowMs = 20))
    }

    @Test
    fun nothingHappensWhileQuietWithoutATrack() {
        assertEquals(AudioIdle.Step.Keep, idle.onQuiet(nowMs = 10_000))
    }

    @Test
    fun aShortGapKeepsPlaying() {
        idle.onData(nowMs = 0)
        assertEquals(AudioIdle.Step.Keep, idle.onQuiet(nowMs = 150))
    }

    // A paused track does not report underruns while the source is silent.
    @Test
    fun aLongerGapPausesOnce() {
        idle.onData(nowMs = 0)
        assertEquals(AudioIdle.Step.Pause, idle.onQuiet(nowMs = 250))
        assertEquals(AudioIdle.Step.Keep, idle.onQuiet(nowMs = 400))
    }

    @Test
    fun dataAfterAPauseResumes() {
        idle.onData(nowMs = 0)
        idle.onQuiet(nowMs = 250)
        assertEquals(AudioIdle.Step.Play, idle.onData(nowMs = 300))
    }

    @Test
    fun someSecondsOfQuietReleaseTheTrackOnce() {
        idle.onData(nowMs = 0)
        idle.onQuiet(nowMs = 250)
        assertEquals(AudioIdle.Step.Release, idle.onQuiet(nowMs = 5_000))
        assertEquals(AudioIdle.Step.Keep, idle.onQuiet(nowMs = 9_000))
        assertEquals(AudioIdle.Step.Play, idle.onData(nowMs = 9_100))
    }

    @Test
    fun releaseComesEvenWithoutAPauseInBetween() {
        idle.onData(nowMs = 0)
        assertEquals(AudioIdle.Step.Release, idle.onQuiet(nowMs = 6_000))
    }

    // Without a track nothing waits on the quiet: the reader sleeps until data comes.
    @Test
    fun theQuietIsCheckedOftenOnlyWhileATrackExists() {
        assertEquals(AudioIdle.IDLE_WAIT_MS, idle.waitMs())
        idle.onData(nowMs = 0)
        assertEquals(AudioIdle.BUSY_WAIT_MS, idle.waitMs())
        idle.onQuiet(nowMs = 250)
        assertEquals(AudioIdle.BUSY_WAIT_MS, idle.waitMs())
        idle.onQuiet(nowMs = 6_000)
        assertEquals(AudioIdle.IDLE_WAIT_MS, idle.waitMs())
    }

    // A container's sink writes silence while nothing plays (PipeWire 0.3.48 runs it with nothing linked): silence
    // is quiet, so the track pauses and goes as it does without data.
    @Test
    fun silenceIsQuiet() {
        idle.onData(nowMs = 0)
        assertEquals(AudioIdle.Step.Keep, idle.onPcm(nowMs = 100, pcm = ByteArray(8), length = 8))
        assertEquals(true, idle.isPlaying)
        assertEquals(AudioIdle.Step.Pause, idle.onPcm(nowMs = 250, pcm = ByteArray(8), length = 8))
        assertEquals(false, idle.isPlaying)
        assertEquals(AudioIdle.Step.Release, idle.onPcm(nowMs = 5_000, pcm = ByteArray(8), length = 8))
    }

    @Test
    fun silenceAloneNeverStartsATrack() {
        assertEquals(AudioIdle.Step.Keep, idle.onPcm(nowMs = 0, pcm = ByteArray(8), length = 8))
        assertEquals(false, idle.isPlaying)
    }

    @Test
    fun soundStartsTheTrackAndResumesIt() {
        val sound = byteArrayOf(0, 0, 1, 0)
        assertEquals(AudioIdle.Step.Play, idle.onPcm(nowMs = 0, pcm = sound, length = 4))
        assertEquals(true, idle.isPlaying)
        idle.onPcm(nowMs = 250, pcm = ByteArray(4), length = 4)
        assertEquals(AudioIdle.Step.Play, idle.onPcm(nowMs = 300, pcm = sound, length = 4))
    }

    @Test
    fun onlyTheBytesGivenAreLookedAt() {
        assertEquals(true, AudioIdle.isSilent(byteArrayOf(0, 0, 0, 0, 7), 4))
        assertEquals(false, AudioIdle.isSilent(byteArrayOf(0, 0, 0, 7), 4))
    }

    @Test
    fun byDefaultTheTrackGoesAfterTwoSecondsOfQuiet() {
        val idle = AudioIdle()
        idle.onData(nowMs = 0)
        assertEquals(AudioIdle.Step.Pause, idle.onQuiet(nowMs = 1_999))
        assertEquals(AudioIdle.Step.Release, idle.onQuiet(nowMs = 2_000))
    }

    @Test
    fun aLostTrackStartsAgainWithTheNextData() {
        idle.onData(nowMs = 0)
        idle.onTrackLost()
        assertEquals(AudioIdle.Step.Play, idle.onData(nowMs = 10))
    }
}
