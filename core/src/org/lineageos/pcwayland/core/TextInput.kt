package org.lineageos.pcwayland.core

/**
 * The text field of a Linux window's focused surface (zwp_text_input_v3), as the compositor reports it:
 * the surrounding text as UTF-8 (null when the client sends none) with byte offsets, the cursor
 * rectangle in window pixels (null when the client sends none).
 */
class TextFieldReport(
    val isEnabled: Boolean,
    val hint: Int,
    val purpose: Int,
    val surrounding: ByteArray?,
    val cursor: Int,
    val anchor: Int,
    val cursorRect: CursorRect?,
    val canSubmit: Boolean,
    val isChangedOutside: Boolean,
    val isNewField: Boolean,
)

data class CursorRect(val x: Int, val y: Int, val width: Int, val height: Int)

/** What an Android EditorInfo says of a Linux text field. */
data class EditorType(val inputType: Int, val imeOptions: Int)

/**
 * One step of Android's input method for a Linux text field, as zwp_text_input_v3 events: the preedit
 * (null: none) with its cursor, the committed text and the bytes deleted around the cursor (UTF-8). The
 * [keysBefore] Backspaces and [keysAfter] Deletes reach the client first, as its own keys, and the rest once
 * it has read them.
 */
data class ImeEdit(
    val preedit: String? = null,
    val preeditCursor: Int = 0,
    val commit: String = "",
    val deleteBefore: Int = 0,
    val deleteAfter: Int = 0,
    val isSubmit: Boolean = false,
    val keysBefore: Int = 0,
    val keysAfter: Int = 0,
)

/** zwp_text_input_v3's content hint and purpose to Android's InputType and EditorInfo.imeOptions. */
object TextInputMapping {
    const val HINT_COMPLETION = 0x1
    const val HINT_SPELLCHECK = 0x2
    const val HINT_AUTO_CAPITALIZATION = 0x4
    const val HINT_UPPERCASE = 0x10
    const val HINT_TITLECASE = 0x20
    const val HINT_HIDDEN_TEXT = 0x40
    const val HINT_SENSITIVE_DATA = 0x80
    const val HINT_LATIN = 0x100
    const val HINT_MULTILINE = 0x200

    const val PURPOSE_URL = 5
    const val PURPOSE_EMAIL = 6
    const val PURPOSE_PIN = 9
    const val PURPOSE_TERMINAL = 13

    // android.text.InputType and EditorInfo (plain values: this module has no Android).
    private const val CLASS_TEXT = 0x1
    private const val CLASS_NUMBER = 0x2
    private const val CLASS_PHONE = 0x3
    private const val CLASS_DATETIME = 0x4
    private const val CLASS_MASK = 0xf
    private const val VARIATION_MASK = 0xff0
    private const val TEXT_URI = 0x10
    private const val TEXT_EMAIL = 0x20
    private const val TEXT_PERSON_NAME = 0x60
    private const val TEXT_PASSWORD = 0x80
    private const val TEXT_VISIBLE_PASSWORD = 0x90
    private const val NUMBER_PASSWORD = 0x10
    private const val NUMBER_SIGNED = 0x1000
    private const val NUMBER_DECIMAL = 0x2000
    private const val DATETIME_DATE = 0x10
    private const val DATETIME_TIME = 0x20
    private const val FLAG_NO_SUGGESTIONS = 0x80000
    private const val ACTION_GO = 0x2
    private const val IME_NO_PERSONALIZED_LEARNING = 0x1000000
    private const val IME_NO_FULLSCREEN = 0x2000000
    private const val IME_NO_EXTRACT_UI = 0x10000000
    private const val IME_NO_ENTER_ACTION = 0x40000000
    private const val IME_FORCE_ASCII = Int.MIN_VALUE  // 0x80000000

    // content_purpose 0 normal ... 13 terminal.
    private val PURPOSES = mapOf(
        1 to CLASS_TEXT,
        2 to CLASS_NUMBER,
        3 to (CLASS_NUMBER or NUMBER_SIGNED or NUMBER_DECIMAL),
        4 to CLASS_PHONE,
        PURPOSE_URL to (CLASS_TEXT or TEXT_URI),
        PURPOSE_EMAIL to (CLASS_TEXT or TEXT_EMAIL),
        7 to (CLASS_TEXT or TEXT_PERSON_NAME),
        8 to (CLASS_TEXT or TEXT_PASSWORD),
        PURPOSE_PIN to (CLASS_NUMBER or NUMBER_PASSWORD),
        10 to (CLASS_DATETIME or DATETIME_DATE),
        11 to (CLASS_DATETIME or DATETIME_TIME),
        12 to CLASS_DATETIME,
        // Autocorrect and capitals break shell commands.
        PURPOSE_TERMINAL to (CLASS_TEXT or TEXT_VISIBLE_PASSWORD or FLAG_NO_SUGGESTIONS),
    )

    // content_hint bits to InputType text flags.
    private val TEXT_FLAGS = mapOf(
        HINT_COMPLETION to 0x10000,
        HINT_SPELLCHECK to 0x8000,
        HINT_AUTO_CAPITALIZATION to 0x4000,
        HINT_UPPERCASE to 0x1000,
        HINT_TITLECASE to 0x2000,
        HINT_MULTILINE to 0x20000,
    )

    private val IME_FLAGS = mapOf(HINT_SENSITIVE_DATA to IME_NO_PERSONALIZED_LEARNING, HINT_LATIN to IME_FORCE_ASCII)

    fun editorOf(hint: Int, purpose: Int, canSubmit: Boolean): EditorType {
        val base = PURPOSES[purpose] ?: CLASS_TEXT
        val inputType = textFlagsOf(hint, base, purpose)
        val flags = IME_FLAGS.filterKeys { hint and it != 0 }.values.fold(IME_NO_FULLSCREEN or IME_NO_EXTRACT_UI, Int::or)
        // Without submit, Enter stays a key: the app decides what it does (a new line, or activating the field).
        val action = if (canSubmit) ACTION_GO else IME_NO_ENTER_ACTION
        return EditorType(inputType, flags or action)
    }

    private fun textFlagsOf(hint: Int, base: Int, purpose: Int): Int {
        if (base and CLASS_MASK != CLASS_TEXT || purpose == PURPOSE_TERMINAL) return base
        val flags = TEXT_FLAGS.filterKeys { hint and it != 0 }.values.fold(base, Int::or)
        val isHidden = hint and HINT_HIDDEN_TEXT != 0 && base and VARIATION_MASK == 0
        return if (isHidden) flags or TEXT_PASSWORD else flags
    }
}

/**
 * Android's view of a Linux text field: the client's surrounding text (null when it sends none), its
 * cursor and anchor in characters, and the preedit Android composes at the cursor. The input method sees
 * the preedit as part of the text ([editorText], [editorCursor]), as in an EditText. Each change returns
 * the [ImeEdit] that makes the client do the same; the client's next surrounding text replaces the mirror.
 */
class InputField {
    var text: String? = null
        private set
    var cursor = 0
        private set
    var anchor = 0
        private set
    var composing = ""
        private set

    val editorText: String get() = text.orEmpty().let { it.substring(0, cursor) + composing + it.substring(cursor) }
    val editorCursor: Int get() = cursor + composing.length

    /** The client's surrounding text (UTF-8, offsets in bytes); an outside change ends the composing. */
    fun onClient(surrounding: ByteArray?, cursorByte: Int, anchorByte: Int, isChangedOutside: Boolean = false) {
        if (isChangedOutside) composing = ""
        if (surrounding == null) return forgetText()
        text = surrounding.decodeToString()
        cursor = charsIn(surrounding, cursorByte)
        anchor = charsIn(surrounding, anchorByte)
    }

    /** Another field, or none: nothing of the last one is known. */
    fun reset() {
        forgetText()
        composing = ""
    }

    fun setComposing(newText: String): ImeEdit {
        composing = newText
        return withPreedit(ImeEdit())
    }

    fun commit(newText: String): ImeEdit {
        composing = ""
        replaceSelection(newText)
        return ImeEdit(commit = newText)
    }

    fun finishComposing(): ImeEdit? = composing.takeIf { it.isNotEmpty() }?.let(::commit)

    /**
     * Deletes around the selection, the preedit staying. With nothing selected it is the client's own Backspace
     * and Delete, one per character: Firefox leaves delete_surrounding_text undone and selects the text instead, so
     * the next letter replaced it (#794). Around a selection a key would take the selection itself: the bytes go.
     */
    fun deleteSurrounding(before: Int, after: Int): ImeEdit {
        val known = text ?: return withPreedit(ImeEdit(keysBefore = before, keysAfter = after))
        val isPlain = cursor == anchor
        val (removedBefore, removedAfter) = removeAround(known, before, after)
        val keys = ImeEdit(keysBefore = codePoints(removedBefore), keysAfter = codePoints(removedAfter))
        val bytes = ImeEdit(deleteBefore = bytes(removedBefore), deleteAfter = bytes(removedAfter))
        return withPreedit(if (isPlain) keys else bytes)
    }

    /** The client got a Backspace ([isForward]: Delete) straight from the keyboard: the mirror follows. */
    fun onDeleteKey(isForward: Boolean) {
        val known = text ?: return
        if (cursor != anchor) return replaceSelection("")
        val after = if (isForward) 1 else 0
        removeAround(known, 1 - after, after)
    }

    fun textBeforeCursor(count: Int): String = editorText.let { it.substring((editorCursor - count).coerceAtLeast(0), editorCursor) }

    fun textAfterCursor(count: Int): String = editorText.let { it.substring(editorCursor, (editorCursor + count).coerceAtMost(it.length)) }

    fun selectedText(): String = text.orEmpty().substring(selectionStart(), selectionEnd())

    private fun withPreedit(edit: ImeEdit) =
        if (composing.isEmpty()) edit else edit.copy(preedit = composing, preeditCursor = bytes(composing))

    // The characters around the selection go (whole code points); returns what went before it and after it.
    private fun removeAround(known: String, before: Int, after: Int): Pair<String, String> {
        val start = startOfCodePoint(known, (selectionStart() - before).coerceAtLeast(0))
        val end = endOfCodePoint(known, (selectionEnd() + after).coerceAtMost(known.length))
        val removed = known.substring(start, selectionStart()) to known.substring(selectionEnd(), end)
        text = known.substring(0, start) + known.substring(selectionStart(), selectionEnd()) + known.substring(end)
        moveSelection(start, start + selectionEnd() - selectionStart())
        return removed
    }

    private fun replaceSelection(newText: String) {
        val known = text ?: return
        text = known.substring(0, selectionStart()) + newText + known.substring(selectionEnd())
        val at = selectionStart() + newText.length
        moveSelection(at, at)
    }

    private fun forgetText() {
        text = null
        cursor = 0
        anchor = 0
    }

    private fun selectionStart() = minOf(cursor, anchor)

    private fun selectionEnd() = maxOf(cursor, anchor)

    private fun moveSelection(newAnchor: Int, newCursor: Int) {
        anchor = newAnchor
        cursor = newCursor
    }

    private fun charsIn(utf8: ByteArray, byteOffset: Int) = utf8.copyOfRange(0, byteOffset.coerceIn(0, utf8.size)).decodeToString().length

    private fun bytes(s: String) = s.encodeToByteArray().size

    private fun codePoints(s: String) = s.codePointCount(0, s.length)

    private fun startOfCodePoint(s: String, index: Int) = if (index in 1 until s.length && s[index].isLowSurrogate()) index - 1 else index

    private fun endOfCodePoint(s: String, index: Int) = if (index < s.length && s[index].isLowSurrogate()) index + 1 else index
}
