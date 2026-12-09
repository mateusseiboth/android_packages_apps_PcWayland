package org.lineageos.pcwayland.core

import kotlin.math.atan
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.tan

/** Degrees from upright: x positive with the pen's top toward the right, y toward the bottom. */
data class Tilt(val x: Double, val y: Double)

/** Android stylus state to zwp_tablet_tool_v2 axes and buttons. */
object StylusMapping {
    // The native side's ToolKind.
    const val TOOL_PEN = 0
    const val TOOL_ERASER = 1

    // The native side's ToolSample::buttons bits (BTN_STYLUS, BTN_STYLUS2).
    const val TOOL_BUTTON_PRIMARY = 1
    const val TOOL_BUTTON_SECONDARY = 2

    // MotionEvent.BUTTON_* bits. Some pens report their barrel buttons as the mouse's secondary and
    // tertiary buttons instead of the stylus ones.
    private const val BUTTON_SECONDARY = 2
    private const val BUTTON_TERTIARY = 4
    private const val BUTTON_STYLUS_PRIMARY = 32
    private const val BUTTON_STYLUS_SECONDARY = 64
    private val BUTTONS = mapOf(
        BUTTON_STYLUS_PRIMARY to TOOL_BUTTON_PRIMARY,
        BUTTON_SECONDARY to TOOL_BUTTON_PRIMARY,
        BUTTON_STYLUS_SECONDARY to TOOL_BUTTON_SECONDARY,
        BUTTON_TERTIARY to TOOL_BUTTON_SECONDARY,
    )

    /** Below a flat pen, where the projection of the tilt grows without bound. */
    private const val MAX_TILT = Math.PI / 2 - 0.01

    fun buttons(buttonState: Int): Int =
        BUTTONS.filterKeys { buttonState and it != 0 }.values.fold(0) { bits, bit -> bits or bit }

    /**
     * AXIS_TILT (radians from upright) and AXIS_ORIENTATION (radians, the direction the pen points:
     * 0 up, PI/2 right) to the tilt on each axis, the pen's top leaning away from where it points.
     */
    fun tilt(tilt: Float, orientation: Float): Tilt {
        val slope = tan(tilt.toDouble().coerceIn(0.0, MAX_TILT))
        val towardRight = -slope * sin(orientation.toDouble())
        val towardBottom = slope * cos(orientation.toDouble())
        return Tilt(Math.toDegrees(atan(towardRight)), Math.toDegrees(atan(towardBottom)))
    }

    /** AXIS_DISTANCE over the device's largest distance, 0 to 1; 0 when the device gives no range. */
    fun distance(value: Float, max: Float?): Float =
        max?.takeIf { it > 0f }?.let { (value / it).coerceIn(0f, 1f) } ?: 0f
}
