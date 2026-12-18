package org.lineageos.pcwayland.core

/**
 * The display a Linux app was launched from. A launch only asks pc-containerd to run the app; its window comes
 * back later from the compositor, with nothing that says who started it. The launch is remembered here, and the
 * first window of that app that maps within [ttlMs] opens on the same display.
 */
class LaunchDisplays(private val ttlMs: Long = TTL_MS) {
    private data class Launch(val shortcutId: String, val displayId: Int, val atMs: Long)

    private val pending = ArrayDeque<Launch>()

    fun expect(shortcutId: String, displayId: Int, nowMs: Long) {
        dropExpired(nowMs)
        pending.addLast(Launch(shortcutId, displayId, nowMs))
    }

    /** The display of the oldest launch of [shortcutId] still waiting for its window, which it then no longer waits for. */
    fun take(shortcutId: String?, nowMs: Long): Int? {
        dropExpired(nowMs)
        val launch = pending.firstOrNull { it.shortcutId == shortcutId } ?: return null
        pending.remove(launch)
        return launch.displayId
    }

    private fun dropExpired(nowMs: Long) {
        pending.removeAll { nowMs - it.atMs > ttlMs }
    }

    private companion object {
        const val TTL_MS = 30_000L
    }
}
