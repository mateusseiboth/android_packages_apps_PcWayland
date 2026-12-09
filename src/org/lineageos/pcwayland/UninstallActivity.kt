package org.lineageos.pcwayland

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.widget.Toast
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.LinuxPackage
import org.lineageos.pcwayland.core.LinuxPackages

/**
 * "Uninstall" of a Linux app from Launcher3's menu or App info (README, "Uninstalling"): finds the package,
 * asks for a confirmation naming it, then [Uninstaller] removes it with a notification.
 */
class UninstallActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val entry = intent.getStringExtra(LaunchActivity.EXTRA_SHORTCUT)?.let(AppCatalog(this)::find) ?: return finish()
        if (!LinuxPackages.canUninstall(entry.app)) return finishWith(getString(R.string.uninstall_no_package, entry.label))
        Thread {
            val pkg = Uninstaller.findPackage(entry)
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                if (pkg == null) return@runOnUiThread finishWith(getString(R.string.uninstall_no_package, entry.label))
                confirm(entry, pkg)
            }
        }.start()
    }

    private fun confirm(entry: AppShortcut, pkg: LinuxPackage) {
        AlertDialog.Builder(this)
            .setTitle(getString(R.string.uninstall_title, entry.label))
            .setMessage(getString(R.string.uninstall_message, pkg.name, entry.app.container))
            .setPositiveButton(R.string.uninstall_confirm) { _, _ ->
                Uninstaller.start(this, entry, pkg)
                finish()
            }
            .setNegativeButton(R.string.uninstall_cancel) { _, _ -> finish() }
            .setOnCancelListener { finish() }
            .show()
    }

    private fun finishWith(message: String) {
        Toast.makeText(applicationContext, message, Toast.LENGTH_LONG).show()
        finish()
    }

    companion object {
        fun intentFor(context: Context, shortcutId: String): Intent =
            Intent(context, UninstallActivity::class.java).putExtra(LaunchActivity.EXTRA_SHORTCUT, shortcutId)
    }
}
