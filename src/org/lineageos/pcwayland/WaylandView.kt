package org.lineageos.pcwayland

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.view.InputDevice
import android.view.MotionEvent
import android.view.PointerIcon
import android.view.SurfaceHolder
import android.view.SurfaceView
import kotlin.math.roundToInt
import org.lineageos.pcwayland.core.PointerMapping

/**
 * The content of a Linux window. Its SurfaceView layer is the parent of the compositor's layers (one
 * per Wayland surface); mouse and touch input on it become wl_pointer events.
 */
@SuppressLint("ViewConstructor")
class WaylandView(context: Context, private val window: Int) : SurfaceView(context), SurfaceHolder.Callback {
    private var buttons = 0
    private var lastX = Float.NaN
    private var lastY = Float.NaN
    // The pointer on the display, where a drag the client asks for starts.
    private var rawX = 0f
    private var rawY = 0f
    private var drag: TaskDrag? = null

    init {
        // Above the Activity's own window: nothing of the window is drawn over the client's pixels.
        setCompositionOrder(1)
        holder.addCallback(this)
        isFocusable = true
        isFocusableInTouchMode = true
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        NativeCompositor.nativeAttach(window, surfaceControl, width, height)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        NativeCompositor.nativeResize(window, width, height)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) = NativeCompositor.nativeDetach(window)

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) return super.onGenericMotionEvent(event)
        rememberPointer(event)
        val handlers = mapOf(
            MotionEvent.ACTION_HOVER_MOVE to ::onMove,
            MotionEvent.ACTION_HOVER_ENTER to ::onMove,
            MotionEvent.ACTION_HOVER_EXIT to { _: MotionEvent -> onLeave() },
            MotionEvent.ACTION_SCROLL to ::onScroll,
            MotionEvent.ACTION_BUTTON_PRESS to ::onButtons,
            MotionEvent.ACTION_BUTTON_RELEASE to ::onButtons,
        )
        val handler = handlers[event.actionMasked] ?: return false
        handler(event)
        return true
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        rememberPointer(event)
        if (event.classification == MotionEvent.CLASSIFICATION_TWO_FINGER_SWIPE) return onFingerScroll(event)
        drag?.let { return onDrag(it, event) }
        onMove(event)
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) {
            onButtons(event)
            return true
        }
        // A finger on a touch screen acts as the primary button (wl_touch comes in a later phase).
        val pressed = event.actionMasked != MotionEvent.ACTION_UP && event.actionMasked != MotionEvent.ACTION_CANCEL
        sendButtons(if (pressed) PointerMapping.PRIMARY else 0, event.eventTime)
        return true
    }

    /** Pointer capture (a client locked the pointer): only relative motion and buttons arrive. */
    override fun onCapturedPointerEvent(event: MotionEvent): Boolean {
        val dxRaw = event.getAxisValue(MotionEvent.AXIS_RELATIVE_X).takeIf { it != 0f } ?: event.x
        val dyRaw = event.getAxisValue(MotionEvent.AXIS_RELATIVE_Y).takeIf { it != 0f } ?: event.y
        NativeCompositor.nativeRelative(window, event.x, event.y, dxRaw, dyRaw, event.eventTimeNanos / 1000)
        onButtons(event)
        if (event.actionMasked == MotionEvent.ACTION_SCROLL) onScroll(event)
        return true
    }

    /**
     * The client's cursor. A [shape] (wp_cursor_shape_device_v1.shape, not 0) is Android's own pointer of
     * that kind, so it looks like the system's and follows the pointer style of Settings. Otherwise a
     * [width] x [height] pixel image shown at [surfaceWidth] x [surfaceHeight]
     * logical, its hotspot ([hotX], [hotY]) logical. Logical units become pixels with the compositor's
     * density (the service's), the one its windows are drawn and hit-tested with.
     */
    fun setCursor(pixels: IntArray?, width: Int, height: Int, surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int, shape: Int = 0) {
        if (shape != 0) {
            pointerIcon = PointerIcon.getSystemIcon(context, SHAPE_TYPES.getOrDefault(shape, PointerIcon.TYPE_ARROW))
            return
        }
        if (pixels == null || width <= 0 || height <= 0 || surfaceWidth <= 0 || surfaceHeight <= 0) {
            pointerIcon = PointerIcon.getSystemIcon(context, PointerIcon.TYPE_NULL)
            return
        }
        val density = context.applicationContext.resources.displayMetrics.density
        val image = Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888)
        val shownWidth = (surfaceWidth * density).roundToInt().coerceAtLeast(1)
        val shownHeight = (surfaceHeight * density).roundToInt().coerceAtLeast(1)
        val scaled = Bitmap.createScaledBitmap(image, shownWidth, shownHeight, true)
        val x = (hotX * density).coerceIn(0f, shownWidth - 1f)
        val y = (hotY * density).coerceIn(0f, shownHeight - 1f)
        pointerIcon = PointerIcon.create(scaled, x, y)
    }

    fun setPointerLocked(isLocked: Boolean) {
        if (isLocked) requestPointerCapture() else releasePointerCapture()
    }

    /**
     * The client's own title bar asked to move or resize the window (xdg_toplevel.move or resize): the
     * task follows the pointer until the button is released. Only while a button is held.
     */
    fun startDrag(edges: Int, task: TaskBounds) {
        if (buttons == 0) return
        drag = TaskDrag(task, edges, rawX, rawY, resources.displayMetrics.density)
    }

    // The client gets no motion while its window moves under the pointer, only the release.
    // A release may land the window on another display; a cancel only stops it where it is.
    private fun onDrag(active: TaskDrag, event: MotionEvent): Boolean {
        val step = mapOf(MotionEvent.ACTION_UP to active::onRelease).getOrDefault(event.actionMasked, active::onPointer)
        step(event.rawX, event.rawY)
        if (event.actionMasked !in DRAG_ENDS) return true
        drag = null
        sendButtons(0, event.eventTime)
        return true
    }

    // A touchpad's two-finger scroll arrives as a fake finger (down, moves, up) classified as a swipe,
    // with the distance in the scroll axes. It moves no pointer and presses no button; the end is the
    // release (or cancel) of that finger.
    private fun onFingerScroll(event: MotionEvent): Boolean {
        val ends = event.actionMasked in DRAG_ENDS
        val scrolls = event.actionMasked == MotionEvent.ACTION_MOVE
        val density = resources.displayMetrics.density
        if (scrolls) sendFingerScroll(event, density)
        if (ends) sendFingerStop(event.eventTime)
        return true
    }

    // Distances are per sample, not accumulated: the batched samples count too.
    private fun sendFingerScroll(event: MotionEvent, density: Float) {
        val samples = (0 until event.historySize).map { index ->
            event.getHistoricalAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_X_DISTANCE, index) to
                event.getHistoricalAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE, index)
        } + (event.getAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_X_DISTANCE) to event.getAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE))
        val total = samples.fold(0f to 0f) { sum, sample -> (sum.first + sample.first) to (sum.second + sample.second) }
        for (motion in PointerMapping.fingerScroll(total.first, total.second, density)) {
            NativeCompositor.nativeAxis(window, motion.axis, motion.value.toFloat(), motion.value120, AXIS_SOURCE_FINGER, event.eventTime)
        }
    }

    private fun sendFingerStop(timeMs: Long) {
        for (axis in listOf(PointerMapping.AXIS_VERTICAL, PointerMapping.AXIS_HORIZONTAL)) {
            NativeCompositor.nativeAxisStop(window, axis, AXIS_SOURCE_FINGER, timeMs)
        }
    }

    private fun rememberPointer(event: MotionEvent) {
        rawX = event.rawX
        rawY = event.rawY
    }

    private fun onMove(event: MotionEvent) {
        NativeCompositor.nativeMotion(window, event.x, event.y, event.eventTime)
        val dx = event.getAxisValue(MotionEvent.AXIS_RELATIVE_X)
        val dy = event.getAxisValue(MotionEvent.AXIS_RELATIVE_Y)
        val moved = !lastX.isNaN() && (dx != 0f || dy != 0f || event.x != lastX || event.y != lastY)
        if (moved) {
            val relX = if (dx != 0f) dx else event.x - lastX
            val relY = if (dy != 0f) dy else event.y - lastY
            NativeCompositor.nativeRelative(window, relX, relY, relX, relY, event.eventTimeNanos / 1000)
        }
        lastX = event.x
        lastY = event.y
    }

    private fun onLeave() {
        lastX = Float.NaN
        lastY = Float.NaN
        NativeCompositor.nativeLeave(window)
    }

    private fun onButtons(event: MotionEvent) = sendButtons(event.buttonState, event.eventTime)

    private fun sendButtons(state: Int, timeMs: Long) {
        for (change in PointerMapping.buttonChanges(buttons, state)) {
            NativeCompositor.nativeButton(window, change.evdevButton, change.isPressed, timeMs)
        }
        buttons = state
    }

    private fun onScroll(event: MotionEvent) {
        val vertical = event.getAxisValue(MotionEvent.AXIS_VSCROLL)
        val horizontal = event.getAxisValue(MotionEvent.AXIS_HSCROLL)
        for (motion in PointerMapping.wheel(vertical, horizontal)) {
            NativeCompositor.nativeAxis(window, motion.axis, motion.value.toFloat(), motion.value120, AXIS_SOURCE_WHEEL, event.eventTime)
        }
    }

    companion object {
        private const val AXIS_SOURCE_WHEEL = 0
        private const val AXIS_SOURCE_FINGER = 1
        private val DRAG_ENDS = setOf(MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL)

        // wp_cursor_shape_device_v1.shape (1 default ... 36 all_resize) to Android's pointer of that kind.
        private val SHAPE_TYPES = mapOf(
            1 to PointerIcon.TYPE_ARROW,
            2 to PointerIcon.TYPE_CONTEXT_MENU,
            3 to PointerIcon.TYPE_HELP,
            4 to PointerIcon.TYPE_HAND,
            5 to PointerIcon.TYPE_WAIT,
            6 to PointerIcon.TYPE_WAIT,
            7 to PointerIcon.TYPE_CELL,
            8 to PointerIcon.TYPE_CROSSHAIR,
            9 to PointerIcon.TYPE_TEXT,
            10 to PointerIcon.TYPE_VERTICAL_TEXT,
            11 to PointerIcon.TYPE_ALIAS,
            12 to PointerIcon.TYPE_COPY,
            13 to PointerIcon.TYPE_ALL_SCROLL,
            14 to PointerIcon.TYPE_NO_DROP,
            15 to PointerIcon.TYPE_NO_DROP,
            16 to PointerIcon.TYPE_GRAB,
            17 to PointerIcon.TYPE_GRABBING,
            18 to PointerIcon.TYPE_HORIZONTAL_DOUBLE_ARROW,
            19 to PointerIcon.TYPE_VERTICAL_DOUBLE_ARROW,
            20 to PointerIcon.TYPE_TOP_RIGHT_DIAGONAL_DOUBLE_ARROW,
            21 to PointerIcon.TYPE_TOP_LEFT_DIAGONAL_DOUBLE_ARROW,
            22 to PointerIcon.TYPE_VERTICAL_DOUBLE_ARROW,
            23 to PointerIcon.TYPE_TOP_LEFT_DIAGONAL_DOUBLE_ARROW,
            24 to PointerIcon.TYPE_TOP_RIGHT_DIAGONAL_DOUBLE_ARROW,
            25 to PointerIcon.TYPE_HORIZONTAL_DOUBLE_ARROW,
            26 to PointerIcon.TYPE_HORIZONTAL_DOUBLE_ARROW,
            27 to PointerIcon.TYPE_VERTICAL_DOUBLE_ARROW,
            28 to PointerIcon.TYPE_TOP_RIGHT_DIAGONAL_DOUBLE_ARROW,
            29 to PointerIcon.TYPE_TOP_LEFT_DIAGONAL_DOUBLE_ARROW,
            30 to PointerIcon.TYPE_HORIZONTAL_DOUBLE_ARROW,
            31 to PointerIcon.TYPE_VERTICAL_DOUBLE_ARROW,
            32 to PointerIcon.TYPE_ALL_SCROLL,
            33 to PointerIcon.TYPE_ZOOM_IN,
            34 to PointerIcon.TYPE_ZOOM_OUT,
            35 to PointerIcon.TYPE_COPY,
            36 to PointerIcon.TYPE_ALL_SCROLL,
        )
    }
}
