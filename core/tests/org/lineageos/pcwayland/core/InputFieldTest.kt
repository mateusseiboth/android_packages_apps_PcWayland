package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class InputFieldTest {
    private fun fieldWith(text: String, cursor: Int, anchor: Int = cursor) = InputField().apply {
        val bytes = text.encodeToByteArray()
        onClient(bytes, text.substring(0, cursor).encodeToByteArray().size, text.substring(0, anchor).encodeToByteArray().size)
    }

    @Test
    fun plainBackspaceIsLeftToTheKeys() {
        // Firefox leaves delete_surrounding_text undone (#794): a deletion with nothing composed or selected is
        // the client's own Backspace.
        val field = fieldWith("hello", 5)
        assertNull(field.deleteSurrounding(1, 0))
        assertEquals("hell", field.text)
        assertEquals(4, field.cursor)
    }

    @Test
    fun plainForwardDeleteIsLeftToTheKeys() {
        val field = fieldWith("hello", 0)
        assertNull(field.deleteSurrounding(0, 1))
        assertEquals("ello", field.text)
        assertEquals(0, field.cursor)
    }

    @Test
    fun unknownTextIsLeftToTheKeys() {
        assertNull(InputField().deleteSurrounding(1, 0))
    }

    @Test
    fun deletionAroundASelectionIsAnEdit() {
        val field = fieldWith("héllo", 3, 1)
        assertEquals(ImeEdit(deleteBefore = 1), field.deleteSurrounding(1, 0))
        assertEquals("éllo", field.text)
    }

    @Test
    fun deletionWhileComposingIsAnEdit() {
        val field = fieldWith("ab", 2)
        field.setComposing("c")
        assertEquals(ImeEdit(preedit = "c", preeditCursor = 1, deleteBefore = 1), field.deleteSurrounding(1, 0))
        assertEquals("a", field.text)
    }
}
