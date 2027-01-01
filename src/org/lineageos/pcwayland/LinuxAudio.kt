package org.lineageos.pcwayland

import android.content.Context
import android.database.ContentObserver
import android.media.AudioDeviceCallback
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.os.Handler
import android.os.HandlerThread
import android.provider.Settings
import android.system.Os
import android.util.Log
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.AppVolume
import org.lineageos.pcwayland.core.AudioApps
import org.lineageos.pcwayland.core.AudioBridge
import org.lineageos.pcwayland.core.AudioFormats
import org.lineageos.pcwayland.core.AudioNames
import org.lineageos.pcwayland.core.AudioOutFormat
import org.lineageos.pcwayland.core.BridgeMessage
import org.lineageos.pcwayland.core.OutputKey
import org.lineageos.pcwayland.core.PcmFormat
import java.io.File
import java.io.FileDescriptor

/**
 * A Linux app's own Android player, or a container's default sink's ([key] is then the container's name), as
 * [LinuxAudioProvider] lists it. [shortcut] is the app's launcher entry (its icon is LinuxAppsProvider's), empty when
 * none matched.
 */
data class LinuxPlayer(
    val key: String,
    val container: String,
    val name: String,
    val binary: String,
    val playerId: Int,
    val volume: Int,
    val output: String,
    val shortcut: String = "",
)

/**
 * The bridge's "audio" service (BRIDGE.md; x11/pc-audio in the containers). Every Android output and input
 * (speakers, headphones, each display, USB, Bluetooth) is offered to each container as a pipe of its own,
 * `<container>.out.<id>` or `<container>.in.<id>` in the audio folder ([dir]), which pc-audio turns into a PipeWire
 * sink or source named after the device. Each pipe plays on its own AudioTrack (or records on its own AudioRecord)
 * routed to that device, only while the Linux side writes or reads. The container's default "Android" sink and
 * source ([AudioHub]) keep following the system's output and microphone.
 *
 * With [PER_APP_KEY] on, pc-audio also asks for one pipe per Linux app (`<container>.app.<n>`): each app then plays
 * on an Android player of its own, whose volume and output the person sets in PcSound ([LinuxAudioProvider]), named
 * after its launcher entry (a Flatpak's by its app id). The default sink's player of each container ([hubControlOf])
 * is listed too, as one row for the sound that has no player of its own: all of it while per-app players are off.
 */
class LinuxAudio(private val context: Context, private val dir: String) : BridgeHandler {
    override val service = AudioBridge.SERVICE

    /** An Android device offered to the containers. */
    private class Endpoint(val kind: AudioBridge.Kind, val info: AudioDeviceInfo, val description: String, val format: PcmFormat)

    /** What Linux calls a kind of device ([res]); a fixed one never shows the device's own name. */
    private class Label(val res: Int, val isFixed: Boolean = false)

    private class AppPlayer(
        val container: String,
        val stream: AudioBridge.AppStream,
        val number: Int,
        val path: String,
        val control: PlayerControl,
        val out: AudioOut,
        val entry: AppShortcut?,
    )

    private val audioManager = context.getSystemService(AudioManager::class.java)
    private val handler = Handler(HandlerThread("linux-audio").apply { start() }.looper)
    private val prefs by lazy { context.createDeviceProtectedStorageContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE) }
    private val peers = HashMap<String, BridgePeer>()
    private val endpoints = HashMap<Int, Endpoint>()
    private val pipes = HashMap<String, () -> Unit>()
    private val apps = HashMap<String, AppPlayer>()
    private val hubs = HashMap<String, PlayerControl>()
    private var nextAppNumber = 1
    private var isWatching = false

    private val messages: Map<String, (BridgePeer, BridgeMessage) -> Unit> = mapOf(
        AudioBridge.APP_OPEN to ::openApp,
        AudioBridge.APP_CLOSE to ::closeAppOf,
        AudioBridge.SOURCE to ::reportSource,
    )

    private val captureReports get() = (context.applicationContext as WaylandApp).captureReports

    // What runs a device's pipe, by its kind.
    private val runners: Map<AudioBridge.Kind, (String, String, Endpoint) -> () -> Unit> = mapOf(
        AudioBridge.Kind.SINK to { _, path, endpoint -> AudioOut(path, endpoint.format, PlayerControl(endpoint.info)).also { it.start() }::stop },
        AudioBridge.Kind.SOURCE to { container, path, endpoint ->
            MicIn(context, path, container, endpoint.format, endpoint.info).also { it.start() }::stop
        },
    )

    private val kinds = mapOf(true to AudioBridge.Kind.SINK, false to AudioBridge.Kind.SOURCE)
    private val formats: Map<AudioBridge.Kind, (AudioDeviceInfo) -> PcmFormat> = mapOf(
        AudioBridge.Kind.SINK to { AudioFormats.forOutput(it.sampleRates, it.channelCounts) },
        AudioBridge.Kind.SOURCE to { AudioFormats.forInput(it.sampleRates, it.channelCounts) },
    )

    private val callback = object : AudioDeviceCallback() {
        override fun onAudioDevicesAdded(addedDevices: Array<out AudioDeviceInfo>) = onAdded(addedDevices.toList())

        override fun onAudioDevicesRemoved(removedDevices: Array<out AudioDeviceInfo>) = onRemoved(removedDevices.toList())
    }

    private val perAppObserver = object : ContentObserver(handler) {
        override fun onChange(selfChange: Boolean) = onPerAppChanged()
    }

    // The old peer of the container is stale: what it held goes, and the new one gets every device.
    @Synchronized
    override fun onHello(peer: BridgePeer) {
        val container = peer.container
        clearContainer(container)
        forgetReports(container)
        removeStaleFifos(container)
        peers[container] = peer
        watch()
        peer.send(AudioBridge.settings(isPerApp()))
        endpoints.values.forEach { offer(container, it) }
    }

    override fun onMessage(peer: BridgePeer, message: BridgeMessage, fds: List<FileDescriptor>) {
        val handle = messages[message.type]
        if (handle == null) {
            Log.w(TAG, "audio: $peer: ${message.type} refused")
            return
        }
        handle(peer, message)
    }

    @Synchronized
    override fun onDisconnected(peer: BridgePeer) {
        if (!peers.remove(peer.container, peer)) return
        clearContainer(peer.container)
        forgetReports(peer.container)
    }

    /** The service stopped: nothing is watched until the next hello (the bridge disconnects every peer itself). */
    @Synchronized
    fun stop() {
        if (!isWatching) return
        isWatching = false
        audioManager.unregisterAudioDeviceCallback(callback)
        context.contentResolver.unregisterContentObserver(perAppObserver)
        endpoints.clear()
    }

    /** The Linux apps that have a player of their own now, and each container's default sink ([LinuxAudioProvider]). */
    @Synchronized
    fun players(): List<LinuxPlayer> {
        val own = apps.map { (key, app) ->
            val name = app.entry?.app?.name?.ifEmpty { null } ?: app.stream.name
            LinuxPlayer(key, app.container, name, app.stream.binary, app.control.playerId, volumeOf(key), savedOutputOf(key), app.entry?.id.orEmpty())
        }
        val label = context.applicationInfo.loadLabel(context.packageManager).toString()
        val shared = hubs.map { (container, control) ->
            LinuxPlayer(container, container, label, "", control.playerId, volumeOf(container), savedOutputOf(container))
        }
        return own + shared
    }

    /**
     * The control of [container]'s default sink's player (its `<container>.out`, which [AudioHub] plays): its volume
     * and output are kept by the container's name, apart from its apps' (`<container>/<app>`).
     */
    @Synchronized
    fun hubControlOf(container: String): PlayerControl = hubs.getOrPut(container) {
        PlayerControl(outputOf(container), AppVolume.gainOf(volumeOf(container)), ::notifyPlayers)
    }

    /** [container]'s default sink stopped playing for good (its pipe went). */
    @Synchronized
    fun dropHub(container: String) {
        if (hubs.remove(container) != null) notifyPlayers()
    }

    /** A Linux app's volume, 0 to 100, kept by container and app ([AppVolume.keyOf]), or a container's default sink's. */
    @Synchronized
    fun saveVolume(key: String, percent: Int) {
        if (key.isEmpty()) return
        val level = percent.coerceIn(0, AppVolume.FULL)
        prefs.edit().putInt(VOLUME_PREFIX + key, level).apply()
        controlOf(key)?.gain = AppVolume.gainOf(level)
    }

    /** A Linux app's own output ("type,address", [OutputKey]), or empty to follow the system's. */
    @Synchronized
    fun saveOutput(key: String, output: String) {
        if (key.isEmpty()) return
        prefs.edit().putString(OUTPUT_PREFIX + key, OutputKey.parse(output)?.encode().orEmpty()).apply()
        controlOf(key)?.device = outputOf(key)
    }

    private fun controlOf(key: String): PlayerControl? = apps[key]?.control ?: hubs[key]

    private fun watch() {
        if (isWatching) return
        isWatching = true
        // Answers at once with every device there is (onAudioDevicesAdded), on the audio thread.
        audioManager.registerAudioDeviceCallback(callback, handler)
        context.contentResolver.registerContentObserver(Settings.Secure.getUriFor(PER_APP_KEY), false, perAppObserver)
    }

    @Synchronized
    private fun onAdded(devices: List<AudioDeviceInfo>) {
        devices.filter { it.id !in endpoints }.mapNotNull(::endpointOf).forEach { endpoint ->
            endpoints[endpoint.info.id] = endpoint
            peers.keys.forEach { offer(it, endpoint) }
        }
        refreshAppOutputs()
    }

    @Synchronized
    private fun onRemoved(devices: List<AudioDeviceInfo>) {
        devices.mapNotNull { endpoints.remove(it.id) }.forEach { endpoint -> peers.keys.forEach { withdraw(it, endpoint) } }
        refreshAppOutputs()
    }

    private fun endpointOf(info: AudioDeviceInfo): Endpoint? {
        val kind = kinds.getValue(info.isSink)
        val label = LABELS.getValue(kind)[info.type] ?: return null
        val description = AudioNames.describe(context.getString(label.res), info.productName?.toString(), label.isFixed)
        return Endpoint(kind, info, description, formats.getValue(kind)(info))
    }

    // The FIFO first, so pc-audio's pipe module finds it when it is told the name.
    private fun offer(container: String, endpoint: Endpoint) {
        val peer = peers[container] ?: return
        val name = AudioBridge.fifoName(container, endpoint.kind, endpoint.info.id)
        val path = "$dir/$name"
        if (path in pipes || !makeFifo(path)) return
        pipes[path] = runners.getValue(endpoint.kind)(container, path, endpoint)
        peer.send(AudioBridge.deviceAdded(endpoint.kind, endpoint.info.id, name, endpoint.description, endpoint.format))
    }

    private fun withdraw(container: String, endpoint: Endpoint) {
        val path = "$dir/${AudioBridge.fifoName(container, endpoint.kind, endpoint.info.id)}"
        pipes.remove(path)?.invoke() ?: return
        removeFifo(path)
        peers[container]?.send(AudioBridge.deviceRemoved(endpoint.kind, endpoint.info.id))
    }

    @Synchronized
    private fun openApp(peer: BridgePeer, message: BridgeMessage) {
        val stream = AudioBridge.appStreamOf(message) ?: return
        val container = peer.container
        if (peers[container] !== peer) return
        val key = AppVolume.keyOf(container, stream.app)
        apps[key]?.let { return peer.send(AudioBridge.appReady(container, stream.app, it.number)) }
        val held = apps.values.count { it.container == container }
        if (!isPerApp() || held >= AudioBridge.MAX_APPS) return peer.send(AudioBridge.appRefused(stream.app))
        val number = nextAppNumber++
        val path = "$dir/${AudioBridge.appFifoName(container, number)}"
        if (!makeFifo(path)) return peer.send(AudioBridge.appRefused(stream.app))
        val control = PlayerControl(outputOf(key), AppVolume.gainOf(volumeOf(key)), ::notifyPlayers)
        val out = AudioOut(path, AudioFormats.PLAYBACK, control).also { it.start() }
        val entry = AudioApps.entryOf(AppCatalog(context).entries(), container, stream)
        apps[key] = AppPlayer(container, stream, number, path, control, out, entry)
        peer.send(AudioBridge.appReady(container, stream.app, number))
        notifyPlayers()
    }

    @Synchronized
    private fun closeAppOf(peer: BridgePeer, message: BridgeMessage) {
        val key = AppVolume.keyOf(peer.container, message.string("app") ?: return)
        apps[key]?.takeIf { peers[peer.container] === peer }?.let(::closeApp)
    }

    // pc-audio's word on a source: its microphone pipe (MicIn) records only while a Linux app's stream is linked.
    @Synchronized
    private fun reportSource(peer: BridgePeer, message: BridgeMessage) {
        if (peers[peer.container] !== peer) return
        val report = AudioBridge.sourceReportOf(message) ?: return
        val name = AudioBridge.sourceFifoName(peer.container, report.node) ?: return
        captureReports.set("$dir/$name", report.isLinked)
    }

    // Without pc-audio the container's microphone pipes go back to guessing from their reads.
    private fun forgetReports(container: String) = captureReports.forget("$dir/$container.")

    private fun closeApp(app: AppPlayer) {
        apps.remove(AppVolume.keyOf(app.container, app.stream.app))
        app.out.stop()
        removeFifo(app.path)
        notifyPlayers()
    }

    // Everything of the container but its own .out and .in, which pc-containerd keeps and AudioHub serves.
    private fun clearContainer(container: String) {
        val prefix = "$dir/$container."
        pipes.keys.filter { it.startsWith(prefix) }.forEach { path ->
            pipes.remove(path)?.invoke()
            removeFifo(path)
        }
        apps.values.filter { it.container == container }.forEach(::closeApp)
    }

    // Pipes an earlier process left (it was killed before it removed them).
    private fun removeStaleFifos(container: String) {
        val prefix = "$container."
        File(dir).list().orEmpty()
            .filter { it.startsWith(prefix) && it.removePrefix(prefix).contains('.') }
            .forEach { removeFifo("$dir/$it") }
    }

    @Synchronized
    private fun onPerAppChanged() {
        val isOn = isPerApp()
        peers.values.forEach { it.send(AudioBridge.settings(isOn)) }
        if (isOn) return
        apps.values.toList().forEach(::closeApp)
    }

    // A Linux app's output comes and goes with its device: without it the app follows the system's output.
    private fun refreshAppOutputs() {
        val controls = apps.mapValues { it.value.control } + hubs
        controls.forEach { (key, control) ->
            val device = outputOf(key)
            if (device?.id != control.device?.id) control.device = device
        }
    }

    private fun outputOf(key: String): AudioDeviceInfo? {
        val output = OutputKey.parse(savedOutputOf(key)) ?: return null
        return endpoints.values.firstOrNull { it.kind == AudioBridge.Kind.SINK && output.matches(it.info.type, it.info.address) }?.info
    }

    private fun savedOutputOf(key: String) = prefs.getString(OUTPUT_PREFIX + key, "").orEmpty()

    private fun volumeOf(key: String) = prefs.getInt(VOLUME_PREFIX + key, AppVolume.FULL)

    private fun isPerApp() = Settings.Secure.getInt(context.contentResolver, PER_APP_KEY, 1) != 0

    private fun notifyPlayers() = context.contentResolver.notifyChange(LinuxAudioProvider.PLAYERS_URI, null)

    private fun makeFifo(path: String): Boolean =
        runCatching { Fifos.make(path, AudioOutFormat.FIFO_MODE) }.onFailure { Log.w(TAG, "audio: $path: ${it.message}") }.isSuccess

    private fun removeFifo(path: String) {
        runCatching { Os.remove(path) }
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val PREFS = "linux-audio"
        private const val VOLUME_PREFIX = "volume:"
        private const val OUTPUT_PREFIX = "output:"

        /** Settings.Secure, 0 (default) or 1: each Linux app plays on an Android player of its own. */
        const val PER_APP_KEY = "pc_linux_audio_per_app"

        // The devices offered, by kind and AudioDeviceInfo type; the others (earpiece, telephony, buses, submixes,
        // echo reference, tuners) are not sound a Linux app plays or records. A Bluetooth headset's call link is
        // offered as a microphone only: its music link is the output.
        private val LABELS: Map<AudioBridge.Kind, Map<Int, Label>> = mapOf(
            AudioBridge.Kind.SINK to mapOf(
                AudioDeviceInfo.TYPE_BUILTIN_SPEAKER to Label(R.string.audio_speakers, isFixed = true),
                AudioDeviceInfo.TYPE_WIRED_HEADSET to Label(R.string.audio_headphones, isFixed = true),
                AudioDeviceInfo.TYPE_WIRED_HEADPHONES to Label(R.string.audio_headphones, isFixed = true),
                AudioDeviceInfo.TYPE_LINE_ANALOG to Label(R.string.audio_line_out, isFixed = true),
                AudioDeviceInfo.TYPE_LINE_DIGITAL to Label(R.string.audio_line_out, isFixed = true),
                AudioDeviceInfo.TYPE_AUX_LINE to Label(R.string.audio_line_out, isFixed = true),
                AudioDeviceInfo.TYPE_HDMI to Label(R.string.audio_display),
                AudioDeviceInfo.TYPE_HDMI_ARC to Label(R.string.audio_display),
                AudioDeviceInfo.TYPE_HDMI_EARC to Label(R.string.audio_display),
                AudioDeviceInfo.TYPE_USB_DEVICE to Label(R.string.audio_usb),
                AudioDeviceInfo.TYPE_USB_HEADSET to Label(R.string.audio_usb),
                AudioDeviceInfo.TYPE_USB_ACCESSORY to Label(R.string.audio_usb),
                AudioDeviceInfo.TYPE_DOCK to Label(R.string.audio_dock),
                AudioDeviceInfo.TYPE_DOCK_ANALOG to Label(R.string.audio_dock),
                AudioDeviceInfo.TYPE_BLUETOOTH_A2DP to Label(R.string.audio_bluetooth),
                AudioDeviceInfo.TYPE_BLE_HEADSET to Label(R.string.audio_bluetooth),
                AudioDeviceInfo.TYPE_BLE_SPEAKER to Label(R.string.audio_bluetooth),
                AudioDeviceInfo.TYPE_HEARING_AID to Label(R.string.audio_bluetooth),
            ),
            AudioBridge.Kind.SOURCE to mapOf(
                AudioDeviceInfo.TYPE_BUILTIN_MIC to Label(R.string.audio_builtin_mic, isFixed = true),
                AudioDeviceInfo.TYPE_WIRED_HEADSET to Label(R.string.audio_headset_mic, isFixed = true),
                AudioDeviceInfo.TYPE_LINE_ANALOG to Label(R.string.audio_line_in, isFixed = true),
                AudioDeviceInfo.TYPE_LINE_DIGITAL to Label(R.string.audio_line_in, isFixed = true),
                AudioDeviceInfo.TYPE_AUX_LINE to Label(R.string.audio_line_in, isFixed = true),
                AudioDeviceInfo.TYPE_USB_DEVICE to Label(R.string.audio_usb_mic),
                AudioDeviceInfo.TYPE_USB_HEADSET to Label(R.string.audio_usb_mic),
                AudioDeviceInfo.TYPE_USB_ACCESSORY to Label(R.string.audio_usb_mic),
                AudioDeviceInfo.TYPE_BLUETOOTH_SCO to Label(R.string.audio_bluetooth),
                AudioDeviceInfo.TYPE_BLE_HEADSET to Label(R.string.audio_bluetooth),
                AudioDeviceInfo.TYPE_HDMI to Label(R.string.audio_hdmi_in),
                AudioDeviceInfo.TYPE_HDMI_ARC to Label(R.string.audio_hdmi_in),
                AudioDeviceInfo.TYPE_HDMI_EARC to Label(R.string.audio_hdmi_in),
            ),
        )
    }
}
