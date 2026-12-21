package org.lineageos.pcwayland

import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.content.res.Configuration
import android.graphics.Point
import android.hardware.display.DisplayManager
import android.os.Bundle
import android.os.OutcomeReceiver
import android.view.KeyEvent
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.KeymapTable
import org.lineageos.pcwayland.core.WindowPlacement
import org.lineageos.pcwayland.core.WindowRequest

/** One Linux window (an xdg_toplevel): its own task, its own caption, the client's pixels inside. */
open class WindowActivity : Activity() {
    var view: WaylandView? = null
        private set
    private var window = 0
    private var isFinishingByClient = false
    private var isFullscreenRequested = false
    // The task really was full screen: leaving it afterwards is Android's doing, not a pending request.
    private var hasEnteredFullscreen = false
    private var isStopped = false
    private var notResponding: AlertDialog? = null
    private var boundsBeforeMaximize: Bounds? = null
    // Keys whose press stayed with Android (isLeftToAndroid): their release stays too.
    private val keysLeftToAndroid = mutableSetOf<Int>()
    private val task = TaskBounds(this)
    private val fit = TaskFit(task, { view }, ::canResize)
    private val hub get() = (application as WaylandApp).windows

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window = intent.getIntExtra(EXTRA_WINDOW, 0)
        if (hub.recordOf(window) == null) {
            finishAndRemoveTask()
            return
        }
        view = WaylandView(this, window).also { setContentView(it) }
        hub.attach(window, this)
        updateTaskDescription()
    }

    override fun onStart() {
        super.onStart()
        isStopped = false
        sendDisplay()
        // Posted: requestFullscreenMode needs the Activity resumed, which is after onStart.
        view?.post { onPendingRequest() }
        sendStates()
    }

    // The display the window is on sets its wl_output and scale; a window dragged to another monitor moves along.
    override fun onMovedToDisplay(displayId: Int, config: Configuration) {
        super.onMovedToDisplay(displayId, config)
        NativeCompositor.nativeSetWindowDisplay(window, displayId)
    }

    // A Linux screen reader of the window's container reads it: the window announces itself once (Android says
    // its title when it opens) and its content is not a node TalkBack would read again.
    private fun setTalkBackQuiet() {
        val isQuiet = hub.isTalkBackQuietFor(window)
        view?.importantForAccessibility =
            if (isQuiet) View.IMPORTANT_FOR_ACCESSIBILITY_NO else View.IMPORTANT_FOR_ACCESSIBILITY_AUTO
    }

    private fun sendDisplay() {
        val id = runCatching { display.displayId }.getOrNull() ?: return
        NativeCompositor.nativeSetWindowDisplay(window, id)
    }

    override fun onStop() {
        isStopped = true
        sendStates()
        super.onStop()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        // Before the focus: the Linux app that gets it is offered the clip that is current now.
        if (hasFocus) hub.focusedWindow = window
        if (hasFocus) setTalkBackQuiet()
        if (hasFocus) (application as WaylandApp).clipboard.sync()
        NativeCompositor.nativeFocus(window, hasFocus)
        if (hasFocus) view?.requestFocus()
    }

    override fun onMultiWindowModeChanged(isInMultiWindowMode: Boolean, newConfig: Configuration) {
        super.onMultiWindowModeChanged(isInMultiWindowMode, newConfig)
        if (isInMultiWindowMode && hasEnteredFullscreen) leaveFullscreen()
        sendStates()
    }

    // A new size may fill the display without its bars: the client's maximized state follows it.
    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        sendDisplay()
        sendStates()
    }

    override fun onDestroy() {
        dismissNotResponding()
        fit.stop()
        hub.detach(window, this)
        if (isFinishing && !isFinishingByClient && window != 0) hub.onRemovedBySystem(window)
        super.onDestroy()
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean = sendKey(event, true) || super.onKeyDown(keyCode, event)

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean = sendKey(event, false) || super.onKeyUp(keyCode, event)

    fun updateTaskDescription() {
        val record = hub.recordOf(window) ?: return
        val label = record.title.ifEmpty { record.appId }
        val icon = AppCatalog(this).bitmapForAppId(record.appId)
        @Suppress("DEPRECATION")
        setTaskDescription(ActivityManager.TaskDescription(label, icon))
    }

    /** The client did not answer a close in time: Close app ends it, Wait asks again later. */
    fun showNotResponding(onWait: () -> Unit, onClose: () -> Unit) {
        if (isFinishing || isDestroyed) return
        dismissNotResponding()
        notResponding = AlertDialog.Builder(this, R.style.Theme_PcWayland_GlassDialog)
            .setTitle(getString(R.string.not_responding_title, hub.recordOf(window)?.title.orEmpty()))
            .setPositiveButton(R.string.not_responding_close) { _, _ -> onClose() }
            .setNegativeButton(R.string.not_responding_wait) { _, _ -> onWait() }
            .setOnCancelListener { onWait() }
            .show()
    }

    fun dismissNotResponding() {
        notResponding?.dismiss()
        notResponding = null
    }

    fun finishByClient() {
        isFinishingByClient = true
        finishAndRemoveTask()
    }

    fun onClientRequest(request: WindowRequest) {
        val handlers = mapOf(
            WindowRequest.FULLSCREEN to { setFullscreen(true) },
            WindowRequest.EXIT_FULLSCREEN to { setFullscreen(false) },
            WindowRequest.MINIMIZE to { moveTaskToBack(true); Unit },
            WindowRequest.MAXIMIZE to ::maximize,
            WindowRequest.EXIT_MAXIMIZE to ::restore,
            // xdg_activation_v1: an X11 window (through xwayland-satellite) or an app asked for focus.
            WindowRequest.ACTIVATE to ::moveTaskToFront,
        )
        handlers.getValue(request)()
    }

    // What the client asked while its Activity was not up yet: the display set_fullscreen named, then the request.
    private fun onPendingRequest() {
        val display = hub.takePendingDisplay(window)
        hub.takePendingFullscreen(window)?.let { request -> moveToDisplay(display) { onClientRequest(request) } }
    }

    /** Moves the task to [displayId] (centered, two thirds of it); [then] runs once it is there, at once when it already is. */
    fun moveToDisplay(displayId: Int?, then: () -> Unit) {
        if (displayId == null || displayId == task.displayId()) return then()
        val target = getSystemService(DisplayManager::class.java).getDisplay(displayId) ?: return then()
        val size = Point().also { target.getRealSize(it) }
        task.moveTo(WindowPlacement.launchBounds(0, 0, 1.0, size.x, size.y, 0), displayId, then)
    }

    /** The client settled on [width] x [height] pixels in a window of [frameWidth] x [frameHeight]. */
    fun onClientSized(width: Int, height: Int, frameWidth: Int, frameHeight: Int) =
        fit.onSized(width, height, frameWidth, frameHeight)

    /** The client's own title bar moves or resizes the window (xdg_toplevel.move and resize). */
    fun startDrag(edges: Int) {
        view?.startDrag(edges, task)
    }

    // A freeform window fills the display but its bars, as the caption's maximize button does.
    private fun maximize() {
        if (!isInMultiWindowMode || task.isMaximized()) return sendStates()
        boundsBeforeMaximize = task.current()
        task.moveTo(task.stable(), then = ::sendStates)
    }

    private fun restore() {
        if (!task.isMaximized()) return sendStates()
        val display = task.display()
        val bounds = boundsBeforeMaximize
            ?: WindowPlacement.launchBounds(0, 0, 1.0, display.right - display.left, display.bottom - display.top, 0)
        boundsBeforeMaximize = null
        task.moveTo(bounds, then = ::sendStates)
    }

    private fun moveTaskToFront() {
        getSystemService(ActivityManager::class.java).appTasks.firstOrNull { it.taskInfo?.taskId == taskId }?.moveToFront()
    }

    // Android took the task out of full screen (immersive exit, maximize, restore): the client hears it through
    // the next configure, which no longer carries the state.
    private fun leaveFullscreen() {
        hasEnteredFullscreen = false
        isFullscreenRequested = false
        setSystemBarsHidden(false)
    }

    private fun setFullscreen(isOn: Boolean) {
        isFullscreenRequested = isOn
        if (!isOn) hasEnteredFullscreen = false
        setSystemBarsHidden(isOn)
        val mode = if (isOn) FULLSCREEN_MODE_REQUEST_ENTER else FULLSCREEN_MODE_REQUEST_EXIT
        requestFullscreenMode(mode, object : OutcomeReceiver<Void, Throwable> {
            override fun onResult(result: Void?) = sendStates()
            override fun onError(error: Throwable) {
                if (isOn && isInMultiWindowMode) leaveFullscreen()
                sendStates()
            }
        })
    }

    // A game in full screen hides the status bar and the taskbar, like an Android app that goes immersive;
    // a swipe from the edge brings them back for a moment. (`window` here is the Wayland window.)
    private fun setSystemBarsHidden(isHidden: Boolean) {
        val bars = getWindow().insetsController ?: return
        bars.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        if (isHidden) bars.hide(WindowInsets.Type.systemBars()) else bars.show(WindowInsets.Type.systemBars())
    }

    // A freeform window the person can resize: a maximized or full screen one has the size it must.
    private fun canResize() = isInMultiWindowMode && !isFullscreenRequested && !task.isMaximized()

    private fun sendStates() {
        val isFullscreen = isFullscreenRequested && !isInMultiWindowMode
        if (isFullscreen) hasEnteredFullscreen = true
        val isMaximized = (!isInMultiWindowMode && !isFullscreen) || task.isMaximized()
        NativeCompositor.nativeStates(window, isMaximized, isFullscreen, isStopped)
    }

    // Key repeats come from the client (wl_keyboard.repeat_info); system keys stay with Android, and so do the
    // keys Android acts on only when the focused window leaves them unhandled (ANDROID_KEYS).
    private fun sendKey(event: KeyEvent, isPressed: Boolean): Boolean {
        if (event.isSystem || event.keyCode in ANDROID_KEYS || window == 0) return false
        if (isLeftToAndroid(event, isPressed)) return false
        val keyName = KeyEvent.keyCodeToString(event.keyCode).removePrefix("KEYCODE_")
        val code = KeymapTable.evdevCodeOf(event.scanCode, keyName, (application as WaylandApp).keyboards.layout) ?: return false
        if (isPressed && event.repeatCount > 0) return true
        NativeCompositor.nativeKey(window, code, isPressed, event.eventTime)
        return true
    }

    /**
     * Ctrl+Space (with Shift, the previous language) is Android's language switch, and KeyGestureController
     * runs it in its unhandled stage only: a Linux window that sent it to its client kept the language from
     * changing (#468). The window leaves it to Android, press and release; the new layout reaches the client
     * as a new keymap (KeyboardLayouts).
     */
    private fun isLeftToAndroid(event: KeyEvent, isPressed: Boolean): Boolean {
        if (!isPressed) return keysLeftToAndroid.remove(event.keyCode)
        if (!isLanguageSwitch(event)) return false
        keysLeftToAndroid.add(event.keyCode)
        return true
    }

    private fun isLanguageSwitch(event: KeyEvent) = event.keyCode == KeyEvent.KEYCODE_SPACE &&
        KeyEvent.metaStateHasModifiers(event.metaState and KeyEvent.META_SHIFT_MASK.inv(), KeyEvent.META_CTRL_ON)

    companion object {
        const val EXTRA_WINDOW = "org.lineageos.pcwayland.extra.WINDOW"

        // Print Screen is Android's screenshot: KeyGestureController takes it after the app (its unhandled
        // stage), so a Linux window that passed it on to its client left the screenshot key dead (#476).
        private val ANDROID_KEYS = setOf(KeyEvent.KEYCODE_SYSRQ)
    }
}
