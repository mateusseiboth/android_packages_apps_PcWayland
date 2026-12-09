package org.lineageos.pcwayland

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.FileNotFoundException
import java.util.UUID

/**
 * The files Linux apps open with xdg-open, for the Android app that shows them. The compositor runs as the
 * system uid, which UriGrantsManagerService does not let grant URI permissions, so this provider is
 * exported and each file is reached only through a random token made for that one request (the last
 * [MAX_SHARES] are kept). Read only; the bytes come from Android's storage provider.
 */
class OpenProvider : ContentProvider() {
    private data class Share(val document: Uri, val name: String, val type: String)

    override fun onCreate() = true

    override fun getType(uri: Uri): String? = shareOf(uri)?.type

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        val share = shareOf(uri)?.takeIf { mode == READ } ?: throw FileNotFoundException(uri.toString())
        return context!!.contentResolver.openFileDescriptor(share.document, READ)
            ?: throw FileNotFoundException(uri.toString())
    }

    override fun query(uri: Uri, projection: Array<String>?, selection: String?, selectionArgs: Array<String>?, sortOrder: String?): Cursor? {
        val share = shareOf(uri) ?: return null
        val values = mapOf<String, Any?>(OpenableColumns.DISPLAY_NAME to share.name, OpenableColumns.SIZE to null)
        val columns = projection ?: values.keys.toTypedArray()
        return MatrixCursor(columns).apply { addRow(columns.map { values[it] }) }
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<String>?) = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<String>?) = 0

    private fun shareOf(uri: Uri): Share? {
        val token = uri.pathSegments.firstOrNull() ?: return null
        return synchronized(SHARES) { SHARES[token] }
    }

    companion object {
        private const val AUTHORITY = "org.lineageos.pcwayland.open"
        private const val READ = "r"
        private const val MAX_SHARES = 64

        private val SHARES = object : LinkedHashMap<String, Share>() {
            override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, Share>?) = size > MAX_SHARES
        }

        /** A URI any app can read [document] through, as [name] of [type]. */
        fun share(document: Uri, name: String, type: String): Uri {
            val token = UUID.randomUUID().toString()
            synchronized(SHARES) { SHARES[token] = Share(document, name, type) }
            return Uri.Builder().scheme("content").authority(AUTHORITY).appendPath(token).appendPath(name).build()
        }
    }
}
