package org.lineageos.pcwayland

import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.hardware.display.DisplayManager
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Process
import android.os.UserManager
import android.util.Log
import android.view.Display
import android.view.ViewConfiguration
import android.view.WindowManager

/**
 * Keeps the compositor serving /data/misc/pc-wayland/<user>/wayland-0 while the user is logged in, sends
 * it the keyboard layout and the density, and keeps the launcher's Linux apps up to date.
 */
class CompositorService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val app get() = application as WaylandApp

    override fun onCreate() {
        super.onCreate()
        tryStart()
        syncShortcuts()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int = START_STICKY

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (isServing) NativeCompositor.nativeSetDensity(resources.displayMetrics.density)
    }

    override fun onDestroy() {
        main.removeCallbacksAndMessages(null)
        app.keyboards.stop()
        super.onDestroy()
    }

    // pc-containerd makes the socket folder when this user's system uid connects: connect, then serve.
    private fun tryStart() {
        if (app.ensureCompositor()) return
        Thread {
            DaemonConnection.withClient { it.containers() }
            main.post { if (!app.ensureCompositor()) main.postDelayed(::tryStart, RETRY_MS) }
        }.start()
    }

    private fun syncShortcuts() {
        Thread { ShortcutSync(this).run() }.start()
        main.postDelayed(::syncShortcuts, SYNC_MS)
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val SOCKET_ROOT = "/data/misc/pc-wayland"
        private const val RETRY_MS = 5_000L
        private const val SYNC_MS = 2 * 60_000L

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
                ((display?.refreshRate ?: 60f) * 1000).toInt(), "", REPEAT_RATE,
                ViewConfiguration.getKeyRepeatTimeout(),
            )
            if (error != null) Log.w(TAG, "compositor: $error")
            isServing = error == null
            return isServing
        }

        private const val REPEAT_RATE = 25
    }
}
