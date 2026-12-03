package org.lineageos.pcwayland

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import android.os.Handler
import android.os.HandlerThread
import android.os.PersistableBundle
import android.util.Log
import org.lineageos.pcwayland.NativeCompositor.ClipKind
import java.io.ByteArrayOutputStream
import java.io.File

/**
 * Android's clipboard and the Linux apps' selection (wl_data_device) as one: the primary clip goes to the
 * compositor when it changes, and what a Linux app copies becomes the primary clip.
 *
 * Reading the clip while an Android app has the focus needs READ_CLIPBOARD_IN_BACKGROUND (this app is
 * privileged and platform signed). A clip set here carries [FROM_LINUX] in its description, so the change
 * listener does not send it back.
 */
class ClipboardSync(private val context: Context) :
    ClipboardManager.OnPrimaryClipChangedListener, NativeCompositor.ClipboardListener {
    private val manager = context.getSystemService(ClipboardManager::class.java)
    private val worker = HandlerThread("clipboard").apply { start() }
    private val workerHandler = Handler(worker.looper)
    private var lastTimestamp = 0L

    /** Main thread. */
    fun start() {
        manager.addPrimaryClipChangedListener(this)
        NativeCompositor.clipboardListener = this
        sync()
    }

    override fun onPrimaryClipChanged() = sync()

    /** Sends the primary clip to the compositor unless it is the one that was already sent or came from Linux. */
    fun sync() {
        val clip = runCatching { manager.primaryClip }.getOrNull() ?: return
        val description = clip.description
        val timestamp = description.timestamp
        if (timestamp != 0L && timestamp == lastTimestamp) return
        lastTimestamp = timestamp
        if (description.extras?.getBoolean(FROM_LINUX) == true) return
        val item = clip.itemCount.takeIf { it > 0 }?.let { clip.getItemAt(0) } ?: return
        item.text?.let { return NativeCompositor.setClip(ClipKind.Text, it.toString().toByteArray()) }
        val uri = item.uri ?: return
        val isImage = description.hasMimeType(IMAGE_MIMES)
        if (isImage) workerHandler.post { readImage(uri)?.let { NativeCompositor.setClip(ClipKind.Image, it) } }
    }

    private fun readImage(uri: Uri): ByteArray? = runCatching {
        val bytes = context.contentResolver.openInputStream(uri)?.use { it.readNBytes(MAX_IMAGE_BYTES + 1) }
        when {
            bytes == null || bytes.size > MAX_IMAGE_BYTES -> null
            bytes.startsWith(PNG_MAGIC) -> bytes
            else -> toPng(bytes)
        }
    }.onFailure { Log.w(TAG, "clipboard: cannot read $uri", it) }.getOrNull()

    private fun toPng(encoded: ByteArray): ByteArray? {
        val bitmap = BitmapFactory.decodeByteArray(encoded, 0, encoded.size) ?: return null
        val out = ByteArrayOutputStream()
        bitmap.compress(Bitmap.CompressFormat.PNG, 100, out)
        bitmap.recycle()
        return out.toByteArray()
    }

    override fun onClipboard(kind: ClipKind, data: ByteArray) {
        val builders = mapOf(ClipKind.Text to ::textClip, ClipKind.Image to ::imageClip)
        val clip = builders.getValue(kind)(data) ?: return
        clip.description.extras = PersistableBundle().apply { putBoolean(FROM_LINUX, true) }
        manager.setPrimaryClip(clip)
    }

    private fun textClip(data: ByteArray) = ClipData.newPlainText(LABEL, data.decodeToString())

    // The picture goes to a file that ClipProvider serves; the clipboard grants its reader the URI.
    private fun imageClip(data: ByteArray): ClipData? {
        val dir = File(context.cacheDir, ClipProvider.DIR).apply { mkdirs() }
        val file = File(dir, "clip-${System.nanoTime()}.png")
        return runCatching {
            file.writeBytes(data)
            dir.listFiles()?.filter { it != file }?.forEach { it.delete() }
            ClipData.newUri(context.contentResolver, LABEL, ClipProvider.uriOf(file.name))
        }.onFailure { Log.w(TAG, "clipboard: cannot save the picture", it) }.getOrNull()
    }

    private fun ByteArray.startsWith(prefix: ByteArray) = size >= prefix.size && prefix.indices.all { this[it] == prefix[it] }

    companion object {
        private const val TAG = "PcWayland"
        private const val LABEL = "Linux app"
        private const val FROM_LINUX = "org.lineageos.pcwayland.FROM_LINUX"
        private const val MAX_IMAGE_BYTES = 16 * 1024 * 1024
        private const val IMAGE_MIMES = "image/*"
        private val PNG_MAGIC = byteArrayOf(0x89.toByte(), 0x50, 0x4e, 0x47)
    }
}
