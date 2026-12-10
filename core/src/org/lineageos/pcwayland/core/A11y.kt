package org.lineageos.pcwayland.core

/** What a container's screen reader asked to see before the focused app: [isAllKeys], or the rest. */
class KeyGrabRequest(
    val isAllKeys: Boolean,
    /** WatchKeyboard: every key is reported to the screen reader and none is taken from the app. */
    val isWatching: Boolean,
    val modifiers: IntArray,
    /** (keysym, modifiers) pairs, flat. */
    val keystrokes: IntArray,
) {
    val isEmpty get() = !isAllKeys && !isWatching && modifiers.isEmpty() && keystrokes.isEmpty()
}

/**
 * The bridge's "a11y" service (BRIDGE.md): pc-a11y in the container serves org.freedesktop.a11y.KeyboardMonitor
 * on the session bus and tells Android what Orca grabbed; the keys come back as the monitor's KeyEvent.
 */
object A11y {
    const val SERVICE = "a11y"
    const val GRABS = "a11y.grabs"
    const val KEY = "a11y.key"

    /** The members of an `a11y.grabs` line; keysyms are unsigned, and travel as the signed ints they fit in. */
    fun grabsOf(message: BridgeMessage): KeyGrabRequest {
        val modifiers = message.list("modifiers").filterIsInstance<Long>().map { it.toInt() }
        val pairs = message.list("keystrokes").filterIsInstance<List<*>>().filter { it.size == 2 }
            .flatMap { pair -> pair.filterIsInstance<Long>().map { it.toInt() } }
        return KeyGrabRequest(message.flag("all"), message.flag("watch"), modifiers.toIntArray(), pairs.toIntArray())
    }

    fun keyOf(isReleased: Boolean, state: Int, keysym: Int, unichar: Int, keycode: Int) = BridgeMessage(
        KEY,
        mapOf(
            "released" to isReleased,
            "state" to (state.toLong() and 0xffffffffL),
            "keysym" to (keysym.toLong() and 0xffffffffL),
            "unichar" to (unichar.toLong() and 0xffffffffL),
            "keycode" to (keycode.toLong() and 0xffffL),
        ),
    )
}
