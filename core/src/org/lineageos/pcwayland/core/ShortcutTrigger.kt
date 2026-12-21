package org.lineageos.pcwayland.core

/** A modifier of a global shortcut, as the person reads it. */
enum class ShortcutModifier(val label: String) {
    CTRL("Ctrl"),
    ALT("Alt"),
    SHIFT("Shift"),
    LOGO("Meta"),
}

/**
 * The keys of a Linux app's global shortcut (the GlobalShortcuts portal): [key] is Android's key name
 * (KeyEvent.keyCodeFromString takes it, "SPACE"), [label] what the person reads ("Alt+Space").
 */
data class ShortcutTrigger(val key: String, val modifiers: Set<ShortcutModifier>, val keyLabel: String) {
    val label: String
        get() = (ShortcutModifier.values().filter { it in modifiers }.map { it.label } + keyLabel).joinToString("+")

    companion object {
        // The shortcuts spec's modifiers (CTRL, ALT, SHIFT, LOGO; NUM is ignored), and the names apps also send.
        private val MODIFIERS = mapOf(
            "ctrl" to ShortcutModifier.CTRL, "control" to ShortcutModifier.CTRL, "primary" to ShortcutModifier.CTRL,
            "alt" to ShortcutModifier.ALT, "shift" to ShortcutModifier.SHIFT,
            "logo" to ShortcutModifier.LOGO, "super" to ShortcutModifier.LOGO, "meta" to ShortcutModifier.LOGO,
        )
        private val IGNORED_MODIFIERS = setOf("num")

        // xkb keysym names (the spec's keys) to Android's key names and labels; letters, digits and F keys are below.
        private val KEYS = mapOf(
            "space" to ("SPACE" to "Space"), "return" to ("ENTER" to "Enter"), "kp_enter" to ("NUMPAD_ENTER" to "Enter"),
            "tab" to ("TAB" to "Tab"), "escape" to ("ESCAPE" to "Esc"), "backspace" to ("DEL" to "Backspace"),
            "delete" to ("FORWARD_DEL" to "Delete"), "insert" to ("INSERT" to "Insert"), "home" to ("MOVE_HOME" to "Home"),
            "end" to ("MOVE_END" to "End"), "page_up" to ("PAGE_UP" to "Page Up"), "prior" to ("PAGE_UP" to "Page Up"),
            "page_down" to ("PAGE_DOWN" to "Page Down"), "next" to ("PAGE_DOWN" to "Page Down"),
            "left" to ("DPAD_LEFT" to "Left"), "right" to ("DPAD_RIGHT" to "Right"), "up" to ("DPAD_UP" to "Up"),
            "down" to ("DPAD_DOWN" to "Down"), "print" to ("SYSRQ" to "Print"), "pause" to ("BREAK" to "Pause"),
            "comma" to ("COMMA" to ","), "period" to ("PERIOD" to "."), "slash" to ("SLASH" to "/"),
            "backslash" to ("BACKSLASH" to "\\"), "semicolon" to ("SEMICOLON" to ";"), "apostrophe" to ("APOSTROPHE" to "'"),
            "grave" to ("GRAVE" to "`"), "minus" to ("MINUS" to "-"), "equal" to ("EQUALS" to "="),
            "bracketleft" to ("LEFT_BRACKET" to "["), "bracketright" to ("RIGHT_BRACKET" to "]"),
        )
        private val F_KEY = Regex("f([1-9]|1[0-2])")
        private val SINGLE = Regex("[a-z0-9]")
        private val GTK_MODIFIER = Regex("<([A-Za-z]+)>")

        /**
         * "CTRL+ALT+a" (the shortcuts spec), also "<Control><Alt>a" and "Alt+Space"; null for an empty trigger, a key
         * Android has no name for, or a key without modifiers other than F1 to F12 (a plain key is the apps' own).
         */
        fun parse(text: String): ShortcutTrigger? {
            val gtkModifiers = GTK_MODIFIER.findAll(text).map { it.groupValues[1] }.toList()
            val parts = gtkModifiers + GTK_MODIFIER.replace(text, "").split('+').map { it.trim() }
            val key = parts.lastOrNull()?.takeIf { it.isNotEmpty() } ?: return null
            val names = parts.dropLast(1).map { it.lowercase() }.filter { it !in IGNORED_MODIFIERS }
            val modifiers = names.map { MODIFIERS[it] ?: return null }.toSet()
            val (name, label) = keyOf(key.lowercase()) ?: return null
            if (modifiers.isEmpty() && !F_KEY.matches(key.lowercase())) return null
            return ShortcutTrigger(name, modifiers, label)
        }

        private fun keyOf(key: String): Pair<String, String>? = when {
            SINGLE.matches(key) -> key.uppercase() to key.uppercase()
            F_KEY.matches(key) -> key.uppercase() to key.uppercase()
            else -> KEYS[key]
        }
    }
}
