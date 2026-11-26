package org.lineageos.pcwayland.core

/** How Linux apps are started for this compositor. */
object Launch {
    /**
     * Added over pc-containerd's defaults: toolkits pick Wayland first; X11-only apps (and toolkits
     * without their Wayland plugin) use the X server xwayland-satellite runs in every container (:0).
     */
    fun environment(): Map<String, String> = mapOf(
        "WAYLAND_DISPLAY" to "/run/pc-wayland/wayland-0",
        "DISPLAY" to ":0",
        "XDG_SESSION_TYPE" to "wayland",
        "GDK_BACKEND" to "wayland,x11",
        "QT_QPA_PLATFORM" to "wayland;xcb",
        "SDL_VIDEODRIVER" to "wayland",
        "CLUTTER_BACKEND" to "wayland",
        "MOZ_ENABLE_WAYLAND" to "1",
        "ELECTRON_OZONE_PLATFORM_HINT" to "wayland",
    )
}

/** pcwl::WindowRequest, in the same order. */
enum class WindowRequest {
    FULLSCREEN,
    EXIT_FULLSCREEN,
    MINIMIZE,
    MAXIMIZE,
    EXIT_MAXIMIZE,
    ACTIVATE;

    companion object {
        fun of(value: Int): WindowRequest? = entries.getOrNull(value)
    }
}
