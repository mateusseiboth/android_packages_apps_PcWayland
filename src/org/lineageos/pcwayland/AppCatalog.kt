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
import org.lineageos.pcwayland.core.CatalogJson
import org.lineageos.pcwayland.core.OpenWith
import org.lineageos.pcwayland.core.ShortcutPlan
import org.lineageos.pcwayland.core.Svg
import java.io.File
import java.io.FileDescriptor
import java.io.FileInputStream

/**
 * The Linux apps as last read from pc-containerd, with their icons: the launcher entries, and the NoDisplay
 * apps that only open files. Kept in the app's files so launching, window icons, "Open with" and uninstalling
 * work without asking the daemon again (CatalogJson).
 */
class AppCatalog(private val context: Context) {
    private val listFile get() = File(context.filesDir, "apps.json")
    private val iconDir get() = File(context.filesDir, "icons").apply { mkdirs() }

    /** Every app that can run, launcher entries and NoDisplay ones. */
    fun entries(): List<AppShortcut> = CatalogJson.read(runCatching { listFile.readText() }.getOrDefault(""))

    /** The apps with a launcher entry. */
    fun shortcuts(): List<AppShortcut> = ShortcutPlan.launcherEntriesOf(entries())

    fun save(entries: List<AppShortcut>) {
        listFile.writeText(CatalogJson.write(entries))
    }

    fun find(shortcutId: String): AppShortcut? = entries().firstOrNull { it.id == shortcutId }

    /** The apps that open files of [mime], best first. */
    fun handlersOf(mime: String): List<AppShortcut> = OpenWith.handlersOf(entries(), mime)

    /** The icon of a shortcut, or of the app a window says it is (xdg_toplevel app_id). */
    fun bitmapFor(shortcutId: String): Bitmap? = BitmapFactory.decodeFile(iconFile(shortcutId).path)

    fun bitmapForAppId(appId: String): Bitmap? = AppShortcut.ofAppId(entries(), appId)?.let { bitmapFor(it.id) }

    /** The Linux app a window of [appId] is, for the launcher: its entry's id, else the app_id itself. */
    fun linuxAppOf(appId: String): String? = AppShortcut.ofAppId(shortcuts(), appId)?.id ?: appId.ifEmpty { null }

    /**
     * Where Android's storage is in the container of the app a window of [appId] is: the container user's home,
     * "/home/<user>", or /mnt/android when the container has its own home.
     */
    fun homeOfAppId(appId: String): String {
        val app = AppShortcut.ofAppId(entries(), appId)?.app
        return OpenWith.storageOf(app?.user.orEmpty().ifEmpty { DEFAULT_USER }, app?.isOwnHome == true)
    }

    /** The container the app a window of [appId] runs in; null for an app the catalog does not know. */
    fun containerOfAppId(appId: String): String? = AppShortcut.ofAppId(entries(), appId)?.app?.container

    /** The stored icon file of a shortcut (PNG), or null when there is none. */
    fun iconFileOf(shortcutId: String): File? = iconFile(shortcutId).takeIf { it.exists() }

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

    companion object {
        private const val SVG_SIZE = 192
        private const val DEFAULT_USER = "user"

        private val DECODERS: Map<String, (ByteArray) -> Bitmap?> = mapOf(
            "png" to { bytes -> BitmapFactory.decodeByteArray(bytes, 0, bytes.size) },
            "svg" to { bytes -> Svg.parse(bytes.decodeToString())?.let { SvgRenderer.render(it, SVG_SIZE) } },
        )

        private val TILE_COLORS = intArrayOf(0xFF5B3E96.toInt(), 0xFFE8743B.toInt(), 0xFF2E7D6B.toInt(), 0xFF3F6FB5.toInt())
    }
}
