package org.lineageos.pcwayland

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.File
import java.io.FileNotFoundException

/**
 * The pictures Linux apps copy: ClipboardSync saves each one in the cache and puts this URI in Android's
 * clip. Read only, and only files that ClipboardSync named.
 */
class ClipProvider : ContentProvider() {
    override fun onCreate() = true

    override fun getType(uri: Uri): String? = fileOf(uri)?.let { "image/png" }

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        val file = fileOf(uri) ?: throw FileNotFoundException(uri.toString())
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun query(uri: Uri, projection: Array<String>?, selection: String?, selectionArgs: Array<String>?, sortOrder: String?): Cursor? {
        val file = fileOf(uri) ?: return null
        val values = mapOf<String, Any>(OpenableColumns.DISPLAY_NAME to file.name, OpenableColumns.SIZE to file.length())
        val columns = projection ?: values.keys.toTypedArray()
        return MatrixCursor(columns).apply { addRow(columns.map { values[it] }) }
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<String>?) = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<String>?) = 0

    private fun fileOf(uri: Uri): File? {
        val name = uri.lastPathSegment?.takeIf { NAME.matches(it) } ?: return null
        return File(File(context!!.cacheDir, DIR), name).takeIf { it.isFile }
    }

    companion object {
        const val DIR = "clips"
        private const val AUTHORITY = "org.lineageos.pcwayland.clip"
        private val NAME = Regex("clip-\\d+\\.png")

        fun uriOf(name: String): Uri = Uri.parse("content://$AUTHORITY/$name")
    }
}
