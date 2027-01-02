package org.lineageos.pcwayland

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import android.widget.Toast
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.OpenWith

/**
 * "Open with" a Linux app (README, "Open with Linux apps"). Android's chooser lists it through the
 * OpenWith<Type> aliases, one per major type, which ShortcutSync turns on while some Linux app opens that
 * type; Files names the Linux app itself (EXTRA_SHORTCUT, from LinuxAppsProvider). With several apps for
 * the type, a list asks which one. The file reaches the app's Exec field codes as a path of its container.
 */
class OpenWithActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val uri = intent.data ?: return finish()
        if (!isAllowed(this, uri)) return finishWith(R.string.open_with_denied)
        val catalog = AppCatalog(this)
        val type = intent.type ?: runCatching { contentResolver.getType(uri) }.getOrNull() ?: DEFAULT_TYPE
        val chosen = intent.getStringExtra(LaunchActivity.EXTRA_SHORTCUT)?.let(catalog::find)
        val handlers = chosen?.let(::listOf) ?: catalog.handlersOf(type)
        if (handlers.isEmpty()) return finishWith(R.string.open_with_none)
        if (handlers.size == 1) return open(handlers.single(), uri)
        AlertDialog.Builder(this)
            .setTitle(R.string.open_with_title)
            .setItems(handlers.map { it.label }.toTypedArray()) { _, which -> open(handlers[which], uri) }
            .setOnCancelListener { finish() }
            .show()
    }

    // The sender's read grant belongs to this activity and is revoked once it is gone (ActivityRecord's URI
    // permission owner), so the file is opened first and the activity finishes only then (#817): a copy made
    // after finishing found the grant revoked, and every file outside the storage (another volume) failed.
    private fun open(entry: AppShortcut, uri: Uri) {
        val context = applicationContext
        val displayId = display.displayId
        Thread {
            val home = OpenWith.storageOf(entry.app.user.ifEmpty { DEFAULT_USER }, entry.app.isOwnHome)
            val file = FileBridge(context).open(uri, home)
            mainExecutor.execute { finish() }
            val path = file?.containerPath() ?: return@Thread toast(context, R.string.open_with_unreadable)
            LaunchActivity.launch(context, entry.id, null, listOf(path), displayId)
        }.start()
    }

    private fun finishWith(message: Int) {
        toast(applicationContext, message)
        finish()
    }

    companion object {
        private const val DEFAULT_TYPE = "application/octet-stream"

        /** The container's account when `list` did not name it (pc-containerd's default). */
        private const val DEFAULT_USER = "user"

        // The sender must be able to read the file itself: this app (the system uid) can open any provider, and
        // a copy lands in the shared storage, where other apps could read it.
        fun isAllowed(activity: Activity, uri: Uri): Boolean = when (uri.scheme) {
            "content" -> runCatching {
                activity.initialCaller.checkContentUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION) == PackageManager.PERMISSION_GRANTED
            }.getOrDefault(false)
            "file" -> true // only taken when already in the shared storage (FileBridge)
            else -> false
        }

        /** The alias of a major type (text -> OpenWithText) in the manifest. */
        fun aliasOf(major: String) = "org.lineageos.pcwayland.OpenWith" + major.replaceFirstChar { it.uppercase() }

        private fun toast(context: Context, message: Int) {
            context.mainExecutor.execute { Toast.makeText(context, message, Toast.LENGTH_LONG).show() }
        }
    }
}
