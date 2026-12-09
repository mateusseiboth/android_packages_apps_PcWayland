package org.lineageos.pcwayland

import android.view.MotionEvent

/**
 * A touchpad's pinch and multi-finger swipe, which Android gives as fake fingers around the pointer, as
 * zwp_pointer_gestures_v1 gestures of [window]. A gesture begins with its first motion, once every finger
 * is down, and ends with the last finger's release (cancelled by ACTION_CANCEL). Distances are the moves
 * of the fingers' centre, in window pixels.
 */
class TouchpadGestures(private val window: Int) {
    private class Sample(val x: Float, val y: Float, val timeMs: Long, val scaleFactor: Float)

    private var active = NONE
    private var lastX = 0f
    private var lastY = 0f
    private var scale = 1.0

    fun onPinch(event: MotionEvent): Boolean = onGesture(event, KIND_PINCH)

    // Android sends these only to trusted windows (the system's navigation gestures), so they seldom
    // reach a Linux window.
    fun onSwipe(event: MotionEvent): Boolean = onGesture(event, KIND_SWIPE)

    /** A two-finger scroll began: fingers rest on the touchpad (GTK stops its kinetic scrolling). */
    fun holdBegin(timeMs: Long) {
        end(timeMs, isCancelled = true)
        active = KIND_HOLD
        NativeCompositor.nativeGestureBegin(window, KIND_HOLD, HOLD_FINGERS, timeMs)
    }

    /** The scroll moved (the hold became a scroll: cancelled), or the fingers left. */
    fun holdEnd(timeMs: Long, isCancelled: Boolean) {
        if (active != KIND_HOLD) return
        end(timeMs, isCancelled)
    }

    private fun onGesture(event: MotionEvent, kind: Int): Boolean {
        val steps = mapOf<Int, (MotionEvent) -> Unit>(
            MotionEvent.ACTION_DOWN to ::rememberCentre,
            MotionEvent.ACTION_POINTER_DOWN to ::rememberCentre,
            MotionEvent.ACTION_MOVE to { move(it, kind) },
            MotionEvent.ACTION_UP to { end(it.eventTime, isCancelled = false) },
            MotionEvent.ACTION_CANCEL to { end(it.eventTime, isCancelled = true) },
        )
        steps[event.actionMasked]?.invoke(event)
        return true
    }

    private fun rememberCentre(event: MotionEvent) {
        val centre = samplesOf(event).last()
        lastX = centre.x
        lastY = centre.y
    }

    private fun move(event: MotionEvent, kind: Int) {
        if (active != kind) begin(event, kind)
        for (sample in samplesOf(event)) {
            scale *= sample.scaleFactor.takeIf { kind == KIND_PINCH && it > 0f } ?: 1f
            NativeCompositor.nativeGestureUpdate(window, kind, sample.x - lastX, sample.y - lastY, scale.toFloat(), 0f, sample.timeMs)
            lastX = sample.x
            lastY = sample.y
        }
    }

    private fun begin(event: MotionEvent, kind: Int) {
        end(event.eventTime, isCancelled = true)
        active = kind
        scale = 1.0
        val counted = event.getAxisValue(MotionEvent.AXIS_GESTURE_SWIPE_FINGER_COUNT).toInt()
        val fingers = counted.takeIf { kind == KIND_SWIPE && it > 0 } ?: event.pointerCount
        NativeCompositor.nativeGestureBegin(window, kind, fingers, event.eventTime)
    }

    private fun end(timeMs: Long, isCancelled: Boolean) {
        if (active == NONE) return
        NativeCompositor.nativeGestureEnd(window, active, isCancelled, timeMs)
        active = NONE
    }

    // The batched samples count too: the scale factor is relative to the previous sample.
    private fun samplesOf(event: MotionEvent): List<Sample> {
        val pointers = 0 until event.pointerCount
        val history = (0 until event.historySize).map { h ->
            Sample(
                pointers.map { event.getHistoricalX(it, h) }.average().toFloat(),
                pointers.map { event.getHistoricalY(it, h) }.average().toFloat(),
                event.getHistoricalEventTime(h),
                event.getHistoricalAxisValue(MotionEvent.AXIS_GESTURE_PINCH_SCALE_FACTOR, h),
            )
        }
        val current = Sample(
            pointers.map { event.getX(it) }.average().toFloat(),
            pointers.map { event.getY(it) }.average().toFloat(),
            event.eventTime,
            event.getAxisValue(MotionEvent.AXIS_GESTURE_PINCH_SCALE_FACTOR),
        )
        return history + current
    }

    companion object {
        // The native side's GestureKind.
        const val KIND_SWIPE = 0
        const val KIND_PINCH = 1
        const val KIND_HOLD = 2
        private const val NONE = -1
        private const val HOLD_FINGERS = 2
    }
}
