package org.lineageos.pcwayland

import android.app.Application
import android.content.Intent
import org.lineageos.pcwayland.core.CaptureReports

/** One process per Android user (HSUM: user 10 and up): one compositor, one socket, its windows. */
class WaylandApp : Application() {
    lateinit var windows: WindowHub
        private set
    lateinit var keyboards: KeyboardLayouts
        private set

    lateinit var clipboard: ClipboardSync
        private set

    /** The displays' popup overlays: Linux menus and tooltips past their window's edges. */
    lateinit var popups: PopupOverlays
        private set

    /** The containers' notifications (a service of the bridge, which CompositorService serves). */
    val notifications by lazy { LinuxNotifications(this) }

    /** The containers' screen readers: Orca's key grabs and TalkBack (another service of the bridge). */
    val a11y by lazy { LinuxA11y(this) }

    /** The containers' media players, as MediaSessions (another service of the bridge). */
    val mpris by lazy { LinuxMpris(this) }

    /** The containers' xdg-desktop-portal backend (another service of the bridge). */
    val portal by lazy { LinuxPortal(this) }

    /** Android's outputs and inputs as the containers' own sinks and sources, and Linux apps' players (another service). */
    val audio by lazy { LinuxAudio(this, CompositorService.audioDir()) }

    /** Whether a Linux app's stream is linked to each microphone pipe's source, as the containers' pc-audio says (LinuxAudio). */
    val captureReports = CaptureReports()

    /** Each container's microphone choice, and the one question for "ask". */
    val micAccess by lazy { MicAccess(this) }

    /** The containers' cameras: Android's cameras for pc-camera's PipeWire nodes (another service of the bridge). */
    val camera by lazy { LinuxCamera(this) }

    override fun onCreate() {
        super.onCreate()
        windows = WindowHub(this)
        keyboards = KeyboardLayouts(this)
        clipboard = ClipboardSync(this) { windows.focusedHome() }
        NativeCompositor.listener = windows
        popups = PopupOverlays(this, windows)
        NativeCompositor.popupListener = popups
        NativeCompositor.trayListener = TrayHub
        InputDevices.watch(this)
        if (CompositorService.isForThisUser()) startService(Intent(this, CompositorService::class.java))
    }

    private var hasKeyboards = false
    private var hasClipboard = false

    /** The compositor is serving (it starts here when it was not yet) and knows the keyboard layout. */
    fun ensureCompositor(): Boolean {
        if (!CompositorService.startCompositor(this)) return false
        if (!hasKeyboards) mainExecutor.execute {
            if (!hasKeyboards) keyboards.start()
            hasKeyboards = true
            if (!hasClipboard) clipboard.start()
            hasClipboard = true
        }
        return true
    }
}
