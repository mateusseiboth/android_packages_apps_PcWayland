package org.lineageos.pcwayland

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.graphics.Bitmap
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.PointerIcon
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import kotlin.math.roundToInt
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.ClientDensity
import org.lineageos.pcwayland.core.PointerMapping
import org.lineageos.pcwayland.core.PreImeKeys
import org.lineageos.pcwayland.core.StylusMapping
import org.lineageos.pcwayland.core.TextFieldReport

/**
 * The content of a Linux window. Its SurfaceView layer is the parent of the compositor's layers (one
 * per Wayland surface). Mouse and touchpad input become wl_pointer events and touchpad gestures
 * zwp_pointer_gestures_v1 ones; touch screen fingers become wl_touch events and pens tablet tool events
 * (the compositor turns both into the pointer for a client that does not take them).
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
    // Touch screen fingers down (pointer ids) and the pen: a client's move or resize may start from them.
    private val fingers = mutableSetOf<Int>()
    private var isPenDown = false
    private var penTool = StylusMapping.TOOL_PEN
    private val gestures = TouchpadGestures(window)
    private val ime = WaylandIme(this, window)
    private val preImeKeys = PreImeKeys()
    // The client locked the pointer. Set before capture is asked for: Android resets the mouse when capture
    // starts, and the hover exit of that reset may come before hasPointerCapture() turns true.
    private var isCaptureWanted = false
    // A hover exit becomes a pointer leave only if no touchpad scroll or pinch follows it (onLeave).
    private val sendLeave = Runnable { NativeCompositor.nativeLeave(window) }
    // What the compositor last heard of this window's place in its display's popup overlay (sendPopupPlace), and
    // the display's work area, read again when the configuration or the display changes.
    private var popupPlace: IntArray? = null
    private var workArea: Bounds? = null

    /** The client's title bar is moving or resizing the window (TaskDrag). */
    val isDragging: Boolean get() = drag != null

    init {
        // Above the Activity's own window: nothing of the window is drawn over the client's pixels.
        setCompositionOrder(1)
        holder.addCallback(this)
        isFocusable = true
        isFocusableInTouchMode = true
        InputDevices.watch(context.applicationContext)
        (context as? Activity)?.let { activity ->
            val hub = (context.applicationContext as WaylandApp).windows
            setOnDragListener(LinuxDragTarget(window, activity) { hub.homeOf(window) })
        }
        viewTreeObserver.addOnGlobalLayoutListener { sendPopupPlace() }
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        NativeCompositor.nativeAttach(window, surfaceControl, width, height)
        refreshPopupPlace()
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        NativeCompositor.nativeResize(window, width, height)
        sendPopupPlace()
    }

    /** The display or its bars may have changed: the work area is read again and the place sent. */
    fun refreshPopupPlace() {
        workArea = null
        popupPlace = null
        sendPopupPlace()
    }

    /**
     * Tells the compositor where this window's content is in its display's popup overlay, and the display's work area
     * around it, when either changed: popups then open past the window's edges, up to the work area, and follow the
     * window. Nothing is sent without an overlay (popups stay inside the window).
     */
    fun sendPopupPlace() {
        val displayId = display?.displayId ?: return
        val overlay = (context.applicationContext as WaylandApp).popups.overlayOn(displayId) ?: return
        val work = workArea ?: readWorkArea() ?: return
        val own = IntArray(2).also { getLocationOnScreen(it) }
        val origin = overlay.locationOnScreen()
        val place = intArrayOf(
            displayId, own[0] - origin[0], own[1] - origin[1],
            work.left - own[0], work.top - own[1], work.right - own[0], work.bottom - own[1],
        )
        if (place contentEquals popupPlace) return
        popupPlace = place
        NativeCompositor.nativeSetPopupPlace(window, place[0], place[1], place[2], place[3], place[4], place[5], place[6])
    }

    private fun readWorkArea(): Bounds? = runCatching {
        TaskBounds.workAreaOf(context.getSystemService(WindowManager::class.java).maximumWindowMetrics)
    }.getOrNull()?.also { workArea = it }

    override fun surfaceDestroyed(holder: SurfaceHolder) = NativeCompositor.nativeDetach(window)

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) return super.onGenericMotionEvent(event)
        rememberPointer(event)
        if (event.actionMasked in PLACE_CHECKS) sendPopupPlace()
        if (isPen(event)) return onPenHover(event)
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
        if (event.actionMasked in PLACE_CHECKS) sendPopupPlace()
        val touchpadGesture = mapOf(
            MotionEvent.CLASSIFICATION_TWO_FINGER_SWIPE to ::onFingerScroll,
            MotionEvent.CLASSIFICATION_PINCH to gestures::onPinch,
            MotionEvent.CLASSIFICATION_MULTI_FINGER_SWIPE to gestures::onSwipe,
        )[event.classification]
        if (touchpadGesture != null) {
            removeCallbacks(sendLeave)
            return touchpadGesture(event)
        }
        drag?.let { return onDrag(it, event) }
        if (isPen(event)) return onPenTouch(event)
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) {
            onMove(event)
            onButtons(event)
            return true
        }
        return onFingers(event)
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
        val density = ClientDensity.of(context.applicationContext.resources.displayMetrics.density)
        val image = Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888)
        val shownWidth = (surfaceWidth * density).roundToInt().coerceAtLeast(1)
        val shownHeight = (surfaceHeight * density).roundToInt().coerceAtLeast(1)
        val scaled = Bitmap.createScaledBitmap(image, shownWidth, shownHeight, true)
        val x = (hotX * density).coerceIn(0f, shownWidth - 1f)
        val y = (hotY * density).coerceIn(0f, shownHeight - 1f)
        pointerIcon = PointerIcon.create(scaled, x, y)
    }

    fun setPointerLocked(isLocked: Boolean) {
        isCaptureWanted = isLocked
        if (isLocked) requestPointerCapture() else releasePointerCapture()
    }

    /** The focused surface's text field (zwp_text_input_v3): while one is enabled, the view is a text editor. */
    fun onTextInput(field: TextFieldReport) = ime.onTextInput(field)

    fun onInputPanel(isShown: Boolean) = ime.onInputPanel(isShown)

    override fun onCheckIsTextEditor() = ime.isEnabled

    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? = ime.createConnection(outAttrs)

    /**
     * Before Android's input method: Backspace and Delete with nothing composed go straight to the client
     * (PreImeKeys), and every release reaches the client as well, whatever the input method does with it. A press
     * the input method let through and a release it kept left the key held in the client, which repeated it and
     * deleted text on its own (#794). The seat drops the release of a key the client never got pressed.
     */
    override fun onKeyPreIme(keyCode: Int, event: KeyEvent): Boolean {
        val activity = context as? WindowActivity ?: return false
        val handler = mapOf(KeyEvent.ACTION_DOWN to ::onDownBeforeIme, KeyEvent.ACTION_UP to ::onUpBeforeIme)[event.action]
        return handler?.invoke(activity, event) ?: false
    }

    private fun onDownBeforeIme(activity: WindowActivity, event: KeyEvent): Boolean {
        if (!preImeKeys.onDown(event.keyCode, event.repeatCount, ime.isComposing)) return false
        val isSent = activity.sendKeyBeforeIme(event)
        if (isSent && event.repeatCount == 0) ime.onDeleteKey(isForward = event.keyCode == KeyEvent.KEYCODE_FORWARD_DEL)
        return isSent
    }

    private fun onUpBeforeIme(activity: WindowActivity, event: KeyEvent): Boolean {
        val isTaken = preImeKeys.onUp(event.keyCode)
        activity.sendKeyBeforeIme(event)
        return isTaken
    }

    /**
     * The client's own title bar asked to move or resize the window (xdg_toplevel.move or resize): the
     * task follows the pointer until the button is released. Only while a button is held.
     */
    fun startDrag(edges: Int, task: TaskBounds, onMaximize: (Bounds) -> Unit) {
        if (buttons == 0 && fingers.isEmpty() && !isPenDown) return
        drag = TaskDrag(task, edges, rawX, rawY, resources.displayMetrics.density, onMaximize)
    }

    // The client gets no motion while its window moves under the pointer, only the release.
    // A release may land the window on another display; a cancel only stops it where it is.
    private fun onDrag(active: TaskDrag, event: MotionEvent): Boolean {
        val step = mapOf(MotionEvent.ACTION_UP to active::onRelease).getOrDefault(event.actionMasked, active::onPointer)
        step(event.rawX, event.rawY)
        if (event.actionMasked !in DRAG_ENDS) return true
        drag = null
        releaseAll(event.eventTime)
        return true
    }

    // What held the drag lets go: the client never saw its release, the window moved instead.
    private fun releaseAll(timeMs: Long) {
        sendButtons(0, timeMs)
        if (fingers.isNotEmpty()) sendTouch(TOUCH_CANCEL, 0, 0f, 0f, timeMs)
        fingers.clear()
        if (isPenDown) NativeCompositor.nativeToolOut(window, penTool, timeMs)
        isPenDown = false
    }

    // Touch screen fingers, each its own wl_touch point; a frame ends every sample.
    private fun onFingers(event: MotionEvent): Boolean {
        val steps = mapOf<Int, (MotionEvent) -> Unit>(
            MotionEvent.ACTION_DOWN to ::onFingerDown,
            MotionEvent.ACTION_POINTER_DOWN to ::onFingerDown,
            MotionEvent.ACTION_MOVE to ::onFingersMove,
            MotionEvent.ACTION_POINTER_UP to ::onFingerUp,
            MotionEvent.ACTION_UP to ::onFingerUp,
            MotionEvent.ACTION_CANCEL to ::onFingersCancel,
        )
        steps[event.actionMasked]?.invoke(event)
        return true
    }

    private fun onFingerDown(event: MotionEvent) {
        val index = event.actionIndex
        val id = event.getPointerId(index)
        fingers += id
        sendTouch(TOUCH_DOWN, id, event.getX(index), event.getY(index), event.eventTime)
        sendTouch(TOUCH_FRAME, 0, 0f, 0f, event.eventTime)
    }

    private fun onFingersMove(event: MotionEvent) {
        val pointers = 0 until event.pointerCount
        for (h in 0 until event.historySize) {
            val time = event.getHistoricalEventTime(h)
            for (i in pointers) sendTouch(TOUCH_MOTION, event.getPointerId(i), event.getHistoricalX(i, h), event.getHistoricalY(i, h), time)
            sendTouch(TOUCH_FRAME, 0, 0f, 0f, time)
        }
        for (i in pointers) sendTouch(TOUCH_MOTION, event.getPointerId(i), event.getX(i), event.getY(i), event.eventTime)
        sendTouch(TOUCH_FRAME, 0, 0f, 0f, event.eventTime)
    }

    private fun onFingerUp(event: MotionEvent) {
        val id = event.getPointerId(event.actionIndex)
        fingers -= id
        sendTouch(TOUCH_UP, id, 0f, 0f, event.eventTime)
        sendTouch(TOUCH_FRAME, 0, 0f, 0f, event.eventTime)
    }

    private fun onFingersCancel(event: MotionEvent) {
        fingers.clear()
        sendTouch(TOUCH_CANCEL, 0, 0f, 0f, event.eventTime)
    }

    private fun sendTouch(action: Int, id: Int, x: Float, y: Float, timeMs: Long) =
        NativeCompositor.nativeTouch(window, action, id, x, y, timeMs)

    private fun isPen(event: MotionEvent) = event.getToolType(0) in PEN_TOOLS

    // The pen in contact: down until the release, which leaves it hovering when the device sees hover
    // (AXIS_DISTANCE), else out of proximity.
    private fun onPenTouch(event: MotionEvent): Boolean {
        val action = event.actionMasked
        if (action == MotionEvent.ACTION_CANCEL) return onPenOut(event)
        val isDown = action != MotionEvent.ACTION_UP
        isPenDown = isDown
        sendPen(event, isDown)
        val hasHover = event.device?.getMotionRange(MotionEvent.AXIS_DISTANCE, event.source) != null
        if (!isDown && !hasHover) onPenOut(event)
        return true
    }

    private fun onPenHover(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_HOVER_EXIT) return onPenOut(event)
        sendPen(event, isDown = false)
        return true
    }

    private fun onPenOut(event: MotionEvent): Boolean {
        isPenDown = false
        NativeCompositor.nativeToolOut(window, penTool, event.eventTime)
        return true
    }

    // Every batched sample: a drawing app wants the whole stroke.
    private fun sendPen(event: MotionEvent, isDown: Boolean) {
        val tool = PEN_TOOLS.getValue(event.getToolType(0))
        if (tool != penTool) NativeCompositor.nativeToolOut(window, penTool, event.eventTime)
        penTool = tool
        val buttons = StylusMapping.buttons(event.buttonState)
        val maxDistance = event.device?.getMotionRange(MotionEvent.AXIS_DISTANCE, event.source)?.max
        for (h in 0 until event.historySize) {
            val tilt = StylusMapping.tilt(event.getHistoricalAxisValue(MotionEvent.AXIS_TILT, h), event.getHistoricalOrientation(h))
            val distance = StylusMapping.distance(event.getHistoricalAxisValue(MotionEvent.AXIS_DISTANCE, h), maxDistance)
            NativeCompositor.nativeTool(
                window, tool, event.getHistoricalX(h), event.getHistoricalY(h), isDown, event.getHistoricalPressure(h),
                distance, tilt.x.toFloat(), tilt.y.toFloat(), buttons, event.getHistoricalEventTime(h),
            )
        }
        val tilt = StylusMapping.tilt(event.getAxisValue(MotionEvent.AXIS_TILT), event.orientation)
        val distance = StylusMapping.distance(event.getAxisValue(MotionEvent.AXIS_DISTANCE), maxDistance)
        NativeCompositor.nativeTool(
            window, tool, event.x, event.y, isDown, event.pressure, distance, tilt.x.toFloat(), tilt.y.toFloat(),
            buttons, event.eventTime,
        )
    }

    // A touchpad's two-finger scroll arrives as a fake finger (down, moves, up) classified as a swipe,
    // with the distance in the scroll axes. It moves no pointer and presses no button; the end is the
    // release (or cancel) of that finger. Fingers landing on the touchpad during a fling come as a down
    // and a cancel with no move: the down is a hold, which stops the client's kinetic scrolling.
    private fun onFingerScroll(event: MotionEvent): Boolean {
        val ends = event.actionMasked in DRAG_ENDS
        val scrolls = event.actionMasked == MotionEvent.ACTION_MOVE
        val density = ClientDensity.of(resources.displayMetrics.density)
        if (event.actionMasked == MotionEvent.ACTION_DOWN) gestures.holdBegin(event.eventTime)
        if (scrolls) gestures.holdEnd(event.eventTime, isCancelled = true)
        if (ends) gestures.holdEnd(event.eventTime, isCancelled = false)
        if (scrolls) sendFingerScroll(event, density)
        if (ends) NativeCompositor.nativeScrollStop(window, AXIS_SOURCE_FINGER, event.eventTime)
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

    private fun rememberPointer(event: MotionEvent) {
        rawX = event.rawX
        rawY = event.rawY
    }

    private fun onMove(event: MotionEvent) {
        removeCallbacks(sendLeave)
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

    // While the pointer is locked the hover exit is the mouse reset of pointer capture, not the pointer
    // leaving: a wl_pointer.leave would make the client drop its lock.
    // A touchpad's two-finger scroll and pinch also start with a hover exit (UncapturedGestureConverter
    // ends the hover before its fake finger goes down) and end with a hover enter, while the pointer stays
    // put. A leave then would take the pointer focus the scroll's axis events and the gestures go to, so
    // the leave waits a moment and is dropped when such a gesture or a hover comes first. The exit and the
    // finger's down arrive together, and input already queued is handled before a delayed runnable.
    private fun onLeave() {
        lastX = Float.NaN
        lastY = Float.NaN
        if (isCaptureWanted) return
        removeCallbacks(sendLeave)
        postDelayed(sendLeave, LEAVE_DELAY_MS)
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
        private const val LEAVE_DELAY_MS = 50L
        private val DRAG_ENDS = setOf(MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL)
        // Before a click or a hover can open a popup, the window's place is checked (a moved window does not
        // always lay out again).
        private val PLACE_CHECKS = setOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_BUTTON_PRESS, MotionEvent.ACTION_HOVER_ENTER)
        private val PEN_TOOLS = mapOf(
            MotionEvent.TOOL_TYPE_STYLUS to StylusMapping.TOOL_PEN,
            MotionEvent.TOOL_TYPE_ERASER to StylusMapping.TOOL_ERASER,
        )

        // The native side's kTouchActions.
        private const val TOUCH_DOWN = 0
        private const val TOUCH_MOTION = 1
        private const val TOUCH_UP = 2
        private const val TOUCH_FRAME = 3
        private const val TOUCH_CANCEL = 4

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
