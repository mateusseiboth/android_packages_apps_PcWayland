package org.lineageos.pcwayland

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.DocumentsContract
import android.util.Log
import android.widget.Toast
import org.lineageos.pcwayland.core.OpenTarget

/**
 * Opens what a container's xdg-open asked for in Android: links in the default app of their scheme (the
 * browser for http and https, so a Linux app's sign-in page reaches the browser and its redirect to
 * 127.0.0.1 comes back over the shared network), files of the shared home in the app of their type,
 * folders in Files.
 */
class LinkOpener(private val context: Context) {
    fun open(target: OpenTarget) = when (target) {
        is OpenTarget.Link -> start(Intent(Intent.ACTION_VIEW, Uri.parse(target.uri)), R.string.open_link_failed)
        is OpenTarget.HomeFile -> openHomeFile(target)
    }

    // Android's storage provider names the file; a folder goes to Files as it is, a file through
    // OpenProvider (the system uid may not grant URI permissions).
    private fun openHomeFile(file: OpenTarget.HomeFile) {
        val document = DocumentsContract.buildDocumentUri(STORAGE_AUTHORITY, "$STORAGE_ROOT:${file.path}")
        val type = runCatching { context.contentResolver.getType(document) }.getOrNull()
            ?: return toast(R.string.open_file_missing)
        val uri = document.takeIf { type == DocumentsContract.Document.MIME_TYPE_DIR }
            ?: OpenProvider.share(document, file.path.substringAfterLast('/'), type)
        start(Intent(Intent.ACTION_VIEW).setDataAndType(uri, type), R.string.open_file_failed)
    }

    private fun start(intent: Intent, failure: Int) {
        try {
            context.startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        } catch (e: ActivityNotFoundException) {
            Log.w(TAG, "open: ${e.message}")
            toast(failure)
        }
    }

    private fun toast(message: Int) {
        Toast.makeText(context, message, Toast.LENGTH_LONG).show()
    }

    private companion object {
        const val TAG = "PcWayland"
        const val STORAGE_AUTHORITY = "com.android.externalstorage.documents"

        /** ExternalStorageProvider's id of the user's own storage (/storage/emulated/<user>). */
        const val STORAGE_ROOT = "primary"
    }
}
