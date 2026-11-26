package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Test

class LaunchTest {
    @Test
    fun appsAreToldToUseWayland() {
        val env = Launch.environment()
        assertEquals("wayland", env["SDL_VIDEODRIVER"])
        assertEquals("/run/pc-wayland/wayland-0", env["WAYLAND_DISPLAY"])
        assertEquals("wayland", env["XDG_SESSION_TYPE"])
    }

    @Test
    fun x11AppsFindXwaylandSatellite() {
        assertEquals(":0", Launch.environment()["DISPLAY"])
    }

    @Test
    fun toolkitsWithoutWaylandFallBackToX11() {
        val env = Launch.environment()
        assertEquals("wayland;xcb", env["QT_QPA_PLATFORM"])
        assertEquals("wayland,x11", env["GDK_BACKEND"])
    }

    @Test
    fun windowRequestsMatchTheNativeOrder() {
        assertEquals(WindowRequest.FULLSCREEN, WindowRequest.of(0))
        assertEquals(WindowRequest.MINIMIZE, WindowRequest.of(2))
        assertEquals(WindowRequest.ACTIVATE, WindowRequest.of(5))
        assertEquals(null, WindowRequest.of(9))
    }
}
