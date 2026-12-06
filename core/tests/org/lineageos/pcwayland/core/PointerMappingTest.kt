package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Test

class PointerMappingTest {
    @Test
    fun buttonChangesBecomeEvdevButtons() {
        val changes = PointerMapping.buttonChanges(old = 0, new = PointerMapping.PRIMARY or PointerMapping.SECONDARY)
        assertEquals(listOf(ButtonChange(0x110, true), ButtonChange(0x111, true)), changes)
        assertEquals(listOf(ButtonChange(0x110, false)), PointerMapping.buttonChanges(PointerMapping.PRIMARY or PointerMapping.SECONDARY, PointerMapping.SECONDARY))
    }

    @Test
    fun backAndForwardAreSideAndExtra() {
        assertEquals(listOf(ButtonChange(0x113, true), ButtonChange(0x114, true)), PointerMapping.buttonChanges(0, PointerMapping.BACK or PointerMapping.FORWARD))
    }

    @Test
    fun aWheelNotchScrollsDownAsOneTwentiethsAndFifteenPixels() {
        val scroll = PointerMapping.wheel(vertical = -1f, horizontal = 0f)
        assertEquals(listOf(AxisMotion(PointerMapping.AXIS_VERTICAL, 15.0, 120)), scroll)
    }

    @Test
    fun horizontalWheelsKeepTheirSign() {
        assertEquals(listOf(AxisMotion(PointerMapping.AXIS_HORIZONTAL, 7.5, 60)), PointerMapping.wheel(0f, 0.5f))
    }

    @Test
    fun twoFingerScrollKeepsItsSignAndBecomesLogicalPixels() {
        val scroll = PointerMapping.fingerScroll(distanceX = -4f, distanceY = 6f, density = 2f)
        assertEquals(
            listOf(AxisMotion(PointerMapping.AXIS_VERTICAL, 3.0, 0), AxisMotion(PointerMapping.AXIS_HORIZONTAL, -2.0, 0)),
            scroll,
        )
    }

    @Test
    fun twoFingerScrollWithoutDistanceSendsNothing() {
        assertEquals(emptyList<AxisMotion>(), PointerMapping.fingerScroll(0f, 0f, 1f))
    }

    @Test
    fun noMotionNoEvents() {
        assertEquals(emptyList<AxisMotion>(), PointerMapping.wheel(0f, 0f))
    }
}
