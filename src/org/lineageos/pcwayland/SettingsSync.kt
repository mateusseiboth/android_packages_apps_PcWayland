package org.lineageos.pcwayland

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.database.ContentObserver
import android.os.Handler
import android.os.HandlerThread
import android.provider.Settings
import org.lineageos.pcwayland.core.AndroidSettings
import org.lineageos.pcwayland.core.DaemonResult
import java.util.TimeZone

/**
 * Sends Android's settings to pc-containerd ([AndroidSettings], its `settings` request) at start and when one
 * changes: the configuration (language, dark mode, and the accent, which a theme overlay changes), the time
 * zone broadcast and the pointer scale. The daemon applies them to the running containers and keeps them for
 * the ones that start later. Runs on a thread of its own; a send that cannot reach the daemon is tried again.
 */
class SettingsSync(private val context: Context) {
    private val thread = HandlerThread("settings").apply { start() }
    private val handler = Handler(thread.looper)
    private var lastSent: AndroidSettings? = null

    private val timeZoneReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, intent: Intent) = post()
    }

    private val pointerObserver = object : ContentObserver(handler) {
        override fun onChange(selfChange: Boolean) = send()
    }

    fun start() {
        context.registerReceiver(
            timeZoneReceiver, IntentFilter(Intent.ACTION_TIMEZONE_CHANGED), null, handler, Context.RECEIVER_NOT_EXPORTED,
        )
        context.contentResolver.registerContentObserver(Settings.System.getUriFor(POINTER_SCALE), false, pointerObserver)
        post()
    }

    /** The language, dark mode or the accent may have changed. */
    fun onConfigurationChanged() = post()

    fun stop() {
        runCatching { context.unregisterReceiver(timeZoneReceiver) }
        context.contentResolver.unregisterContentObserver(pointerObserver)
        handler.removeCallbacksAndMessages(null)
        thread.quitSafely()
    }

    private fun post() {
        handler.post(::send)
    }

    private fun send() {
        val settings = read()
        if (settings == lastSent) return
        handler.removeCallbacksAndMessages(null)
        val result = DaemonConnection.withClient { it.settings(settings) }
        if (result is DaemonResult.Ok) {
            lastSent = settings
            return
        }
        handler.postDelayed(::send, RETRY_MS)
    }

    private fun read(): AndroidSettings {
        val config = context.resources.configuration
        val scale = Settings.System.getFloat(context.contentResolver, POINTER_SCALE, 1f)
        return AndroidSettings(
            AndroidSettings.localeOf(config.locales[0].toLanguageTag()),
            readTimeZone(),
            config.isNightModeActive,
            AndroidSettings.hexOf(context.getColor(android.R.color.system_accent1_500)),
            AndroidSettings.cursorSizeOf(scale),
        )
    }

    // The process keeps the zone it started with until the framework resets it, which may come after the
    // broadcast reaches this receiver: read it again.
    private fun readTimeZone(): String {
        TimeZone.setDefault(null)
        return TimeZone.getDefault().id
    }

    companion object {
        private const val RETRY_MS = 10_000L

        /** Settings.System.POINTER_SCALE (hidden): a float, 1 by default. */
        private const val POINTER_SCALE = "pointer_scale"
    }
}
