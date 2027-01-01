package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Test

class InputFieldTest {
    private fun fieldWith(text: String, cursor: Int, anchor: Int = cursor) = InputField().apply {
        val bytes = text.encodeToByteArray()
        onClient(bytes, text.substring(0, cursor).encodeToByteArray().size, text.substring(0, anchor).encodeToByteArray().size)
    }

    @Test
    fun plainBackspaceIsAKey() {
        // Firefox leaves delete_surrounding_text undone (#794): a deletion with nothing selected is the client's own
        // Backspace.
        val field = fieldWith("hello", 5)
        assertEquals(ImeEdit(keysBefore = 1), field.deleteSurrounding(1, 0))
        assertEquals("hell", field.text)
        assertEquals(4, field.cursor)
    }

    @Test
    fun plainForwardDeleteIsAKey() {
        val field = fieldWith("hello", 0)
        assertEquals(ImeEdit(keysAfter = 1), field.deleteSurrounding(0, 1))
        assertEquals("ello", field.text)
        assertEquals(0, field.cursor)
    }

    @Test
    fun unknownTextIsDeletedWithAsManyKeys() {
        assertEquals(ImeEdit(keysBefore = 2, keysAfter = 1), InputField().deleteSurrounding(2, 1))
    }

    @Test
    fun anEmojiIsOneKey() {
        // Two UTF-16 units, one character: two Backspaces would also take the letter before it.
        val field = fieldWith("a😀", 3)
        assertEquals(ImeEdit(keysBefore = 1), field.deleteSurrounding(2, 0))
        assertEquals("a", field.text)
    }

    @Test
    fun aReplacementDeletesWithKeysAndThenCommits() {
        // The keyboard's autocorrect: the word before the cursor goes and the correction takes its place.
        val field = fieldWith("teh", 3)
        assertEquals(ImeEdit(keysBefore = 3), field.deleteSurrounding(3, 0))
        assertEquals(ImeEdit(commit = "the"), field.commit("the"))
        assertEquals("the", field.text)
        assertEquals(3, field.cursor)
    }

    @Test
    fun deletionWhileComposingIsKeysAndThePreeditComesBack() {
        val field = fieldWith("ab", 2)
        field.setComposing("c")
        assertEquals(ImeEdit(preedit = "c", preeditCursor = 1, keysBefore = 1), field.deleteSurrounding(1, 0))
        assertEquals("a", field.text)
        assertEquals("ac", field.editorText)
    }

    @Test
    fun deletionAroundASelectionIsAnEdit() {
        // A key would take the selection itself.
        val field = fieldWith("héllo", 3, 1)
        assertEquals(ImeEdit(deleteBefore = 1), field.deleteSurrounding(1, 0))
        assertEquals("éllo", field.text)
    }

    @Test
    fun theDeleteKeysSentToTheClientKeepTheMirror() {
        val field = fieldWith("hello", 2)
        field.onDeleteKey(isForward = false)
        assertEquals("hllo", field.text)
        assertEquals(1, field.cursor)
        field.onDeleteKey(isForward = true)
        assertEquals("hlo", field.text)
        assertEquals(1, field.cursor)
    }

    @Test
    fun aDeleteKeyAtTheStartChangesNothing() {
        val field = fieldWith("hi", 0)
        field.onDeleteKey(isForward = false)
        assertEquals("hi", field.text)
        assertEquals(0, field.cursor)
    }
}
