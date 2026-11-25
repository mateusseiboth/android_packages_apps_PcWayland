package org.lineageos.pcwayland.core

/** How Linux apps are started for this compositor. */
object Launch {
    /** Added over pc-containerd's defaults: toolkits pick Wayland, there is no X server. */
    fun environment(): Map<String, String> = mapOf(
        "WAYLAND_DISPLAY" to "/run/pc-wayland/wayland-0",
        "XDG_SESSION_TYPE" to "wayland",
        "GDK_BACKEND" to "wayland",
        "QT_QPA_PLATFORM" to "wayland",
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
    EXIT_MAXIMIZE;

    companion object {
        fun of(value: Int): WindowRequest? = entries.getOrNull(value)
    }
}
