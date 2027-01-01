package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class PcmFormatTest {
    @Test
    fun theDefaultFormatsAreTheOldContract() {
        assertEquals(AudioOutFormat.SAMPLE_RATE, AudioFormats.PLAYBACK.rate)
        assertEquals(AudioOutFormat.FRAME_BYTES, AudioFormats.PLAYBACK.frameBytes)
        assertEquals(AudioOutFormat.PIPE_BYTES, AudioFormats.PLAYBACK.pipeBytes)
        assertEquals(MicInFormat.FRAME_BYTES, AudioFormats.MICROPHONE.frameBytes)
    }

    @Test
    fun thePipeGrowsWithTheChannelsInPowersOfTwo() {
        assertEquals(65_536, PcmFormat(48_000, 8).pipeBytes)
        assertEquals(65_536, PcmFormat(48_000, 6).pipeBytes)
    }

    @Test
    fun millisecondsAreWholeFramesAtAnyRate() {
        assertEquals(441 * 4, PcmFormat(44_100, 2).bytesForMs(10))
        assertEquals(480 * 16, PcmFormat(48_000, 8).bytesForMs(10))
    }

    @Test
    fun positionsFollowAndroidsInterleaving() {
        assertEquals(listOf("FL", "FR"), PcmFormat(48_000, 2).positions)
        assertEquals(listOf("FL", "FR", "FC", "LFE", "RL", "RR"), PcmFormat(48_000, 6).positions)
        assertEquals(listOf("FL", "FR", "FC", "LFE", "RL", "RR", "SL", "SR"), PcmFormat(48_000, 8).positions)
        assertEquals(listOf("MONO"), PcmFormat(48_000, 1).positions)
    }
}

class AudioFormatsTest {
    @Test
    fun anOutputThatSaysNothingGets48kStereo() {
        assertEquals(PcmFormat(48_000, 2), AudioFormats.forOutput(intArrayOf(), intArrayOf()))
    }

    @Test
    fun aDisplayWithSurroundGetsItsMostChannels() {
        assertEquals(PcmFormat(48_000, 8), AudioFormats.forOutput(intArrayOf(32_000, 44_100, 48_000), intArrayOf(2, 6, 8)))
        assertEquals(PcmFormat(48_000, 6), AudioFormats.forOutput(intArrayOf(48_000), intArrayOf(2, 6)))
    }

    @Test
    fun aRateOtherThan48kIsPickedOnlyWhen48kIsMissing() {
        assertEquals(44_100, AudioFormats.forOutput(intArrayOf(44_100, 96_000), intArrayOf(2)).rate)
        assertEquals(96_000, AudioFormats.forOutput(intArrayOf(32_000, 96_000), intArrayOf(2)).rate)
    }

    @Test
    fun aMicrophoneIsMonoUnlessItCannotBe() {
        assertEquals(PcmFormat(48_000, 1), AudioFormats.forInput(intArrayOf(), intArrayOf()))
        assertEquals(PcmFormat(48_000, 1), AudioFormats.forInput(intArrayOf(48_000), intArrayOf(1, 2)))
        assertEquals(PcmFormat(48_000, 2), AudioFormats.forInput(intArrayOf(48_000), intArrayOf(2)))
    }
}

class MicPipeTest {
    @Test
    fun theDefaultMicrophonePipeIsTheOldOne() {
        val pipe = MicPipe(AudioFormats.MICROPHONE)
        assertEquals(MicInFormat.PIPE_BYTES, pipe.pipeBytes)
        assertEquals(MicInFormat.CHUNK_BYTES, pipe.chunkBytes)
        assertEquals(MicInFormat.PROBE_BYTES, pipe.probeBytes)
    }

    @Test
    fun aStereoMicrophoneHasRoomForItsChunks() {
        val pipe = MicPipe(PcmFormat(48_000, 2))
        assertEquals(8_192, pipe.pipeBytes)
        assertEquals(false, pipe.isFull(0))
        assertEquals(true, pipe.isFull(pipe.pipeBytes - pipe.chunkBytes + 1))
        assertEquals(true, pipe.isReading(0))
        assertEquals(false, pipe.isReading(pipe.probeBytes))
    }
}

class ReaderProbeTest {
    private val pipe = MicPipe(AudioFormats.MICROPHONE)
    private val probe = ReaderProbe(pipe)

    @Test
    fun aProbeLeftInThePipeWaits() {
        assertEquals(ReaderProbe.Step.WAIT, probe.onPoll(pipe.probeBytes))
    }

    @Test
    fun theSourceRecordsOnceItTakesTwoProbesInARow() {
        assertEquals(ReaderProbe.Step.PROBE_AGAIN, probe.onPoll(0))
        assertEquals(ReaderProbe.Step.RECORD, probe.onPoll(0))
    }

    // PipeWire 0.3.48 starts a pipe source with nothing linked for a moment, until pc-audio stops it: it takes one
    // probe, not the next.
    @Test
    fun aSourceThatRanForAMomentStartsOver() {
        assertEquals(ReaderProbe.Step.PROBE_AGAIN, probe.onPoll(0))
        assertEquals(ReaderProbe.Step.WAIT, probe.onPoll(pipe.probeBytes))
        assertEquals(ReaderProbe.Step.PROBE_AGAIN, probe.onPoll(0))
    }

    @Test
    fun eachRecordingNeedsItsOwnTwoProbes() {
        probe.onPoll(0)
        probe.onPoll(0)
        assertEquals(ReaderProbe.Step.PROBE_AGAIN, probe.onPoll(0))
    }
}

class AudioBridgeTest {
    @Test
    fun fifosAreNamedByContainerKindAndDevice() {
        assertEquals("debian.out.12", AudioBridge.fifoName("debian", AudioBridge.Kind.SINK, 12))
        assertEquals("debian.in.3", AudioBridge.fifoName("debian", AudioBridge.Kind.SOURCE, 3))
        assertEquals("debian.app.1", AudioBridge.appFifoName("debian", 1))
    }

    @Test
    fun theOldPipesAreNotTakenForDevicePipes() {
        assertEquals(false, "debian.out.12".endsWith(AudioOutFormat.OUT_SUFFIX))
        assertEquals(false, "debian.in.3".endsWith(MicInFormat.IN_SUFFIX))
    }

    @Test
    fun aDeviceIsAnnouncedWithItsPipeInsideTheContainer() {
        val message = AudioBridge.deviceAdded(AudioBridge.Kind.SINK, 12, "debian.out.12", "DELL U2720Q (Display)", PcmFormat(48_000, 6))
        assertEquals(AudioBridge.DEVICE_ADDED, message.type)
        assertEquals("sink", message.string("kind"))
        assertEquals("android-out-12", message.string("node"))
        assertEquals("/run/pc-wayland/audio/debian.out.12", message.string("fifo"))
        assertEquals(6L, message.long("channels"))
        assertEquals("FL,FR,FC,LFE,RL,RR", message.string("position"))
    }

    @Test
    fun anAppStreamNeedsAKeyAndFallsBackForItsName() {
        val stream = AudioBridge.appStreamOf(BridgeMessage(AudioBridge.APP_OPEN, mapOf("app" to "firefox", "binary" to "firefox-bin")))
        assertEquals("firefox", stream?.app)
        assertEquals("firefox-bin", stream?.name)
        assertNull(AudioBridge.appStreamOf(BridgeMessage(AudioBridge.APP_OPEN, mapOf("name" to "Firefox"))))
    }

    @Test
    fun aFlatpakStreamCarriesItsAppIdAndIconName() {
        val message = BridgeMessage(
            AudioBridge.APP_OPEN,
            mapOf("app" to "com.google.Chrome", "name" to "Google Chrome", "binary" to "chrome", "app_id" to "com.google.Chrome", "icon" to "google-chrome"),
        )
        val stream = AudioBridge.appStreamOf(message)
        assertEquals("com.google.Chrome", stream?.appId)
        assertEquals("google-chrome", stream?.icon)
    }

    @Test
    fun anOlderPcAudioSendsNoAppIdOrIcon() {
        val stream = AudioBridge.appStreamOf(BridgeMessage(AudioBridge.APP_OPEN, mapOf("app" to "firefox", "name" to "Firefox")))
        assertEquals("", stream?.appId)
        assertEquals("", stream?.icon)
    }
}

class AudioAppsTest {
    private val nativeChrome = AppShortcut(
        "debian/google-chrome",
        "Google Chrome",
        LinuxApp(
            "debian", "google-chrome", "Google Chrome", listOf("/usr/bin/google-chrome-stable"), "png", false,
            icon = "google-chrome", startupWmClass = "Google-chrome",
        ),
    )
    private val flatpakChrome = AppShortcut(
        "debian/com.google.Chrome",
        "Google Chrome",
        LinuxApp(
            "debian", "com.google.Chrome", "Google Chrome", listOf("/usr/bin/flatpak", "run", "com.google.Chrome"), "png", false,
            icon = "com.google.Chrome", source = "flatpak", flatpak = "com.google.Chrome",
        ),
    )
    private val firefox = AppShortcut(
        "debian/firefox-esr",
        "Firefox ESR",
        LinuxApp("debian", "firefox-esr", "Firefox ESR", listOf("/usr/lib/firefox-esr/firefox-esr"), "png", false, icon = "firefox-esr"),
    )
    private val otherContainer = AppShortcut(
        "arch/com.google.Chrome",
        "Google Chrome",
        LinuxApp("arch", "com.google.Chrome", "Google Chrome", listOf("flatpak"), "png", false, flatpak = "com.google.Chrome"),
    )
    private val entries = listOf(otherContainer, nativeChrome, flatpakChrome, firefox)

    private fun stream(appId: String = "", icon: String = "", binary: String = "") =
        AudioBridge.AppStream(app = appId.ifEmpty { binary }, name = "x", binary = binary, appId = appId, icon = icon)

    @Test
    fun aFlatpakStreamIsItsFlatpakNotThePackageWithTheSameBinary() {
        val found = AudioApps.entryOf(entries, "debian", stream(appId = "com.google.Chrome", icon = "google-chrome", binary = "chrome"))
        assertEquals("debian/com.google.Chrome", found?.id)
    }

    @Test
    fun aFlatpakTheCatalogDoesNotKnowIsNoOtherApp() {
        assertNull(AudioApps.entryOf(entries, "debian", stream(appId = "org.example.Player", icon = "google-chrome", binary = "chrome")))
    }

    @Test
    fun aPackageStreamIsFoundByItsIconName() {
        assertEquals("debian/google-chrome", AudioApps.entryOf(entries, "debian", stream(icon = "google-chrome", binary = "chrome"))?.id)
    }

    @Test
    fun aPackageStreamIsFoundByItsBinary() {
        assertEquals("debian/firefox-esr", AudioApps.entryOf(entries, "debian", stream(binary = "firefox-esr"))?.id)
    }

    @Test
    fun onlyTheContainersOwnAppsCount() {
        assertEquals("arch/com.google.Chrome", AudioApps.entryOf(entries, "arch", stream(appId = "com.google.Chrome"))?.id)
        assertNull(AudioApps.entryOf(entries, "fedora", stream(appId = "com.google.Chrome")))
    }

    @Test
    fun aStreamWithNothingToMatchHasNoEntry() {
        assertNull(AudioApps.entryOf(entries, "debian", stream(binary = "speaker-test")))
    }
}

class AudioNamesTest {
    @Test
    fun aDeviceWithANameShowsItAndItsKind() {
        assertEquals("DELL U2720Q (Display)", AudioNames.describe("Display", "DELL U2720Q", isFixed = false))
    }

    @Test
    fun aFixedOrNamelessDeviceShowsItsKindOnly() {
        assertEquals("Speakers", AudioNames.describe("Speakers", "Generic PC", isFixed = true))
        assertEquals("USB", AudioNames.describe("USB", " ", isFixed = false))
        assertEquals("USB", AudioNames.describe("USB", "USB", isFixed = false))
    }
}

class MicChoiceTest {
    @Test
    fun allowAndAMissingChoiceRecord() {
        assertEquals(MicChoice.Decision.RECORD, MicChoice.decisionOf("allow"))
        assertEquals(MicChoice.Decision.RECORD, MicChoice.decisionOf(null))
    }

    @Test
    fun askAsksAndDenyStaysSilent() {
        assertEquals(MicChoice.Decision.ASK, MicChoice.decisionOf("ask"))
        assertEquals(MicChoice.Decision.SILENCE, MicChoice.decisionOf("deny"))
    }
}

class AppVolumeTest {
    @Test
    fun theCurveIsAndroidsPerAppOne() {
        assertEquals(1f, AppVolume.gainOf(100), 0f)
        assertEquals(0f, AppVolume.gainOf(0), 0f)
        assertEquals(0.125f, AppVolume.gainOf(50), 1e-6f)
        assertEquals(1f, AppVolume.gainOf(150), 0f)
    }

    @Test
    fun aPlayerIsKeptByContainerAndApp() {
        assertEquals("debian/firefox", AppVolume.keyOf("debian", "firefox"))
    }
}

class OutputKeyTest {
    @Test
    fun anOutputIsItsTypeAndAddress() {
        assertEquals(OutputKey(9, "CARD_0_DEV_3"), OutputKey.parse("9,CARD_0_DEV_3"))
        assertEquals("9,CARD_0_DEV_3", OutputKey(9, "CARD_0_DEV_3").encode())
        assertNull(OutputKey.parse(""))
        assertNull(OutputKey.parse("hdmi,x"))
    }

    @Test
    fun anEmptyAddressMatchesAnyDeviceOfTheType() {
        assertEquals(true, OutputKey(2, "").matches(2, "speaker"))
        assertEquals(false, OutputKey(11, "card=1;device=0").matches(11, "card=2;device=0"))
    }
}
