package org.lineageos.pcwayland.core

import kotlin.math.roundToInt

/**
 * The icon a Linux app drew for its drag (the surface of wl_data_device.start_drag): [pixels] are the buffer
 * (ARGB, [width] x [height]), shown at [surfaceWidth] x [surfaceHeight] logical units with the pointer at
 * ([hotX], [hotY]) in them. [density] is Android pixels per logical unit on the display of the window, so the
 * shadow is as big as the app drew it.
 */
class DragIcon(
    val pixels: IntArray,
    val width: Int,
    val height: Int,
    val surfaceWidth: Int,
    val surfaceHeight: Int,
    val hotX: Int,
    val hotY: Int,
    val density: Float,
) {
    val shadowWidth: Int get() = scaled(surfaceWidth).coerceAtLeast(1)
    val shadowHeight: Int get() = scaled(surfaceHeight).coerceAtLeast(1)
    val touchX: Int get() = scaled(hotX)
    val touchY: Int get() = scaled(hotY)

    /** False for an icon whose numbers do not describe its pixels: the drag keeps its tag then. */
    val isUsable: Boolean
        get() = width > 0 && height > 0 && surfaceWidth > 0 && surfaceHeight > 0 && density > 0f &&
            pixels.size == width * height

    private fun scaled(logical: Int) = (logical * density).roundToInt()
}
