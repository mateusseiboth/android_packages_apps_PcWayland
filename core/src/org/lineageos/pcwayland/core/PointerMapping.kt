package org.lineageos.pcwayland.core

data class ButtonChange(val evdevButton: Int, val isPressed: Boolean)

data class AxisMotion(val axis: Int, val value: Double, val value120: Int)

/** Android mouse state to Wayland pointer events. */
object PointerMapping {
    // MotionEvent.BUTTON_* bits.
    const val PRIMARY = 1
    const val SECONDARY = 2
    const val TERTIARY = 4
    const val BACK = 8
    const val FORWARD = 16

    // wl_pointer.axis values.
    const val AXIS_VERTICAL = 0
    const val AXIS_HORIZONTAL = 1

    /** Pixels one wheel notch scrolls, as other compositors send it. */
    private const val PIXELS_PER_NOTCH = 15.0

    private val BUTTONS = linkedMapOf(PRIMARY to 0x110, SECONDARY to 0x111, TERTIARY to 0x112, BACK to 0x113, FORWARD to 0x114)

    fun buttonChanges(old: Int, new: Int): List<ButtonChange> = BUTTONS.mapNotNull { (bit, evdev) ->
        val was = old and bit != 0
        val isNow = new and bit != 0
        if (was == isNow) null else ButtonChange(evdev, isNow)
    }

    /**
     * Wheel notches (AXIS_VSCROLL, AXIS_HSCROLL). Android's vertical axis grows upwards, Wayland's
     * downwards; horizontal ones agree.
     */
    fun wheel(vertical: Float, horizontal: Float): List<AxisMotion> = listOf(
        AXIS_VERTICAL to -vertical.toDouble(),
        AXIS_HORIZONTAL to horizontal.toDouble(),
    ).filter { it.second != 0.0 }.map { (axis, notches) ->
        AxisMotion(axis, notches * PIXELS_PER_NOTCH, Math.round(notches * 120).toInt())
    }

    /**
     * A touchpad's two-finger scroll (AXIS_GESTURE_SCROLL_X/Y_DISTANCE, display pixels, positive
     * toward later content, like Wayland's axes). Continuous: no wheel steps.
     */
    fun fingerScroll(distanceX: Float, distanceY: Float, density: Float): List<AxisMotion> = listOf(
        AXIS_VERTICAL to distanceY.toDouble(),
        AXIS_HORIZONTAL to distanceX.toDouble(),
    ).filter { it.second != 0.0 }.map { (axis, pixels) -> AxisMotion(axis, pixels / density, 0) }
}
