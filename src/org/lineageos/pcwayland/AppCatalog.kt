package org.lineageos.pcwayland

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.drawable.Icon
import android.os.ParcelFileDescriptor
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.Json
import org.lineageos.pcwayland.core.LinuxApp
import org.lineageos.pcwayland.core.Svg
import java.io.File
import java.io.FileDescriptor
import java.io.FileInputStream

/**
 * The Linux apps the launcher shows, as last read from pc-containerd, with their icons. Kept in the app's
 * files so launching and window icons work without asking the daemon again.
 */
class AppCatalog(private val context: Context) {
    private val listFile get() = File(context.filesDir, "apps.json")
    private val iconDir get() = File(context.filesDir, "icons").apply { mkdirs() }

    fun shortcuts(): List<AppShortcut> {
        val entries = Json.parseOrNull(runCatching { listFile.readText() }.getOrDefault("")) as? List<*> ?: return emptyList()
        return entries.mapNotNull { (it as? Map<*, *>)?.toShortcut() }
    }

    fun save(shortcuts: List<AppShortcut>) {
        val entries = shortcuts.map {
            mapOf("id" to it.id, "label" to it.label, "container" to it.app.container, "app" to it.app.id, "argv" to it.app.argv)
        }
        listFile.writeText(Json.write(entries))
    }

    fun find(shortcutId: String): AppShortcut? = shortcuts().firstOrNull { it.id == shortcutId }

    /** The icon of a shortcut, or of the app a window says it is (xdg_toplevel app_id). */
    fun bitmapFor(shortcutId: String): Bitmap? = BitmapFactory.decodeFile(iconFile(shortcutId).path)

    fun bitmapForAppId(appId: String): Bitmap? = AppShortcut.ofAppId(shortcuts(), appId)?.let { bitmapFor(it.id) }

    /** The Linux app a window of [appId] is, for the launcher: its entry's id, else the app_id itself. */
    fun linuxAppOf(appId: String): String? = AppShortcut.ofAppId(shortcuts(), appId)?.id ?: appId.ifEmpty { null }

    fun iconFor(shortcut: AppShortcut): Icon =
        bitmapFor(shortcut.id)?.let { Icon.createWithBitmap(it) } ?: Icon.createWithBitmap(letterTile(shortcut.label))

    /** Stores the icon the daemon sent, PNG or SVG (drawn here); XPM keeps the letter tile. */
    fun storeIcon(shortcutId: String, fd: FileDescriptor, format: String) {
        ParcelFileDescriptor.dup(fd).use { pfd ->
            val decode = DECODERS[format] ?: return
            val bitmap = FileInputStream(pfd.fileDescriptor).use { decode(it.readBytes()) } ?: return
            iconFile(shortcutId).outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
        }
    }

    fun hasIcon(shortcutId: String) = iconFile(shortcutId).exists()

    private fun iconFile(shortcutId: String) = File(iconDir, shortcutId.replace('/', '_') + ".png")

    private fun letterTile(label: String): Bitmap {
        val size = 192
        val bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = TILE_COLORS[Math.floorMod(label.hashCode(), TILE_COLORS.size)] }
        canvas.drawCircle(size / 2f, size / 2f, size / 2f, paint)
        paint.color = Color.WHITE
        paint.textSize = size * 0.5f
        paint.textAlign = Paint.Align.CENTER
        val letter = label.trim().take(1).uppercase().ifEmpty { "?" }
        canvas.drawText(letter, size / 2f, size / 2f - (paint.descent() + paint.ascent()) / 2, paint)
        return bitmap
    }

    private fun Map<*, *>.toShortcut(): AppShortcut? {
        val id = this["id"] as? String ?: return null
        val app = LinuxApp(
            this["container"] as? String ?: return null,
            this["app"] as? String ?: return null,
            this["label"] as? String ?: id,
            (this["argv"] as? List<*>)?.filterIsInstance<String>().orEmpty(),
            null,
            false,
        )
        return AppShortcut(id, this["label"] as? String ?: id, app)
    }

    companion object {
        private const val SVG_SIZE = 192

        private val DECODERS: Map<String, (ByteArray) -> Bitmap?> = mapOf(
            "png" to { bytes -> BitmapFactory.decodeByteArray(bytes, 0, bytes.size) },
            "svg" to { bytes -> Svg.parse(bytes.decodeToString())?.let { SvgRenderer.render(it, SVG_SIZE) } },
        )

        private val TILE_COLORS = intArrayOf(0xFF5B3E96.toInt(), 0xFFE8743B.toInt(), 0xFF2E7D6B.toInt(), 0xFF3F6FB5.toInt())
    }
}
