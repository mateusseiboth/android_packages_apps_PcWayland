package org.lineageos.pcwayland

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.widget.Toast
import org.lineageos.pcwayland.core.DaemonResult
import org.lineageos.pcwayland.core.Launch

/**
 * What a Linux app's launcher entry opens: asks pc-containerd to run the app and goes away. The app's
 * window then comes back from the compositor as its own WindowActivity.
 */
class LaunchActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val id = intent.getStringExtra(EXTRA_SHORTCUT)
        finish()
        if (id != null) launch(applicationContext, id)
    }

    companion object {
        private const val EXTRA_SHORTCUT = "org.lineageos.pcwayland.extra.SHORTCUT"

        fun intentFor(context: Context, shortcutId: String): Intent =
            Intent(context, LaunchActivity::class.java)
                .setAction(Intent.ACTION_VIEW)
                .putExtra(EXTRA_SHORTCUT, shortcutId)

        /** Runs the app of [shortcutId] (only apps the catalog knows: never an argv from an intent). */
        fun launch(context: Context, shortcutId: String) {
            val shortcut = AppCatalog(context).find(shortcutId) ?: return
            Thread {
                val result = DaemonConnection.withClient { it.exec(shortcut.app.container, shortcut.app.argv, Launch.environment()) }
                if (result is DaemonResult.Ok) return@Thread
                val message = if (result == null) context.getString(R.string.daemon_unreachable)
                else context.getString(R.string.launch_failed, shortcut.label)
                context.mainExecutor.execute { Toast.makeText(context, message, Toast.LENGTH_LONG).show() }
            }.start()
        }
    }
}
