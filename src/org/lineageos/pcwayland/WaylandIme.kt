package org.lineageos.pcwayland

import android.graphics.Matrix
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.TextUtils
import android.view.KeyEvent
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.ExtractedText
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import org.lineageos.pcwayland.core.ImeEdit
import org.lineageos.pcwayland.core.InputField
import org.lineageos.pcwayland.core.TextFieldReport
import org.lineageos.pcwayland.core.TextInputMapping

/**
 * Android's input method for a Linux window (zwp_text_input_v3). While the focused surface has an enabled
 * text field, the view is a text editor: the keyboard's composing, commits and deletions go to the client,
 * its surrounding text answers the keyboard's questions and its cursor rectangle places the candidates.
 * The on-screen keyboard is asked for when a field is enabled; Android shows it or not as for any app
 * (not with a hardware keyboard, unless the person turned that on).
 */
class WaylandIme(private val view: View, private val window: Int) {
    private val imm = view.context.getSystemService(InputMethodManager::class.java)
    private val field = InputField()
    private val main = Handler(Looper.getMainLooper())
    private var report: TextFieldReport? = null
    private var monitorsCursor = false
    // Clients disable a field and enable the next one in two commits: a short wait keeps the keyboard up between.
    private val hide = Runnable { imm.hideSoftInputFromWindow(view.windowToken, 0) }

    val isEnabled get() = report?.isEnabled == true

    /** Android's keyboard shows a preedit in the field: Backspace is its own (PreImeKeys). */
    val isComposing get() = field.composing.isNotEmpty()

    /** A Backspace ([isForward]: Delete) went from the keyboard straight to the client. */
    fun onDeleteKey(isForward: Boolean) {
        field.text ?: return
        field.onDeleteKey(isForward)
        updateSelection()
    }

    fun onTextInput(next: TextFieldReport) {
        val previous = report
        report = next
        if (!next.isEnabled) return onDisabled(previous)
        val isRestart = previous?.isEnabled != true || next.isNewField || editorOf(previous) != editorOf(next)
        if (isRestart) field.reset()
        field.onClient(next.surrounding, next.cursor, next.anchor, next.isChangedOutside)
        main.removeCallbacks(hide)
        if (isRestart) restart(show = previous?.isEnabled != true)
        if (!isRestart) updateSelection()
        if (monitorsCursor) sendCursorAnchor()
    }

    fun onInputPanel(isShown: Boolean) {
        main.removeCallbacks(hide)
        if (!isShown) return hide.run()
        if (isEnabled) imm.showSoftInput(view, 0)
    }

    fun createConnection(outAttrs: EditorInfo): InputConnection? {
        val current = report?.takeIf { it.isEnabled } ?: return null
        val type = editorOf(current)
        outAttrs.inputType = type.inputType
        outAttrs.imeOptions = type.imeOptions
        outAttrs.initialSelStart = selectionStart()
        outAttrs.initialSelEnd = selectionEnd()
        field.text?.let { outAttrs.setInitialSurroundingText(field.editorText) }
        return Connection()
    }

    private fun onDisabled(previous: TextFieldReport?) {
        field.reset()
        monitorsCursor = false
        if (previous?.isEnabled != true) return
        imm.restartInput(view)
        main.postDelayed(hide, HIDE_DELAY_MS)
    }

    private fun restart(show: Boolean) {
        imm.restartInput(view)
        if (show) imm.showSoftInput(view, 0)
    }

    private fun editorOf(r: TextFieldReport) = TextInputMapping.editorOf(r.hint, r.purpose, r.canSubmit)

    private fun selectionStart() = if (field.composing.isEmpty()) minOf(field.cursor, field.anchor) else field.editorCursor

    private fun selectionEnd() = if (field.composing.isEmpty()) maxOf(field.cursor, field.anchor) else field.editorCursor

    private fun composingStart() = if (field.composing.isEmpty()) -1 else field.cursor

    private fun composingEnd() = if (field.composing.isEmpty()) -1 else field.editorCursor

    private fun updateSelection() = imm.updateSelection(view, selectionStart(), selectionEnd(), composingStart(), composingEnd())

    private fun send(edit: ImeEdit) {
        NativeCompositor.sendImeEdit(window, edit)
        updateSelection()
        if (monitorsCursor) sendCursorAnchor()
    }

    // The candidates window and the floating keyboard sit by the cursor: its rectangle, from window pixels
    // to the screen.
    private fun sendCursorAnchor() {
        val rect = report?.cursorRect ?: return
        val origin = IntArray(2).also(view::getLocationOnScreen)
        val builder = CursorAnchorInfo.Builder()
            .setMatrix(Matrix().apply { setTranslate(origin[0].toFloat(), origin[1].toFloat()) })
            .setSelectionRange(selectionStart(), selectionEnd())
            .setInsertionMarkerLocation(
                rect.x.toFloat(), rect.y.toFloat(), (rect.y + rect.height).toFloat(), (rect.y + rect.height).toFloat(),
                CursorAnchorInfo.FLAG_HAS_VISIBLE_REGION,
            )
        if (field.composing.isNotEmpty()) builder.setComposingText(field.cursor, field.composing)
        imm.updateCursorAnchorInfo(view, builder.build())
    }

    private inner class Connection : BaseInputConnection(view, true) {
        override fun beginBatchEdit() = true

        override fun endBatchEdit() = true

        override fun setComposingText(text: CharSequence, newCursorPosition: Int): Boolean {
            send(field.setComposing(text.toString()))
            return true
        }

        // Composing again text already in the field takes it out first, and Firefox leaves delete_surrounding_text
        // undone (#794): the word would stay and come back doubled. The keyboard goes on without it.
        override fun setComposingRegion(start: Int, end: Int) = false

        override fun commitText(text: CharSequence, newCursorPosition: Int): Boolean {
            send(field.commit(text.toString()))
            return true
        }

        override fun finishComposingText(): Boolean {
            field.finishComposing()?.let(::send)
            return true
        }

        // Mostly the client's own Backspace and Delete (InputField.deleteSurrounding), sent by the compositor with
        // the rest of the edit, so a replacement's commit never lands before its deletion.
        override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
            send(field.deleteSurrounding(beforeLength, afterLength))
            return true
        }

        override fun deleteSurroundingTextInCodePoints(beforeLength: Int, afterLength: Int) =
            deleteSurroundingText(beforeLength, afterLength)

        override fun getTextBeforeCursor(length: Int, flags: Int): CharSequence = field.textBeforeCursor(length)

        override fun getTextAfterCursor(length: Int, flags: Int): CharSequence = field.textAfterCursor(length)

        override fun getSelectedText(flags: Int): CharSequence? = field.selectedText().takeIf { field.composing.isEmpty() && it.isNotEmpty() }

        override fun getExtractedText(request: ExtractedTextRequest?, flags: Int): ExtractedText? {
            field.text ?: return null
            val start = selectionStart()
            val end = selectionEnd()
            return ExtractedText().apply {
                text = field.editorText
                startOffset = 0
                partialStartOffset = -1
                partialEndOffset = -1
                selectionStart = start
                selectionEnd = end
            }
        }

        override fun getCursorCapsMode(reqModes: Int): Int {
            val hint = report?.hint ?: 0
            if (hint and TextInputMapping.HINT_AUTO_CAPITALIZATION == 0) return 0
            return TextUtils.getCapsMode(field.editorText, field.editorCursor, reqModes)
        }

        // The keyboard's action key: submit when the client takes it, else Enter.
        override fun performEditorAction(editorAction: Int): Boolean {
            if (report?.canSubmit == true) send(ImeEdit(isSubmit = true)) else sendKey(KeyEvent.KEYCODE_ENTER)
            return true
        }

        override fun requestCursorUpdates(cursorUpdateMode: Int): Boolean {
            monitorsCursor = cursorUpdateMode and InputConnection.CURSOR_UPDATE_MONITOR != 0
            if (cursorUpdateMode and InputConnection.CURSOR_UPDATE_IMMEDIATE != 0) sendCursorAnchor()
            return report?.cursorRect != null
        }

        // The client's text is not ours to move the cursor in.
        override fun setSelection(start: Int, end: Int) = false

        // Stamped now, as a real key: the client gets the event's time.
        private fun sendKey(code: Int) {
            val now = SystemClock.uptimeMillis()
            sendKeyEvent(KeyEvent(now, now, KeyEvent.ACTION_DOWN, code, 0))
            sendKeyEvent(KeyEvent(now, now, KeyEvent.ACTION_UP, code, 0))
        }
    }

    companion object {
        private const val HIDE_DELAY_MS = 150L
    }
}
