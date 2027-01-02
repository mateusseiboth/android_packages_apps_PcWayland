package org.lineageos.pcwayland

import android.content.Context
import android.content.res.AssetFileDescriptor
import android.net.Uri
import android.os.Process
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import android.util.Log
import org.lineageos.pcwayland.core.OpenWith
import java.util.UUID

/**
 * Android files for a Linux app (README, "Open with Linux apps"): a file of the user's storage is already in
 * every container, at the same place under /home/<user>; anything else (another volume, an app's own files)
 * is copied into the storage first, under .cache/pc-wayland/open, through Android's storage provider (the
 * compositor runs as the system uid, which has no storage mount of its own). Blocking.
 */
class FileBridge(private val context: Context) {
    private val userId = Process.myUid() / 100_000
    private val storageRoots = listOf("/storage/emulated/$userId", "/data/media/$userId", "/storage/self/primary", "/sdcard")

    /**
     * Where [uri] is inside a container whose user's home is [home]; null when it could not be read. Only a
     * content URI is ever read and copied (the caller checked the sender may read it): a file URI is taken
     * only when it already is in the storage, as the system uid reads files no app may.
     */
    fun containerPathOf(uri: Uri, home: String): String? = open(uri, home)?.containerPath()

    /**
     * As [containerPathOf] in two steps, for a caller whose read grant on [uri] ends soon (an activity's
     * intent grant is revoked when the activity goes): this one reads all it needs from the provider, the
     * returned file's [OpenedFile.containerPath] then makes the copy with no grant. Null when unreadable.
     */
    fun open(uri: Uri, home: String): OpenedFile? =
        storagePathOf(uri)?.let { OpenWith.containerPathOf(it, storageRoots, home) }?.let { path -> OpenedFile { path } }
            ?: uri.takeIf { it.scheme == "content" }?.let(::sourceOf)?.let { source -> OpenedFile { copyIntoStorage(source, home) } }

    /**
     * A new file [name] of [type] in the storage's [folder] (made when missing): its document, and its path
     * inside a container whose user's home is [home]. Null when it could not be made.
     */
    fun createFile(folder: List<String>, type: String, name: String, home: String): Pair<Uri, String>? = runCatching {
        val parent = createFolder(folder) ?: return null
        val document = DocumentsContract.createDocument(context.contentResolver, parent, type, OpenWith.safeNameOf(name)) ?: return null
        document to "$home/${DocumentsContract.getDocumentId(document).substringAfter(':')}"
    }.onFailure { Log.w(TAG, "new file for a Linux app: ${it.message}") }.getOrNull()

    /** As [createFile], for a file that is the same one every time: the one made before goes first. */
    fun replaceFile(folder: List<String>, type: String, name: String, home: String): Pair<Uri, String>? {
        val existing = documentOf((folder + OpenWith.safeNameOf(name)).joinToString("/"))
        runCatching { DocumentsContract.deleteDocument(context.contentResolver, existing) }
        return createFile(folder, type, name, home)
    }

    private fun storagePathOf(uri: Uri): String? = PATH_READERS[uri.scheme]?.invoke(this, uri)

    private fun pathOfContent(uri: Uri): String? {
        if (uri.authority == STORAGE_AUTHORITY) return documentPathOf(uri)
        return runCatching {
            context.contentResolver.query(uri, arrayOf(DATA_COLUMN), null, null, null)?.use { cursor ->
                cursor.takeIf { it.moveToFirst() }?.getString(0)
            }
        }.getOrNull()
    }

    // Android's storage provider names files of the user's storage "primary:<path>".
    private fun documentPathOf(uri: Uri): String? {
        val id = runCatching { DocumentsContract.getDocumentId(uri) }.getOrNull() ?: return null
        if (!id.startsWith("$STORAGE_ROOT:")) return null
        return "${storageRoots.first()}/${id.substringAfter(':')}"
    }

    // The name, the type and an open descriptor: all the copy needs from the sender's provider.
    private fun sourceOf(uri: Uri): CopySource? = runCatching {
        val file = context.contentResolver.openAssetFileDescriptor(uri, "r") ?: return null
        val name = OpenWith.safeNameOf(displayNameOf(uri) ?: uri.lastPathSegment.orEmpty())
        val type = runCatching { context.contentResolver.getType(uri) }.getOrNull() ?: "application/octet-stream"
        CopySource(name, type, file)
    }.onFailure { Log.w(TAG, "open for a Linux app: ${it.message}") }.getOrNull()

    private fun copyIntoStorage(source: CopySource, home: String): String? = runCatching {
        source.file.use { file ->
            removeOldCopies()
            val folder = createFolder(listOf(".cache", "pc-wayland", "open", UUID.randomUUID().toString())) ?: return null
            val target = DocumentsContract.createDocument(context.contentResolver, folder, source.type, source.name) ?: return null
            file.createInputStream().use { input ->
                context.contentResolver.openOutputStream(target)?.use { output -> input.copyTo(output) }
            } ?: return null
            "$home/${DocumentsContract.getDocumentId(target).substringAfter(':')}"
        }
    }.onFailure { Log.w(TAG, "copy for a Linux app: ${it.message}") }.getOrNull()

    private fun displayNameOf(uri: Uri): String? = runCatching {
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
            cursor.takeIf { it.moveToFirst() }?.getString(0)
        }
    }.getOrNull()

    // Each part made when missing; the document of the last one.
    private fun createFolder(parts: List<String>): Uri? {
        var path = ""
        var folder = documentOf(path)
        for (part in parts) {
            val next = if (path.isEmpty()) part else "$path/$part"
            val existing = documentOf(next)
            val hasExisting = runCatching { context.contentResolver.getType(existing) }.getOrNull() != null
            folder = if (hasExisting) existing else DocumentsContract.createDocument(context.contentResolver, folder, DocumentsContract.Document.MIME_TYPE_DIR, part) ?: return null
            path = DocumentsContract.getDocumentId(folder).substringAfter(':')
        }
        return folder
    }

    // Copies are for opening once: those older than a week go.
    private fun removeOldCopies() {
        val children = DocumentsContract.buildChildDocumentsUri(STORAGE_AUTHORITY, "$STORAGE_ROOT:$COPIES")
        val columns = arrayOf(DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_LAST_MODIFIED)
        val oldest = System.currentTimeMillis() - COPY_DAYS * 24 * 3600 * 1000
        val old = runCatching {
            context.contentResolver.query(children, columns, null, null, null)?.use { cursor ->
                generateSequence { cursor.takeIf { it.moveToNext() } }.filter { it.getLong(1) in 1 until oldest }.map { it.getString(0) }.toList()
            }
        }.getOrNull().orEmpty()
        old.forEach { id -> runCatching { DocumentsContract.deleteDocument(context.contentResolver, DocumentsContract.buildDocumentUri(STORAGE_AUTHORITY, id)) } }
    }

    private fun documentOf(path: String): Uri = DocumentsContract.buildDocumentUri(STORAGE_AUTHORITY, "$STORAGE_ROOT:$path")

    /** A file [open] read while the grant lasted; [containerPath] may copy it, so not on the main thread. */
    fun interface OpenedFile {
        fun containerPath(): String?
    }

    private class CopySource(val name: String, val type: String, val file: AssetFileDescriptor)

    private companion object {
        const val TAG = "PcWayland"
        const val STORAGE_AUTHORITY = "com.android.externalstorage.documents"

        /** ExternalStorageProvider's id of the user's own storage (/storage/emulated/<user>). */
        const val STORAGE_ROOT = "primary"
        const val COPIES = ".cache/pc-wayland/open"

        /** MediaStore.MediaColumns.DATA: the file's path, which MediaStore and Files give. */
        const val DATA_COLUMN = "_data"
        const val COPY_DAYS = 7L

        val PATH_READERS: Map<String?, (FileBridge, Uri) -> String?> = mapOf(
            "file" to { _, uri -> uri.path },
            "content" to { bridge, uri -> bridge.pathOfContent(uri) },
        )
    }
}
