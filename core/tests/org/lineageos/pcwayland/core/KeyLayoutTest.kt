package org.lineageos.pcwayland.core

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

class KeyLayoutTest {
    private val generic = """
        # comment
        key 1     ESCAPE
        key 30    A
        key 40    APOSTROPHE
        key 100   ALT_RIGHT
        key 158   BACK              VIRTUAL
        key usage 0x0c006F BRIGHTNESS_UP
        axis 0x00 X
        led 0x00 NUM_LOCK
    """.trimIndent()

    @Test
    fun scanCodesMapToKeyNames() {
        val layout = KeyLayout.parse(generic)
        assertEquals("A", layout.keyOf(30))
        assertEquals("BACK", layout.keyOf(158))
        assertEquals(null, layout.keyOf(2))
        assertEquals(30, layout.scanCodeOf("A"))
    }

    @Test
    fun theKeymapTableHoldsFourLevelsPerTypingKey() {
        val layout = KeyLayout.parse(generic)
        val chars = mapOf(
            "A" to listOf('a'.code, 'A'.code, 0xe6, 0),
            "APOSTROPHE" to listOf(KeymapTable.COMBINING_ACCENT or 0x0303, KeymapTable.COMBINING_ACCENT or 0x0302, 0, 0),
        )
        val table = KeymapTable.build(layout) { key, level -> chars[key]?.get(level) ?: 0 }
        assertArrayEquals(
            intArrayOf(
                30, 'a'.code, 'A'.code, 0xe6, 0,
                40, 0x0303 or KeymapTable.DEAD_KEY_BIT, 0x0302 or KeymapTable.DEAD_KEY_BIT, 0, 0,
            ),
            table,
        )
    }

    @Test
    fun keysOutsideTheTypingBlockAreLeftToTheFixedTable() {
        val layout = KeyLayout.parse("key 59 F1\nkey 71 NUMPAD_7\nkey 30 A")
        val table = KeymapTable.build(layout) { _, _ -> 'x'.code }
        assertEquals(listOf(30), table.toList().chunked(5).map { it[0] })
    }

    @Test
    fun evdevCodesComeFromTheScanCodeOrTheLayout() {
        val layout = KeyLayout.parse(generic)
        assertEquals(30, KeymapTable.evdevCodeOf(scanCode = 30, keyName = "B", layout))
        assertEquals(30, KeymapTable.evdevCodeOf(scanCode = 0, keyName = "A", layout))
        assertEquals(null, KeymapTable.evdevCodeOf(scanCode = 0, keyName = "UNKNOWN", layout))
    }
}
