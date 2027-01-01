package org.lineageos.pcwayland.core

/**
 * The hardware keys a Linux window sends its client before Android's input method sees them. With nothing
 * composed, Backspace and Delete are the client's: an input method that took them acted on its copy of the
 * field, which may be behind the client's text, and a release it kept left the key held in the client, which
 * then repeated it (#794). While a preedit is shown they stay the input method's, which shortens it. A key keeps
 * the way its press took until its release.
 */
class PreImeKeys {
    private val taken = mutableSetOf<Int>()

    /** True when the press (or its repeat) goes straight to the client. */
    fun onDown(keyCode: Int, repeatCount: Int, isComposing: Boolean): Boolean {
        if (repeatCount > 0) return keyCode in taken
        val isTaken = keyCode in DELETE_KEYS && !isComposing
        if (isTaken) taken += keyCode
        return isTaken
    }

    /** True when the release goes straight to the client (its press did). */
    fun onUp(keyCode: Int): Boolean = taken.remove(keyCode)

    companion object {
        // android.view.KeyEvent's codes (this module has no Android).
        const val KEYCODE_DEL = 67
        const val KEYCODE_FORWARD_DEL = 112
        private val DELETE_KEYS = setOf(KEYCODE_DEL, KEYCODE_FORWARD_DEL)
    }
}
