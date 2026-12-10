package org.lineageos.pcwayland

import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.hardware.display.DisplayManager
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.os.Process
import android.os.UserManager
import android.provider.Settings
import android.util.Log
import android.view.Display
import android.view.ViewConfiguration
import android.view.WindowManager
import org.lineageos.pcwayland.core.AndroidSettings
import org.lineageos.pcwayland.core.AudioOutFormat
import org.lineageos.pcwayland.core.Bridge
import org.lineageos.pcwayland.core.OpenRequest

/**
 * Keeps the compositor serving /data/misc/pc-wayland/<user>/wayland-0 while the user is logged in, sends
 * it the keyboard layout and the density, plays and records the containers' sound pipes next to it
 * ([AudioHub]), sends Android's settings to the containers ([SettingsSync]), opens in Android
 * what their xdg-open writes into the open FIFO, serves their bridge to Android (BRIDGE.md: notifications and the portal),
 * and keeps the launcher's Linux apps up to date.
 */
class CompositorService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val app get() = application as WaylandApp
    private val shortcutThread = HandlerThread("shortcuts").apply { start() }
    private val shortcutHandler = Handler(shortcutThread.looper)
    private val shortcutSync by lazy { ShortcutSync(this) }
    private val audio by lazy { AudioHub(this, AudioOutFormat.dirPath(SOCKET_ROOT, userId())) }
    private val settingsSync by lazy { SettingsSync(this) }
    private val displays by lazy { DisplaySync(this) }
    private val openRequests by lazy { OpenRequests(this, OpenRequest.fifoPath(SOCKET_ROOT, userId())) }
    private val bridge by lazy { LinuxBridgeService(Bridge.socketPath(SOCKET_ROOT, userId()), userId(), listOf(app.notifications, app.portal, app.a11y)) }

    override fun onCreate() {
        super.onCreate()
        tryStart()
        shortcutHandler.post(::syncShortcuts)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int = START_STICKY

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (isServing) NativeCompositor.nativeSetDensity(resources.displayMetrics.density)
        settingsSync.onConfigurationChanged()
        app.portal.onConfigurationChanged()
    }

    override fun onDestroy() {
        main.removeCallbacksAndMessages(null)
        shortcutHandler.removeCallbacksAndMessages(null)
        shortcutThread.quitSafely()
        audio.stop()
        settingsSync.stop()
        displays.stop()
        openRequests.stop()
        bridge.stop()
        app.keyboards.stop()
        super.onDestroy()
    }

    // pc-containerd makes the socket folder when this user's system uid connects: connect, then serve.
    // The FIFOs and the bridge go in the same folder, once it exists.
    private fun tryStart() {
        if (app.ensureCompositor()) return startFifos()
        Thread {
            DaemonConnection.withClient { it.containers() }
            main.post { if (app.ensureCompositor()) startFifos() else main.postDelayed(::tryStart, RETRY_MS) }
        }.start()
    }

    private fun startFifos() {
        audio.start()
        displays.start()
        settingsSync.start()
        openRequests.start()
        bridge.start()
    }

    // On the shortcut thread: the next look is scheduled after this one ends, so looks never overlap.
    private fun syncShortcuts() {
        shortcutHandler.postDelayed(::syncShortcuts, shortcutSync.poll())
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val SOCKET_ROOT = "/data/misc/pc-wayland"
        private const val RETRY_MS = 5_000L

        @Volatile
        var isServing = false
            private set

        fun userId() = Process.myUid() / 100_000

        /** HSUM's user 0 is the login screen: nobody runs Linux apps there. */
        fun isForThisUser() = !(UserManager.isHeadlessSystemUserMode() && userId() == 0)

        /** Starts serving once; false while the socket folder cannot be used. */
        @Synchronized
        fun startCompositor(context: Context): Boolean {
            if (isServing) return true
            val metrics = context.getSystemService(WindowManager::class.java).maximumWindowMetrics.bounds
            val display = context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)
            val error = NativeCompositor.nativeStart(
                SOCKET_ROOT, userId(), context.resources.displayMetrics.density, metrics.width(), metrics.height(),
                ((display?.refreshRate ?: 60f) * 1000).toInt(), "", readRepeatRate(context),
                Settings.Secure.getInt(context.contentResolver, KEY_REPEAT_TIMEOUT, ViewConfiguration.getKeyRepeatTimeout()),
            )
            if (error != null) Log.w(TAG, "compositor: $error")
            isServing = error == null
            return isServing
        }

        // Android's keyboard repeat (Settings > Keyboard), read when the compositor starts.
        private fun readRepeatRate(context: Context): Int {
            val resolver = context.contentResolver
            return AndroidSettings.keyRepeatRateOf(
                Settings.Secure.getInt(resolver, KEY_REPEAT_ENABLED, 1) != 0,
                Settings.Secure.getInt(resolver, KEY_REPEAT_DELAY, ViewConfiguration.getKeyRepeatDelay()),
            )
        }

        /** Settings.Secure's names (hidden). */
        private const val KEY_REPEAT_ENABLED = "key_repeat_enabled"
        private const val KEY_REPEAT_TIMEOUT = "key_repeat_timeout"
        private const val KEY_REPEAT_DELAY = "key_repeat_delay"
    }
}
