package org.lineageos.pcwayland.core

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PreImeKeysTest {
    private val keys = PreImeKeys()

    @Test
    fun backspaceWithNothingComposedGoesStraightToTheApp() {
        assertTrue(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 0, isComposing = false))
        assertTrue(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 1, isComposing = false))
        assertTrue(keys.onUp(PreImeKeys.KEYCODE_DEL))
    }

    @Test
    fun forwardDeleteWithNothingComposedGoesStraightToTheApp() {
        assertTrue(keys.onDown(PreImeKeys.KEYCODE_FORWARD_DEL, repeatCount = 0, isComposing = false))
        assertTrue(keys.onUp(PreImeKeys.KEYCODE_FORWARD_DEL))
    }

    @Test
    fun backspaceWhileComposingIsTheInputMethods() {
        // It shortens the preedit, which only the input method knows.
        assertFalse(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 0, isComposing = true))
        assertFalse(keys.onUp(PreImeKeys.KEYCODE_DEL))
    }

    @Test
    fun aKeyKeepsItsWayUntilItsRelease() {
        // The input method started composing while the key was held: its repeats and release still go to the app.
        assertTrue(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 0, isComposing = false))
        assertTrue(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 1, isComposing = true))
        assertTrue(keys.onUp(PreImeKeys.KEYCODE_DEL))
        assertFalse(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 0, isComposing = true))
    }

    @Test
    fun aRepeatOfAKeyTheInputMethodHadStaysWithIt() {
        assertFalse(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 0, isComposing = true))
        assertFalse(keys.onDown(PreImeKeys.KEYCODE_DEL, repeatCount = 1, isComposing = false))
    }

    @Test
    fun lettersAreTheInputMethods() {
        assertFalse(keys.onDown(KEYCODE_A, repeatCount = 0, isComposing = false))
        assertFalse(keys.onUp(KEYCODE_A))
    }

    private companion object {
        const val KEYCODE_A = 29
    }
}
