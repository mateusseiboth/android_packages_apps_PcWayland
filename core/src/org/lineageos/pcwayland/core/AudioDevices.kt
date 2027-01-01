package org.lineageos.pcwayland.core

/**
 * A PCM stream on a sound pipe: S16LE, [rate] frames a second, [channels] interleaved in Android's order (which is
 * also the order of [positions], PipeWire's channel names).
 */
data class PcmFormat(val rate: Int, val channels: Int) {
    val frameBytes get() = BYTES_PER_SAMPLE * channels

    fun bytesForMs(ms: Int) = (rate.toLong() * ms / 1000).toInt() * frameBytes

    /** What the AudioTrack holds at least: low latency, without underruns at every scheduling hiccup. */
    fun trackBufferBytes(minBufferBytes: Int) = maxOf(minBufferBytes, bytesForMs(AudioOutFormat.TRACK_BUFFER_MS))

    /** The playback pipe (F_SETPIPE_SZ, a power of two): about [PIPE_MS] a writer can be ahead of the speakers. */
    val pipeBytes get() = powerOfTwoAtLeast(bytesForMs(PIPE_MS))

    val positions: List<String> get() = POSITIONS[channels] ?: List(channels) { "AUX$it" }

    companion object {
        private const val BYTES_PER_SAMPLE = 2
        private const val PIPE_MS = 85
        private const val PAGE_BYTES = 4_096

        // Android's masks interleave front left, front right, center, LFE, back left, back right, side left, side
        // right; PipeWire calls the back pair RL and RR.
        private val POSITIONS: Map<Int, List<String>> = mapOf(
            1 to listOf("MONO"),
            2 to listOf("FL", "FR"),
            6 to listOf("FL", "FR", "FC", "LFE", "RL", "RR"),
            8 to listOf("FL", "FR", "FC", "LFE", "RL", "RR", "SL", "SR"),
        )

        fun powerOfTwoAtLeast(bytes: Int): Int {
            var size = PAGE_BYTES
            while (size < bytes) size *= 2
            return size
        }
    }
}

/** The formats of the sound pipes: the old fixed ones, and the one each Android device gets. */
object AudioFormats {
    val PLAYBACK = PcmFormat(AudioOutFormat.SAMPLE_RATE, AudioOutFormat.CHANNELS)
    val MICROPHONE = PcmFormat(MicInFormat.SAMPLE_RATE, 1)

    private const val DEFAULT_RATE = 48_000
    private const val MAX_RATE = 192_000
    private const val STEREO = 2
    private const val MONO = 1
    private val PREFERRED_RATES = listOf(48_000, 44_100)

    /** 7.1 before 5.1: a display that takes them gets its most channels. */
    private val SURROUND = listOf(8, 6)

    /** An output: 48 kHz when it has it, and its most channels among 7.1, 5.1 and stereo. Empty lists say "any". */
    fun forOutput(rates: IntArray, channelCounts: IntArray) =
        PcmFormat(rateOf(rates), SURROUND.firstOrNull { it in channelCounts } ?: STEREO)

    /** An input: mono, unless the device cannot record mono. */
    fun forInput(rates: IntArray, channelCounts: IntArray) =
        PcmFormat(rateOf(rates), if (channelCounts.isEmpty() || MONO in channelCounts) MONO else STEREO)

    private fun rateOf(rates: IntArray): Int {
        if (rates.isEmpty()) return DEFAULT_RATE
        return PREFERRED_RATES.firstOrNull { it in rates } ?: rates.filter { it <= MAX_RATE }.maxOrNull() ?: DEFAULT_RATE
    }
}

/**
 * A microphone pipe of [format]: the app writes what it records, PipeWire's pipe source reads it while a Linux app
 * captures (see [MicInFormat], whose numbers are this for the default mono 48 kHz).
 */
class MicPipe(val format: PcmFormat) {
    /** About 40 ms, one page at least. */
    val pipeBytes = PcmFormat.powerOfTwoAtLeast(format.bytesForMs(PIPE_MS))

    /** What is read from AudioRecord and written at a time: 10 ms. */
    val chunkBytes = format.bytesForMs(CHUNK_MS)

    /** Silence left in the FIFO while idle: once the source takes it, a Linux app records. */
    val probeBytes = format.bytesForMs(PROBE_MS)

    /** The pipe has no room for the next chunk: the source is not reading. */
    fun isFull(queuedBytes: Int) = queuedBytes > pipeBytes - chunkBytes

    /** The probe was taken: the source reads. */
    fun isReading(queuedBytes: Int) = queuedBytes < probeBytes

    private companion object {
        const val PIPE_MS = 40
        const val CHUNK_MS = 10
        const val PROBE_MS = 5
    }
}

/**
 * What pc-audio last said about a microphone pipe's source (`audio.source`): whether a Linux app's stream is linked to
 * it. UNKNOWN while no pc-audio said anything (an older one, or none connected): the pipe's reads are all there is.
 */
enum class CaptureReport { UNKNOWN, LINKED, UNLINKED }

/** The [CaptureReport] of each microphone pipe, by its path; any thread. */
class CaptureReports {
    private val reports = java.util.concurrent.ConcurrentHashMap<String, CaptureReport>()

    fun set(path: String, isLinked: Boolean) {
        reports[path] = if (isLinked) CaptureReport.LINKED else CaptureReport.UNLINKED
    }

    fun stateOf(path: String): CaptureReport = reports[path] ?: CaptureReport.UNKNOWN

    /** Every pipe whose path starts with [prefix] (a container's, `<dir>/<container>.`) is UNKNOWN again. */
    fun forget(prefix: String) {
        reports.keys.removeIf { it.startsWith(prefix) }
    }
}

/**
 * Whether a Linux app records from a microphone pipe of [pipe], from the probe of silence left in it
 * ([MicPipe.probeBytes]), looked at every [MicInFormat.IDLE_POLL_MS], and pc-audio's [CaptureReport]. A source with
 * nothing linked never records, whatever it reads; one with a stream linked records once it takes a probe. Without
 * pc-audio's word the probe must be taken [takesToRecord] times in a row, a fresh one each time: a source that runs
 * for a moment takes one (PipeWire 0.3.48 starts a pipe tunnel with nothing linked until pc-audio stops it again);
 * one a Linux app records from takes every one.
 */
class ReaderProbe(private val pipe: MicPipe, private val takesToRecord: Int = 2) {
    enum class Step { WAIT, PROBE_AGAIN, RECORD }

    private var taken = 0

    private val takesByReport = mapOf(CaptureReport.UNKNOWN to takesToRecord, CaptureReport.LINKED to 1)

    /** What to do with [queuedBytes] in the pipe after a poll, and what pc-audio said ([report]). */
    fun onPoll(queuedBytes: Int, report: CaptureReport = CaptureReport.UNKNOWN): Step {
        val takes = takesByReport[report]
        taken = if (takes != null && pipe.isReading(queuedBytes)) taken + 1 else 0
        if (taken == 0 || takes == null) return Step.WAIT
        if (taken < takes) return Step.PROBE_AGAIN
        taken = 0
        return Step.RECORD
    }
}

/**
 * What to do with each chunk a microphone pipe's feeder read ([onChunk]), from the pipe's fill and pc-audio's
 * [CaptureReport]. The recording ends at once when pc-audio says nothing is linked to the source, and when the pipe
 * stays full for [MicInFormat.READER_GONE_MS] (nothing reads, or the linked stream paused). A microphone that gives
 * nothing for [STARVED_MS] (a HAL whose reads fail) feeds silence: the Linux app still gets samples, and a source
 * that stops reading still fills the pipe.
 */
class MicFeed(private val pipe: MicPipe, startMs: Long) {
    enum class Step { WRITE, SILENCE, SKIP, STOP }

    private var lastSoundMs = startMs
    private var fullSinceMs = -1L

    /** [count] bytes were read at [nowMs], with [queuedBytes] in the pipe. */
    fun onChunk(nowMs: Long, count: Int, queuedBytes: Int, report: CaptureReport = CaptureReport.UNKNOWN): Step {
        if (report == CaptureReport.UNLINKED) return Step.STOP
        if (count > 0) lastSoundMs = nowMs
        if (pipe.isFull(queuedBytes)) return onFull(nowMs)
        fullSinceMs = -1L
        if (count > 0) return Step.WRITE
        return if (nowMs - lastSoundMs >= STARVED_MS) Step.SILENCE else Step.SKIP
    }

    private fun onFull(nowMs: Long): Step {
        if (fullSinceMs < 0) fullSinceMs = nowMs
        return if (nowMs - fullSinceMs >= MicInFormat.READER_GONE_MS) Step.STOP else Step.SKIP
    }

    companion object {
        /** More than two HAL periods (a VM's is 85 ms): a microphone still warming up is not taken for a broken one. */
        const val STARVED_MS = 200L
    }
}

/**
 * The bridge's "audio" service (BRIDGE.md): x11/pc-audio in each container makes a PipeWire pipe sink for every
 * Android output and a pipe source for every input that Android announces here, and asks for an Android player of
 * its own for each Linux app (when the person turned that on). The pipes are FIFOs the app makes in the audio
 * folder, next to the container's own `<container>.out` and `.in` (which pc-containerd makes and AudioHub serves).
 */
object AudioBridge {
    const val SERVICE = "audio"
    const val DEVICE_ADDED = "audio.device_added"
    const val DEVICE_REMOVED = "audio.device_removed"
    const val SETTINGS = "audio.settings"
    const val APP_OPEN = "audio.app_open"
    const val APP_READY = "audio.app_ready"
    const val APP_REFUSED = "audio.app_refused"
    const val APP_CLOSE = "audio.app_close"
    const val SOURCE = "audio.source"

    /** The audio folder as the containers see it. */
    const val DIR_IN_CONTAINER = "/run/pc-wayland/audio"

    /** Android players a container may hold for its apps at once. */
    const val MAX_APPS = 32

    private const val MAX_TEXT = 128
    private const val APP_NODE_PREFIX = "android-app-"

    /** pc-containerd's default source, on the container's `<container>.in`. */
    private const val MIC_NODE = "android-mic"

    enum class Kind(val word: String, val suffix: String, val nodePrefix: String) {
        SINK("sink", "out", "android-out-"),
        SOURCE("source", "in", "android-in-"),
    }

    /**
     * A Linux app that plays: [app] is pc-audio's key for it, [name] what Android shows. [appId] is a Flatpak's app
     * id (empty outside Flatpak), [icon] the icon name the app gave its stream.
     */
    data class AppStream(val app: String, val name: String, val binary: String, val appId: String = "", val icon: String = "")

    fun fifoName(container: String, kind: Kind, id: Int) = "$container.${kind.suffix}.$id"

    fun appFifoName(container: String, number: Int) = "$container.app.$number"

    fun nodeName(kind: Kind, id: Int) = kind.nodePrefix + id

    /** Whether a Linux app's stream is linked to one of the container's sources, as pc-audio says (`audio.source`). */
    data class SourceReport(val node: String, val isLinked: Boolean)

    /** The members of `audio.source`; null without a node. */
    fun sourceReportOf(message: BridgeMessage): SourceReport? {
        val node = message.string("node")?.takeIf { it.isNotEmpty() } ?: return null
        return SourceReport(node, message.flag("linked"))
    }

    /** The pipe a source reads: android-mic the container's own `<container>.in`, android-in-N a device's. */
    fun sourceFifoName(container: String, node: String): String? {
        if (node == MIC_NODE) return container + MicInFormat.IN_SUFFIX
        val id = node.removePrefix(Kind.SOURCE.nodePrefix).takeIf { node.startsWith(Kind.SOURCE.nodePrefix) && it.isNotEmpty() && it.all(Char::isDigit) }
        return id?.toIntOrNull()?.let { fifoName(container, Kind.SOURCE, it) }
    }

    fun inContainer(fifoName: String) = "$DIR_IN_CONTAINER/$fifoName"

    fun deviceAdded(kind: Kind, id: Int, fifoName: String, description: String, format: PcmFormat) = BridgeMessage(
        DEVICE_ADDED,
        mapOf(
            "kind" to kind.word,
            "id" to id.toLong(),
            "node" to nodeName(kind, id),
            "fifo" to inContainer(fifoName),
            "description" to description,
            "rate" to format.rate.toLong(),
            "channels" to format.channels.toLong(),
            "position" to format.positions.joinToString(","),
        ),
    )

    fun deviceRemoved(kind: Kind, id: Int) =
        BridgeMessage(DEVICE_REMOVED, mapOf("kind" to kind.word, "id" to id.toLong(), "node" to nodeName(kind, id)))

    fun settings(isPerApp: Boolean) = BridgeMessage(SETTINGS, mapOf("per_app" to isPerApp))

    fun appReady(container: String, app: String, number: Int) = BridgeMessage(
        APP_READY,
        mapOf(
            "app" to app,
            "node" to APP_NODE_PREFIX + number,
            "fifo" to inContainer(appFifoName(container, number)),
            "rate" to AudioFormats.PLAYBACK.rate.toLong(),
            "channels" to AudioFormats.PLAYBACK.channels.toLong(),
            "position" to AudioFormats.PLAYBACK.positions.joinToString(","),
        ),
    )

    fun appRefused(app: String) = BridgeMessage(APP_REFUSED, mapOf("app" to app))

    /** The members of `audio.app_open`; null without a key. */
    fun appStreamOf(message: BridgeMessage): AppStream? {
        val app = message.string("app")?.take(MAX_TEXT)?.takeIf { it.isNotEmpty() } ?: return null
        val binary = message.string("binary").orEmpty().take(MAX_TEXT)
        val name = message.string("name").orEmpty().take(MAX_TEXT).ifEmpty { binary.ifEmpty { app } }
        val appId = message.string("app_id").orEmpty().take(MAX_TEXT)
        val icon = message.string("icon").orEmpty().take(MAX_TEXT)
        return AppStream(app, name, binary, appId, icon)
    }
}

/** The launcher entry a Linux app's sound comes from: its name and icon in PcSound's app list. */
object AudioApps {
    /**
     * The entry of [container] that [stream] plays for, launcher entries first: a Flatpak's by its app id only (its
     * binary and icon name are often the distro package's too), any other by its icon name, then by its binary (the
     * desktop file id, StartupWMClass, or the program its Exec runs).
     */
    fun entryOf(entries: List<AppShortcut>, container: String, stream: AudioBridge.AppStream): AppShortcut? {
        val own = entries.filter { it.app.container == container }.sortedBy { it.app.isHidden }
        if (stream.appId.isNotEmpty()) return ofFlatpak(own, stream.appId)
        return AppShortcut.ofIconName(own, stream.icon) ?: ofBinary(own, stream.binary)
    }

    private fun ofFlatpak(entries: List<AppShortcut>, appId: String): AppShortcut? =
        entries.firstOrNull { it.app.flatpak.equals(appId, ignoreCase = true) } ?: AppShortcut.ofAppId(entries, appId)

    private fun ofBinary(entries: List<AppShortcut>, binary: String): AppShortcut? {
        if (binary.isEmpty()) return null
        return AppShortcut.ofAppId(entries, binary) ?: entries.firstOrNull { programOf(it.app) == binary }
    }

    private fun programOf(app: LinuxApp): String = app.execArgs.ifEmpty { app.argv }.firstOrNull().orEmpty().substringAfterLast('/')
}

/** What Linux calls an Android device: its own name and its kind, or the kind alone. */
object AudioNames {
    fun describe(label: String, productName: String?, isFixed: Boolean): String {
        val name = productName?.trim().orEmpty()
        if (isFixed || name.isEmpty() || name == label) return label
        return "$name ($label)"
    }
}

/**
 * A container's microphone choice, as pc-containerd keeps it (`container_options`, its PROTOCOL.md): allow (the
 * default) records, ask asks the person once, deny keeps the container's sources silent.
 */
object MicChoice {
    const val ALLOW = "allow"
    const val ASK = "ask"
    const val DENY = "deny"

    enum class Decision { RECORD, ASK, SILENCE }

    private val DECISIONS = mapOf(ALLOW to Decision.RECORD, ASK to Decision.ASK, DENY to Decision.SILENCE)

    /** A daemon without the option, or a value it never wrote, means its default: allow. */
    fun decisionOf(choice: String?): Decision = DECISIONS[choice] ?: Decision.RECORD
}

/** A Linux app's own Android player: its volume, kept by container and app, on Android's per-app curve. */
object AppVolume {
    const val FULL = 100

    fun keyOf(container: String, app: String) = "$container/$app"

    /** Cubic, as frameworks/base's PcAppVolumeHelper.toGain, so a Linux app's slider feels like an Android app's. */
    fun gainOf(percent: Int): Float {
        val linear = percent.coerceIn(0, FULL) / FULL.toFloat()
        return linear * linear * linear
    }
}

/**
 * An Android output as PcSound and frameworks/base's LastMediaOutput write it, "type,address" (AudioDeviceInfo's
 * type and address): what a Linux app's own output is kept as. An empty address matches any device of the type.
 */
data class OutputKey(val type: Int, val address: String) {
    fun encode() = "$type,$address"

    fun matches(type: Int, address: String) = this.type == type && (this.address.isEmpty() || this.address == address)

    companion object {
        fun parse(value: String): OutputKey? {
            val comma = value.indexOf(',')
            if (comma < 1) return null
            val type = value.substring(0, comma).toIntOrNull() ?: return null
            return OutputKey(type, value.substring(comma + 1))
        }
    }
}
