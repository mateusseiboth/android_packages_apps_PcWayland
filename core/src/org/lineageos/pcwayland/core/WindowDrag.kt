package org.lineageos.pcwayland.core

import kotlin.math.max

/**
 * A Linux window's own title bar moving or resizing it (xdg_toplevel.move and resize): the bounds
 * its task takes while the pointer is dragged, in display pixels.
 */
object WindowDrag {
    // xdg_toplevel.resize_edge bits; no bit at all is a move.
    const val EDGE_TOP = 1
    const val EDGE_BOTTOM = 2
    const val EDGE_LEFT = 4
    const val EDGE_RIGHT = 8

    /**
     * [start] dragged by ([dx], [dy]). A move slides the window and keeps it on the display; a resize
     * moves only the named edges and keeps at least [minSize] on each side.
     */
    fun boundsFor(start: Bounds, edges: Int, dx: Int, dy: Int, minSize: Int, display: Bounds): Bounds = when (edges) {
        0 -> moved(start, dx, dy, display)
        else -> resized(start, edges, dx, dy, minSize, display)
    }

    private fun moved(start: Bounds, dx: Int, dy: Int, display: Bounds): Bounds {
        val width = start.right - start.left
        val height = start.bottom - start.top
        val left = (start.left + dx).coerceIn(display.left, max(display.left, display.right - width))
        val top = (start.top + dy).coerceIn(display.top, max(display.top, display.bottom - height))
        return Bounds(left, top, left + width, top + height)
    }

    private fun resized(start: Bounds, edges: Int, dx: Int, dy: Int, minSize: Int, display: Bounds): Bounds {
        fun isDragged(edge: Int) = edges and edge != 0
        fun edge(edge: Int, value: Int, delta: Int, low: Int, high: Int) =
            if (isDragged(edge)) (value + delta).coerceIn(low, max(low, high)) else value
        return Bounds(
            left = edge(EDGE_LEFT, start.left, dx, display.left, start.right - minSize),
            top = edge(EDGE_TOP, start.top, dy, display.top, start.bottom - minSize),
            right = edge(EDGE_RIGHT, start.right, dx, start.left + minSize, display.right),
            bottom = edge(EDGE_BOTTOM, start.bottom, dy, start.top + minSize, display.bottom),
        )
    }
}
