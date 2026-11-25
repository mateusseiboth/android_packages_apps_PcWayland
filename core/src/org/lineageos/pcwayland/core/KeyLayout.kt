package org.lineageos.pcwayland.core

/** An Android key layout file (.kl): Linux scan codes to Android key names. Only `key` lines matter here. */
class KeyLayout private constructor(private val keys: Map<Int, String>) {
    fun keyOf(scanCode: Int): String? = keys[scanCode]

    fun scanCodeOf(keyName: String): Int? = keys.entries.firstOrNull { it.value == keyName }?.key

    val scanCodes: Set<Int> get() = keys.keys

    companion object {
        fun parse(text: String): KeyLayout = KeyLayout(
            text.lineSequence()
                .map { it.substringBefore('#').trim().split(Regex("\\s+")) }
                .filter { it.size >= 3 && it[0] == "key" && it[1] != "usage" }
                .mapNotNull { words -> words[1].toIntOrNull()?.let { it to words[2] } }
                .toMap(),
        )
    }
}

/**
 * The table NativeCompositor.nativeSetKeymap takes: five ints per typing key (evdev code, then what the
 * key types plain, with Shift, AltGr and Shift+AltGr). Dead keys keep their combining accent with
 * [DEAD_KEY_BIT] set. Keys outside the typing block come from the compositor's fixed table.
 */
object KeymapTable {
    /** KeyCharacterMap.COMBINING_ACCENT: the character is a dead key's accent. */
    const val COMBINING_ACCENT = 0x80000000.toInt()
    const val DEAD_KEY_BIT = 0x80000000.toInt()
    const val LEVELS = 4

    /** Number row, letter rows, space, the 102nd key, Japanese RO and Yen. */
    private val TYPING_KEYS = (2..13) + (16..27) + (30..41) + (43..53) + listOf(57, 86, 89, 124)

    /** [charOf] answers what Android's KeyCharacterMap types for a key name at a level (0 when nothing). */
    fun build(layout: KeyLayout, charOf: (keyName: String, level: Int) -> Int): IntArray {
        val out = mutableListOf<Int>()
        for (scanCode in TYPING_KEYS.filter { it in layout.scanCodes }.sorted()) {
            val key = layout.keyOf(scanCode) ?: continue
            val levels = (0 until LEVELS).map { encode(charOf(key, it)) }
            if (levels.all { it == 0 }) continue
            out.add(scanCode)
            out.addAll(levels)
        }
        return out.toIntArray()
    }

    /** The code a key event sends: the hardware scan code, or the layout's code for the key. */
    fun evdevCodeOf(scanCode: Int, keyName: String, layout: KeyLayout): Int? =
        scanCode.takeIf { it > 0 } ?: layout.scanCodeOf(keyName)

    private fun encode(char: Int): Int {
        val isDead = char and COMBINING_ACCENT != 0
        val codepoint = char and COMBINING_ACCENT.inv()
        return if (isDead) codepoint or DEAD_KEY_BIT else codepoint
    }
}
