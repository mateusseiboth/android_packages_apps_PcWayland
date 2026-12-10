package org.lineageos.pcwayland

import android.app.Application
import android.content.Intent

/** One process per Android user (HSUM: user 10 and up): one compositor, one socket, its windows. */
class WaylandApp : Application() {
    lateinit var windows: WindowHub
        private set
    lateinit var keyboards: KeyboardLayouts
        private set

    lateinit var clipboard: ClipboardSync
        private set

    /** The containers' notifications (a service of the bridge, which CompositorService serves). */
    val notifications by lazy { LinuxNotifications(this) }

    /** The containers' screen readers: Orca's key grabs and TalkBack (another service of the bridge). */
    val a11y by lazy { LinuxA11y(this) }

    /** The containers' xdg-desktop-portal backend (another service of the bridge). */
    val portal by lazy { LinuxPortal(this) }

    override fun onCreate() {
        super.onCreate()
        windows = WindowHub(this)
        keyboards = KeyboardLayouts(this)
        clipboard = ClipboardSync(this) { windows.focusedHome() }
        NativeCompositor.listener = windows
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
