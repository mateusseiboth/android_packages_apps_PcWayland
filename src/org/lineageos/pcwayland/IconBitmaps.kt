package org.lineageos.pcwayland

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.Log
import org.lineageos.pcwayland.core.Svg
import org.lineageos.pcwayland.core.TrayIcon
import org.lineageos.pcwayland.core.TrayIconFormat

/**
 * Pictures that come from inside a container (tray icons, notification pictures) as small bitmaps:
 * decoded with a cap on their size, whatever they claim, off the main thread.
 */
object IconBitmaps {
    private const val TAG = "PcWayland"
    private const val MAX_DECODE_PX = 512

    private val DECODERS: Map<TrayIconFormat, (TrayIcon, Int) -> Bitmap?> = mapOf(
        TrayIconFormat.Png to { icon: TrayIcon, _: Int -> decodeRaster(icon) },
        TrayIconFormat.Svg to { icon: TrayIcon, px: Int -> Svg.parse(icon.bytes.decodeToString())?.let { SvgRenderer.render(it, px) } },
        TrayIconFormat.Argb32 to { icon: TrayIcon, _: Int -> decodePixels(icon) },
    )

    /** At most [px] on its longer side; null when it cannot be decoded. */
    fun decode(icon: TrayIcon, px: Int): Bitmap? {
        val decode = DECODERS[icon.format] ?: return null
        val bitmap = try {
            decode(icon, px)
        } catch (e: RuntimeException) {
            Log.w(TAG, "icon not decoded: ${e.javaClass.simpleName}")
            null
        } ?: return null
        return scaleDown(bitmap, px)
    }

    // A small PNG can say it is huge: read the size first and sample it down. BitmapFactory also takes
    // JPEG and WebP, which a notification's image may be.
    private fun decodeRaster(icon: TrayIcon): Bitmap? {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(icon.bytes, 0, icon.bytes.size, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
        var sample = 1
        while (maxOf(bounds.outWidth, bounds.outHeight) / sample > MAX_DECODE_PX) sample *= 2
        val options = BitmapFactory.Options().apply { inSampleSize = sample }
        return BitmapFactory.decodeByteArray(icon.bytes, 0, icon.bytes.size, options)
    }

    // StatusNotifierItem's IconPixmap and the notifications' image-data: ARGB32 in network byte order.
    private fun decodePixels(icon: TrayIcon): Bitmap? {
        val count = icon.width * icon.height
        if (count <= 0 || icon.bytes.size != count * 4) return null
        val colors = IntArray(count) { i ->
            val b = i * 4
            (icon.bytes[b].toInt() and 0xff shl 24) or (icon.bytes[b + 1].toInt() and 0xff shl 16) or
                (icon.bytes[b + 2].toInt() and 0xff shl 8) or (icon.bytes[b + 3].toInt() and 0xff)
        }
        return Bitmap.createBitmap(colors, icon.width, icon.height, Bitmap.Config.ARGB_8888)
    }

    private fun scaleDown(bitmap: Bitmap, px: Int): Bitmap {
        val side = maxOf(bitmap.width, bitmap.height)
        if (side <= px) return bitmap
        val scale = px.toFloat() / side
        val width = maxOf(1, (bitmap.width * scale).toInt())
        val height = maxOf(1, (bitmap.height * scale).toInt())
        return Bitmap.createScaledBitmap(bitmap, width, height, true)
    }
}
