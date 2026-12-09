package org.lineageos.pcwayland

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import java.io.FileNotFoundException

/**
 * The Linux apps that open a file type, for Files' "Open with" (README, "Open with Linux apps"):
 * content://org.lineageos.pcwayland.apps/handlers?type=<mime> lists them best first (id, label, container),
 * content://org.lineageos.pcwayland.apps/icon/<id> is an app's icon (PNG). Files then starts OpenWithActivity
 * with the id. Read only; launchers and the system's apps hold its permission (ACCESS_SHORTCUTS).
 */
class LinuxAppsProvider : ContentProvider() {
    override fun onCreate() = true

    override fun query(uri: Uri, projection: Array<String>?, selection: String?, selectionArgs: Array<String>?, sortOrder: String?): Cursor? {
        if (uri.pathSegments.firstOrNull() != HANDLERS) return null
        val type = uri.getQueryParameter(TYPE) ?: return null
        val cursor = MatrixCursor(COLUMNS)
        AppCatalog(context!!).handlersOf(type).forEach { cursor.addRow(arrayOf(it.id, it.label, it.app.container)) }
        return cursor
    }

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        val segments = uri.pathSegments
        if (mode != READ || segments.size != 2 || segments[0] != ICON) throw FileNotFoundException(uri.toString())
        val file = AppCatalog(context!!).iconFileOf(segments[1]) ?: throw FileNotFoundException(uri.toString())
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun getType(uri: Uri): String? = if (uri.pathSegments.firstOrNull() == ICON) "image/png" else null
    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<String>?) = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<String>?) = 0

    private companion object {
        const val HANDLERS = "handlers"
        const val ICON = "icon"
        const val TYPE = "type"
        const val READ = "r"
        val COLUMNS = arrayOf("id", "label", "container")
    }
}
