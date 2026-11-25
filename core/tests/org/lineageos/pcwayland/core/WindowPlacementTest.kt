package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Test

class WindowPlacementTest {
    @Test
    fun aWindowOpensCenteredAtTheClientsSize() {
        assertEquals(Bounds(660, 290, 1260, 790), WindowPlacement.launchBounds(400, 333, 1.5, 1920, 1080, captionPx = 0))
    }

    @Test
    fun theCaptionIsAddedOnTop() {
        assertEquals(Bounds(760, 340, 1160, 740), WindowPlacement.launchBounds(400, 360, 1.0, 1920, 1080, captionPx = 40))
    }

    @Test
    fun aWindowLargerThanTheDisplayIsShrunk() {
        val bounds = WindowPlacement.launchBounds(4000, 3000, 1.0, 1920, 1080, captionPx = 0)
        assertEquals(Bounds(0, 0, 1920, 1080), bounds)
    }

    @Test
    fun aClientWithoutASizeGetsTwoThirdsOfTheDisplay() {
        assertEquals(Bounds(320, 180, 1600, 900), WindowPlacement.launchBounds(0, 0, 1.0, 1920, 1080, captionPx = 0))
    }

    @Test
    fun aClosedWindowThatStaysMappedComesBack() {
        assertEquals(true, WindowPlacement.shouldReopen(isClosedByUser = true, isStillMapped = true))
        assertEquals(false, WindowPlacement.shouldReopen(isClosedByUser = true, isStillMapped = false))
        assertEquals(false, WindowPlacement.shouldReopen(isClosedByUser = false, isStillMapped = true))
    }
}
