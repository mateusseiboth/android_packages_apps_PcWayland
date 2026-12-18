package org.lineageos.pcwayland

import android.app.Activity
import android.app.ActivityOptions
import android.content.Context
import android.content.Intent
import android.graphics.Rect
import android.hardware.display.DisplayManager
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.WindowManager
import org.lineageos.pcwayland.core.Bounds
import org.lineageos.pcwayland.core.DaemonResult
import org.lineageos.pcwayland.core.DragIcon
import org.lineageos.pcwayland.core.LaunchDisplays
import org.lineageos.pcwayland.core.TextFieldReport
import org.lineageos.pcwayland.core.WindowPlacement
import org.lineageos.pcwayland.core.WindowRequest

/**
 * Every Linux window the compositor maps, and the Activity showing it. Each xdg_toplevel gets its own
 * task (multi-instance WindowActivity in desktop windowing's freeform mode, with Android's caption). A
 * window that draws its own title bar gets SelfDecoratedWindowActivity: resize edges, no caption.
 * A window with a parent (a dialog) opens from its parent's Activity, on its display, over it.
 */
class WindowHub(private val context: Context) : NativeCompositor.Listener {
    data class Record(
        var title: String,
        var appId: String,
        val width: Int,
        val height: Int,
        val isSelfDecorated: Boolean,
        val parent: Int = 0,
        var activity: WindowActivity? = null,
        // A full screen request that came before the Activity existed (a game asks while it maps).
        var pendingFullscreen: WindowRequest? = null,
        // The display xdg_toplevel.set_fullscreen named, until the full screen request that goes with it is handled.
        var pendingDisplay: Int? = null,
        // Set from a user close until the client answers (unmaps, or opens a dialog of its own, like a save prompt).
        var closeWatch: Runnable? = null,
    )

    /** The Activity a window opens in, and the height of the caption Android draws above it. */
    private data class Frame(val activity: Class<out WindowActivity>, val captionDp: Int)

    private val records = mutableMapOf<Int, Record>()
    private val main = Handler(Looper.getMainLooper())
    private val launches = LaunchDisplays()

    fun recordOf(window: Int): Record? = records[window]

    // The display of the Terminal window that has the focus, null when none has it.
    private var terminalDisplay: Int? = null

    fun onTerminalDisplay(displayId: Int?) {
        terminalDisplay = displayId
    }

    /** A Linux app of [shortcutId] was launched from [displayId]: its window opens there. */
    fun expectLaunchOn(shortcutId: String, displayId: Int) =
        launches.expect(shortcutId, displayId, SystemClock.elapsedRealtime())

    /** The Linux window that has the focus (0 when none): its container is the one the clipboard's files are for. */
    var focusedWindow = 0

    fun focusedHome(): String = homeOf(focusedWindow)

    /** Brings the newest shown window whose app_id [isOfApp] to the front; false when there is none. */
    fun activateNewest(isOfApp: (String) -> Boolean): Boolean {
        val activity = records.values.reversed().firstOrNull { it.activity != null && isOfApp(it.appId) }?.activity ?: return false
        activity.onClientRequest(WindowRequest.ACTIVATE)
        return true
    }

    fun attach(window: Int, activity: WindowActivity) {
        records[window]?.activity = activity
    }

    fun detach(window: Int, activity: WindowActivity) {
        val record = records[window] ?: return
        if (record.activity === activity) record.activity = null
    }

    /**
     * A user close (header button, Alt+F4, taskbar, Overview; frameworks/base hands it to CloseRequestReceiver
     * instead of removing the task): the client is asked to close first, with the window and its task still up.
     * The task finishes when the client unmaps its toplevel (a save prompt that is cancelled costs nothing).
     */
    fun onCloseRequested(taskId: Int) {
        val window = records.entries.firstOrNull { it.value.activity?.taskId == taskId }?.key ?: return
        requestClose(window)
    }

    private fun requestClose(window: Int) {
        val record = records[window] ?: return
        NativeCompositor.nativeClose(window)
        watchClose(window, record)
    }

    // A client that neither unmaps nor opens a dialog in time is offered the "not responding" choice.
    private fun watchClose(window: Int, record: Record) {
        stopWatchingClose(record)
        val watch = Runnable { onCloseUnanswered(window, record) }
        record.closeWatch = watch
        main.postDelayed(watch, UNRESPONSIVE_MS)
    }

    private fun stopWatchingClose(record: Record) {
        record.closeWatch?.let(main::removeCallbacks)
        record.closeWatch = null
    }

    private fun onCloseUnanswered(window: Int, record: Record) {
        record.closeWatch = null
        val activity = record.activity ?: return forceClose(window)
        activity.showNotResponding(onWait = { watchClose(window, record) }, onClose = { forceClose(window) })
    }

    // Close app: pc-containerd ends the app's process (the pid is asked from the compositor first), then the window goes.
    private fun forceClose(window: Int) = NativeCompositor.nativeAskClientPid(window)

    override fun onWindowClientPid(window: Int, pid: Int) {
        val record = records[window]
        if (record == null || pid <= 1) return NativeCompositor.nativeForceClose(window)
        val container = containerOf(record.appId)
        val title = record.title
        val appId = record.appId
        Thread {
            endApp(pid, container, title, appId)
            main.post { NativeCompositor.nativeForceClose(window) }
        }.start()
    }

    // A Wayland app is ended by its pid. The client of an X11 window is xwayland-satellite, which stays: the X11 app
    // is found in its container by the window's title and class (pc-x11-kill reads _NET_WM_PID) and ended there.
    private fun endApp(pid: Int, container: String?, title: String, appId: String) {
        DaemonConnection.withClient { client ->
            val isX11 = (client.kill(pid) as? DaemonResult.Ok)?.value == true
            if (isX11 && container != null) client.exec(container, listOf(X11_KILL, title, appId), emptyMap())
        }
    }

    /**
     * The system removed the task (not a user close: a package update, a stopped user, a desktop limit): the app
     * decides (it may ask to save); a window it keeps comes back.
     */
    fun onRemovedBySystem(window: Int) {
        NativeCompositor.nativeClose(window)
        main.postDelayed({
            val record = records[window]
            if (WindowPlacement.shouldReopen(isClosedByUser = true, isStillMapped = record != null && record.activity == null)) {
                open(window, record!!)
            }
        }, REOPEN_DELAY_MS)
    }

    override fun onWindowMapped(window: Int, title: String, appId: String, parent: Int, width: Int, height: Int, isSelfDecorated: Boolean) {
        val record = Record(title, appId, width, height, isSelfDecorated, parent)
        records[window] = record
        // A dialog of the window being closed (a save prompt) is the client's answer.
        records[parent]?.let { parentRecord ->
            if (parentRecord.closeWatch != null) {
                stopWatchingClose(parentRecord)
                parentRecord.activity?.dismissNotResponding()
            }
        }
        sendContainer(window, appId)
        open(window, record)
    }

    override fun onWindowChanged(window: Int, title: String, appId: String) {
        val record = records[window] ?: return
        record.title = title
        record.appId = appId
        sendContainer(window, appId)
        record.activity?.updateTaskDescription()
    }

    override fun onWindowUnmapped(window: Int) {
        val record = records.remove(window) ?: return
        stopWatchingClose(record)
        record.activity?.finishByClient()
    }

    override fun onWindowRequest(window: Int, request: WindowRequest) {
        val record = records[window] ?: return
        val activity = record.activity
        if (activity != null) return deliver(record, activity, request)
        if (request in FULLSCREEN_REQUESTS) record.pendingFullscreen = request
    }

    override fun onWindowDisplayRequest(window: Int, displayId: Int) {
        records[window]?.pendingDisplay = displayId
    }

    // A full screen request that named an output goes to that display first.
    private fun deliver(record: Record, activity: WindowActivity, request: WindowRequest) {
        val display = record.pendingDisplay.takeIf { request == WindowRequest.FULLSCREEN }
        record.pendingDisplay = null
        activity.moveToDisplay(display) { activity.onClientRequest(request) }
    }

    /** The display a window asked to be full screen on before its Activity existed, once. */
    fun takePendingDisplay(window: Int): Int? {
        val record = records[window] ?: return null
        return record.pendingDisplay.also { record.pendingDisplay = null }
    }

    /** The full screen request a window made before its Activity was up, once. */
    fun takePendingFullscreen(window: Int): WindowRequest? {
        val record = records[window] ?: return null
        return record.pendingFullscreen.also { record.pendingFullscreen = null }
    }

    override fun onWindowDrag(window: Int, edges: Int) {
        records[window]?.activity?.startDrag(edges)
    }

    override fun onWindowSized(window: Int, width: Int, height: Int, frameWidth: Int, frameHeight: Int) {
        records[window]?.activity?.onClientSized(width, height, frameWidth, frameHeight)
    }

    override fun onCursor(window: Int, pixels: IntArray?, width: Int, height: Int, surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int, shape: Int) {
        records[window]?.activity?.view?.setCursor(pixels, width, height, surfaceWidth, surfaceHeight, hotX, hotY, shape)
    }

    override fun onPointerLock(window: Int, isLocked: Boolean) {
        records[window]?.activity?.view?.setPointerLocked(isLocked)
    }

    override fun onTextInput(window: Int, field: TextFieldReport) {
        records[window]?.activity?.view?.onTextInput(field)
    }

    // The window's keys are the screen reader's of the container its app runs in.
    private fun sendContainer(window: Int, appId: String) {
        val container = containerOf(appId) ?: return
        NativeCompositor.nativeSetWindowContainer(window, container.encodeToByteArray())
    }

    /** The container the app a window of [appId] belongs to runs in; null when it is not a known Linux app. */
    fun containerOf(appId: String): String? = AppCatalog(context).containerOfAppId(appId)

    override fun onKeyMonitor(container: String, isReleased: Boolean, state: Int, keysym: Int, unichar: Int, keycode: Int) {
        (context.applicationContext as WaylandApp).a11y.onKey(container, isReleased, state, keysym, unichar, keycode)
    }

    /** TalkBack has nothing to say over [window]: a screen reader of its container reads it. */
    fun isTalkBackQuietFor(window: Int): Boolean {
        val container = containerOf(records[window]?.appId.orEmpty()) ?: return false
        return (context.applicationContext as WaylandApp).a11y.isTalkBackQuietFor(container)
    }

    override fun onDragStart(window: Int, types: List<String>, text: ByteArray?, uriList: ByteArray?, icon: DragIcon?) {
        val activity = records[window]?.activity
        val view = activity?.view ?: return NativeCompositor.nativeDragFailed()
        LinuxDragSource.start(activity, view, text, uriList, icon)
    }

    /** The home of the container the window's app runs in: where the shared storage is for it. */
    fun homeOf(window: Int): String = AppCatalog(context).homeOfAppId(records[window]?.appId.orEmpty())

    override fun onInputPanel(window: Int, isShown: Boolean) {
        records[window]?.activity?.view?.onInputPanel(isShown)
    }

    private fun open(window: Int, record: Record) {
        val parent = records[record.parent]?.activity?.takeUnless { it.isFinishing }
        // A launch from a display wins for a window of its own; a dialog stays with its parent.
        val launchDisplay = if (parent == null) takeLaunchDisplay(record) else null
        val shown = launchDisplay?.let(::contextOn) ?: context
        val density = shown.resources.displayMetrics.density.toDouble()
        val frame = FRAMES.getValue(record.isSelfDecorated)
        val caption = (frame.captionDp * density).toInt()
        val intent = Intent(context, frame.activity)
            .putExtra(WindowActivity.EXTRA_WINDOW, window)
            .setIdentifier(taskIdentifierOf(record))
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_MULTIPLE_TASK or Intent.FLAG_ACTIVITY_NEW_DOCUMENT)
        parent?.let { return openOver(it, intent, record, density, caption) }
        val metrics = shown.getSystemService(WindowManager::class.java).maximumWindowMetrics.bounds
        val b = WindowPlacement.launchBounds(record.width, record.height, density, metrics.width(), metrics.height(), caption)
        val options = ActivityOptions.makeBasic().setLaunchBounds(rectOf(b))
        launchDisplay?.let(options::setLaunchDisplayId)
        context.startActivity(intent, options.toBundle())
    }

    // The display the app's launch came from; else, for an app nobody launched through us, the display of the Terminal
    // window that has the focus (the app was typed there). Only when it still exists.
    private fun takeLaunchDisplay(record: Record): Int? {
        val launched = launches.take(AppCatalog(context).linuxAppOf(record.appId), SystemClock.elapsedRealtime())
        return (launched ?: terminalDisplay)?.takeIf { contextOn(it) != null }
    }

    // A context of the display, for its size and density; null when the display is gone (the window opens as before).
    private fun contextOn(displayId: Int): Context? =
        context.getSystemService(DisplayManager::class.java).getDisplay(displayId)?.let(context::createDisplayContext)

    // Started by the parent's Activity and on its display: the system would otherwise pick the display
    // of whichever Linux window of ours was on top, maybe another monitor than the parent's.
    private fun openOver(parent: Activity, intent: Intent, record: Record, density: Double, caption: Int) {
        val metrics = parent.windowManager
        val b = WindowPlacement.boundsOverParent(
            record.width, record.height, density, boundsOf(metrics.currentWindowMetrics.bounds),
            boundsOf(metrics.maximumWindowMetrics.bounds), caption,
        )
        val options = ActivityOptions.makeBasic().setLaunchBounds(rectOf(b)).setLaunchDisplayId(parent.display.displayId)
        parent.startActivity(intent, options.toBundle())
    }

    // Every window is a task of this package: Launcher3's taskbar tells the Linux apps apart by the
    // identifier of the task's intent (packages/apps/Launcher3, LinuxApps). A dialog without an app_id
    // is of its parent's app.
    private fun taskIdentifierOf(record: Record): String? {
        val appId = record.appId.ifEmpty { records[record.parent]?.appId.orEmpty() }
        return AppCatalog(context).linuxAppOf(appId)?.let { TASK_APP_PREFIX + it }
    }

    private fun rectOf(b: Bounds) = Rect(b.left, b.top, b.right, b.bottom)

    private fun boundsOf(r: Rect) = Bounds(r.left, r.top, r.right, r.bottom)

    companion object {
        private const val REOPEN_DELAY_MS = 1500L
        private const val UNRESPONSIVE_MS = 8000L
        private const val X11_KILL = "/run/pc-x11/bin/pc-x11-kill"
        private val FULLSCREEN_REQUESTS = setOf(WindowRequest.FULLSCREEN, WindowRequest.EXIT_FULLSCREEN)

        /** Launcher3 reads it (LinuxApps.TASK_PREFIX): change both together. */
        private const val TASK_APP_PREFIX = "org.lineageos.pcwayland.app:"
        private val FRAMES = mapOf(
            false to Frame(WindowActivity::class.java, captionDp = 40),
            // The client's own title bar is part of its pixels: the content starts at the task's top.
            true to Frame(SelfDecoratedWindowActivity::class.java, captionDp = 0),
        )
    }
}
