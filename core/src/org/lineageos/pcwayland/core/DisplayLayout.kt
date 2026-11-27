package org.lineageos.pcwayland.core

import kotlin.math.min
import kotlin.math.roundToInt

/**
 * One display of the desktop: where it sits among the others in dp (Android's display topology, the
 * space the mouse crosses displays in) and its size in its own pixels.
 */
data class DisplaySpot(val id: Int, val leftDp: Float, val topDp: Float, val density: Float, val widthPx: Int, val heightPx: Int) {
    val rightDp get() = leftDp + widthPx / density
    val bottomDp get() = topDp + heightPx / density

    fun containsDp(x: Float, y: Float) = x >= leftDp && x < rightDp && y >= topDp && y < bottomDp
}

/** A window's bounds on the display it lands on. */
data class Landing(val displayId: Int, val bounds: Bounds)

/**
 * Where a window dragged across displays lands. Pointer positions are pixels of the display the drag
 * started on, and may lie outside it: Android hands a window the rest of a drag that crossed onto another
 * display in its own display's coordinates.
 */
object DisplayLayout {
    /**
     * The display under the pointer at ([pointerX], [pointerY]) when it is not [from], and [bounds] (pixels
     * of [from], possibly outside it) moved onto it: the same size in dp, kept inside that display.
     */
    fun landing(bounds: Bounds, pointerX: Float, pointerY: Float, from: DisplaySpot, displays: List<DisplaySpot>): Landing? {
        val x = from.leftDp + pointerX / from.density
        val y = from.topDp + pointerY / from.density
        val target = displays.firstOrNull { it.id != from.id && it.containsDp(x, y) } ?: return null
        return Landing(target.id, placed(bounds, from, target))
    }

    private fun placed(bounds: Bounds, from: DisplaySpot, to: DisplaySpot): Bounds {
        val scale = to.density / from.density
        val width = min(((bounds.right - bounds.left) * scale).roundToInt(), to.widthPx)
        val height = min(((bounds.bottom - bounds.top) * scale).roundToInt(), to.heightPx)
        val left = ((from.leftDp + bounds.left / from.density - to.leftDp) * to.density).roundToInt()
        val top = ((from.topDp + bounds.top / from.density - to.topDp) * to.density).roundToInt()
        val shownLeft = left.coerceIn(0, to.widthPx - width)
        val shownTop = top.coerceIn(0, to.heightPx - height)
        return Bounds(shownLeft, shownTop, shownLeft + width, shownTop + height)
    }
}
