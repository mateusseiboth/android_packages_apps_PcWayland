package org.lineageos.pcwayland

import android.os.Handler
import android.os.Looper
import android.view.SurfaceControl
import org.lineageos.pcwayland.core.CursorRect
import org.lineageos.pcwayland.core.DragIcon
import org.lineageos.pcwayland.core.ImeEdit
import org.lineageos.pcwayland.core.TextFieldReport
import org.lineageos.pcwayland.core.TrayIcon
import org.lineageos.pcwayland.core.TrayIconFormat
import org.lineageos.pcwayland.core.TrayItem
import org.lineageos.pcwayland.core.TrayMenuEntry
import org.lineageos.pcwayland.core.TrayStatus
import org.lineageos.pcwayland.core.WindowRequest

/**
 * The compositor in libpcwayland_jni. The native side runs its own thread: these calls only queue work
 * there. Its callbacks arrive on that thread and are moved to the main thread for [listener].
 */
object NativeCompositor {
    interface Listener {
        fun onWindowMapped(window: Int, title: String, appId: String, parent: Int, width: Int, height: Int, isSelfDecorated: Boolean)
        fun onWindowChanged(window: Int, title: String, appId: String)
        fun onWindowUnmapped(window: Int)
        // The host pid of the window's client, asked with nativeAskClientPid (0 when unknown).
        fun onWindowClientPid(window: Int, pid: Int)
        // The window nativeAskHandleWindow's [ticket] asked for (0: no window has that xdg-foreign handle).
        fun onHandleWindow(ticket: Int, window: Int) {}
        fun onWindowRequest(window: Int, request: WindowRequest)
        // xdg_toplevel.set_fullscreen named the output of Android display [displayId]: the window goes there.
        fun onWindowDisplayRequest(window: Int, displayId: Int) {}
        fun onWindowDrag(window: Int, edges: Int)
        // The size (pixels) the client settled on in a window of frameWidth x frameHeight pixels; the
        // same size when it fills the window.
        fun onWindowSized(window: Int, width: Int, height: Int, frameWidth: Int, frameHeight: Int)
        // A cursor image of width x height pixels shown at surfaceWidth x surfaceHeight logical, hotspot logical,
        // or (shape not 0) the wp_cursor_shape_device_v1.shape the client asked for, which has no image.
        fun onCursor(window: Int, pixels: IntArray?, width: Int, height: Int, surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int, shape: Int)
        fun onPointerLock(window: Int, isLocked: Boolean)
        // xdg_toplevel_icon_v1: the icon the app gave the window (a name, and the pixels of its largest buffer, ARGB,
        // [size] on a side), or neither when it took it back.
        fun onWindowIcon(window: Int, name: String, pixels: IntArray?, size: Int) {}
        // zwp_keyboard_shortcuts_inhibitor_v1: the window keeps the system's shortcuts while [isCaptured].
        fun onKeyboardCapture(window: Int, isCaptured: Boolean) {}
        // The text field of the window's focused surface changed (zwp_text_input_v3), and the client asked
        // for the on-screen keyboard to show or hide.
        fun onTextInput(window: Int, field: TextFieldReport) {}
        fun onInputPanel(window: Int, isShown: Boolean) {}
        // A surface of the window holds a zwp_idle_inhibitor_v1 (a video is playing): the screen stays on.
        fun onWindowIdleInhibit(window: Int, isInhibited: Boolean) {}

        // A Linux app started a drag in the window: [types] it offers (Wayland MIME types), and the text and
        // the file list (text/uri-list) it gave, which an Android app that takes the drop receives.
        // [icon] is the surface the app drew for the drag, when it gave one.
        fun onDragStart(window: Int, types: List<String>, text: ByteArray?, uriList: ByteArray?, icon: DragIcon?) {}

        // A key the container's screen reader grabbed (org.freedesktop.a11y.KeyboardMonitor): the focused app did
        // not get it. [state] is X11's modifier bits, [keycode] the evdev code plus 8.
        fun onKeyMonitor(container: String, isReleased: Boolean, state: Int, keysym: Int, unichar: Int, keycode: Int) {}
    }

    @Volatile
    var listener: Listener? = null

    /** The tray icons of the containers' apps (pc_tray_v1), on the main thread. */
    interface TrayListener {
        fun onTrayItem(item: TrayItem)
        fun onTrayItemRemoved(id: Int)
    }

    @Volatile
    var trayListener: TrayListener? = null

    /** What the person did with a tray icon; the codes index the native side's kTrayActions. */
    enum class TrayAction(val code: Int) {
        Activate(0), SecondaryActivate(1), ContextMenu(2), ScrollVertical(3), ScrollHorizontal(4),
        MenuOpened(5), MenuClicked(6),
    }

    /** What the clipboard carries; the codes are the native side's ClipKind. */
    enum class ClipKind(val code: Int) {
        Text(0), Image(1), Files(2), Html(3), ImageJpeg(4), ImageWebp(5), ImageGif(6);

        companion object {
            fun of(code: Int) = entries.firstOrNull { it.code == code }
        }
    }

    /** A Linux app copied something (text as UTF-8, a picture as its own file bytes, HTML packed by ClipHtml), on the main thread. */
    fun interface ClipboardListener {
        fun onClipboard(kind: ClipKind, data: ByteArray)
    }

    @Volatile
    var clipboardListener: ClipboardListener? = null

    /**
     * Where a window's popups shown over display [displayId] are, on the main thread: [rects] in its overlay's pixels
     * (x, y, width, height each; empty when it shows none), [hasGrab] while one of them holds a grab.
     */
    fun interface PopupListener {
        fun onPopupArea(window: Int, displayId: Int, rects: IntArray, hasGrab: Boolean)
    }

    @Volatile
    var popupListener: PopupListener? = null

    private val main = Handler(Looper.getMainLooper())

    init {
        System.loadLibrary("pcwayland_jni")
    }

    private fun onMain(block: Listener.() -> Unit) {
        main.post { listener?.block() }
    }

    @JvmStatic
    fun onWindowMapped(window: Int, title: ByteArray, appId: ByteArray, parent: Int, width: Int, height: Int, isSelfDecorated: Boolean) =
        onMain { onWindowMapped(window, title.decodeToString(), appId.decodeToString(), parent, width, height, isSelfDecorated) }

    @JvmStatic
    fun onWindowChanged(window: Int, title: ByteArray, appId: ByteArray) =
        onMain { onWindowChanged(window, title.decodeToString(), appId.decodeToString()) }

    @JvmStatic
    fun onWindowUnmapped(window: Int) = onMain { onWindowUnmapped(window) }

    @JvmStatic
    fun onWindowClientPid(window: Int, pid: Int) = onMain { onWindowClientPid(window, pid) }

    @JvmStatic
    fun onHandleWindow(ticket: Int, window: Int) = onMain { onHandleWindow(ticket, window) }

    @JvmStatic
    fun onWindowRequest(window: Int, request: Int) {
        val known = WindowRequest.of(request) ?: return
        onMain { onWindowRequest(window, known) }
    }

    @JvmStatic
    fun onWindowDisplayRequest(window: Int, displayId: Int) = onMain { onWindowDisplayRequest(window, displayId) }

    @JvmStatic
    fun onWindowDrag(window: Int, edges: Int) = onMain { onWindowDrag(window, edges) }

    @JvmStatic
    fun onWindowSized(window: Int, width: Int, height: Int, frameWidth: Int, frameHeight: Int) =
        onMain { onWindowSized(window, width, height, frameWidth, frameHeight) }

    @JvmStatic
    fun onCursor(window: Int, pixels: IntArray?, width: Int, height: Int, surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int, shape: Int) =
        onMain { onCursor(window, pixels, width, height, surfaceWidth, surfaceHeight, hotX, hotY, shape) }

    @JvmStatic
    fun onPointerLock(window: Int, isLocked: Boolean) = onMain { onPointerLock(window, isLocked) }

    @JvmStatic
    fun onWindowIcon(window: Int, name: ByteArray, pixels: IntArray?, size: Int) =
        onMain { onWindowIcon(window, name.decodeToString(), pixels, size) }

    @JvmStatic
    fun onKeyboardCapture(window: Int, isCaptured: Boolean) = onMain { onKeyboardCapture(window, isCaptured) }

    /** The cursor rectangle is in window pixels, width -1 when the client sends none. */
    @JvmStatic
    fun onTextInput(
        window: Int, isEnabled: Boolean, hint: Int, purpose: Int, surrounding: ByteArray?, cursor: Int, anchor: Int,
        x: Int, y: Int, width: Int, height: Int, canSubmit: Boolean, isChangedOutside: Boolean, isNewField: Boolean,
    ) {
        val rect = CursorRect(x, y, width, height).takeIf { width >= 0 && height >= 0 }
        val field = TextFieldReport(isEnabled, hint, purpose, surrounding, cursor, anchor, rect, canSubmit, isChangedOutside, isNewField)
        onMain { onTextInput(window, field) }
    }

    @JvmStatic
    fun onInputPanel(window: Int, isShown: Boolean) = onMain { onInputPanel(window, isShown) }

    @JvmStatic
    fun onWindowIdleInhibit(window: Int, isInhibited: Boolean) = onMain { onWindowIdleInhibit(window, isInhibited) }

    @JvmStatic
    fun onKeyMonitor(container: ByteArray, isReleased: Boolean, state: Int, keysym: Int, unichar: Int, keycode: Int) =
        onMain { onKeyMonitor(container.decodeToString(), isReleased, state, keysym, unichar, keycode) }

    /** The types come as one string, one per line. */
    @JvmStatic
    fun onDragStart(
        window: Int, types: ByteArray, text: ByteArray?, uriList: ByteArray?, pixels: IntArray?, width: Int, height: Int,
        surfaceWidth: Int, surfaceHeight: Int, hotX: Int, hotY: Int, density: Float,
    ) {
        val icon = pixels?.let { DragIcon(it, width, height, surfaceWidth, surfaceHeight, hotX, hotY, density) }
        onMain { onDragStart(window, types.decodeToString().lines().filter { it.isNotEmpty() }, text, uriList, icon) }
    }

    /**
     * An Android drag over [window] at ([x], [y]) pixels. [types] are what the drag offers the Linux apps
     * (DragOffer.waylandTypesOf), none during a Linux app's own drag.
     */
    fun sendDragOver(window: Int, x: Float, y: Float, types: List<String>) =
        nativeDragOver(window, x, y, types.joinToString("\n").encodeToByteArray())

    /** The drop, with the text and the file list (text/uri-list) the drag carried; null when it carried none. */
    fun sendDragDrop(window: Int, x: Float, y: Float, text: ByteArray?, uriList: ByteArray?) =
        nativeDragDrop(window, x, y, text, uriList)

    /** One step of Android's input method for [window]'s text field. */
    fun sendImeEdit(window: Int, edit: ImeEdit) = nativeImeEdit(
        window, edit.preedit?.encodeToByteArray(), edit.preeditCursor, edit.preeditCursor, edit.commit.encodeToByteArray(),
        edit.deleteBefore, edit.deleteAfter, edit.isSubmit, edit.keysBefore, edit.keysAfter,
    )

    @JvmStatic
    fun onTrayItem(
        id: Int, title: ByteArray, tooltip: ByteArray, status: Int, isMenu: Boolean, iconFormat: Int,
        iconWidth: Int, iconHeight: Int, icon: ByteArray, menuIds: IntArray, menuParents: IntArray,
        menuFlags: IntArray, menuLabels: ByteArray,
    ) {
        val item = TrayItem(
            id = id,
            title = title.decodeToString(),
            tooltip = tooltip.decodeToString(),
            status = TrayStatus.of(status),
            isMenu = isMenu,
            icon = TrayIcon(TrayIconFormat.of(iconFormat), iconWidth, iconHeight, icon),
            menu = TrayMenuEntry.treeOf(menuIds, menuParents, menuFlags, menuLabels),
        )
        main.post { trayListener?.onTrayItem(item) }
    }

    @JvmStatic
    fun onTrayItemRemoved(id: Int) {
        main.post { trayListener?.onTrayItemRemoved(id) }
    }

    @JvmStatic
    fun onClipboard(kind: Int, data: ByteArray) {
        val known = ClipKind.of(kind) ?: return
        main.post { clipboardListener?.onClipboard(known, data) }
    }

    @JvmStatic
    fun onPopupArea(window: Int, displayId: Int, rects: IntArray, hasGrab: Boolean) {
        main.post { popupListener?.onPopupArea(window, displayId, rects, hasGrab) }
    }

    fun setClip(kind: ClipKind, data: ByteArray) = nativeSetClip(kind.code, data)

    fun sendTrayAction(id: Int, action: TrayAction, argument: Int = 0) = nativeTrayAction(id, action.code, argument)

    /** Null when serving, else why the socket could not be opened (for the log). */
    @JvmStatic
    external fun nativeStart(
        socketRoot: String, user: Int, density: Float, displayWidth: Int, displayHeight: Int,
        refreshMilliHz: Int, renderNode: String, repeatRate: Int, repeatDelayMs: Int,
    ): String?

    @JvmStatic external fun nativeStop()
    @JvmStatic external fun nativeAttach(window: Int, surfaceControl: SurfaceControl, width: Int, height: Int)
    @JvmStatic external fun nativeResize(window: Int, width: Int, height: Int)
    @JvmStatic external fun nativeDetach(window: Int)

    /** The popup overlay of display [displayId] (PopupOverlay): popups shown outside their window go in its layer. */
    @JvmStatic external fun nativeAttachOverlay(displayId: Int, surfaceControl: SurfaceControl)
    @JvmStatic external fun nativeDetachOverlay(displayId: Int)

    /**
     * Where [window]'s content is in the overlay of display [displayId] ([x], [y]), and that display's work area
     * relative to the content, all in pixels.
     */
    @JvmStatic external fun nativeSetPopupPlace(
        window: Int, displayId: Int, x: Int, y: Int, workLeft: Int, workTop: Int, workRight: Int, workBottom: Int,
    )
    @JvmStatic external fun nativeFocus(window: Int, isFocused: Boolean)

    /** The system took the window's keyboard capture back: the client's shortcuts inhibitor goes inactive. */
    @JvmStatic external fun nativeKeyboardCaptureEnded(window: Int)
    @JvmStatic external fun nativeStates(window: Int, isMaximized: Boolean, isFullscreen: Boolean, isSuspended: Boolean)
    @JvmStatic external fun nativeClose(window: Int)
    @JvmStatic external fun nativeForceClose(window: Int)
    @JvmStatic external fun nativeAskClientPid(window: Int)
    @JvmStatic external fun nativeAskHandleWindow(ticket: Int, handle: String)
    @JvmStatic external fun nativeMotion(window: Int, x: Float, y: Float, timeMs: Long)
    @JvmStatic external fun nativeButton(window: Int, button: Int, isPressed: Boolean, timeMs: Long)
    @JvmStatic external fun nativeAxis(window: Int, axis: Int, value: Float, value120: Int, source: Int, timeMs: Long)
    @JvmStatic external fun nativeScrollStop(window: Int, source: Int, timeMs: Long)
    @JvmStatic external fun nativeLeave(window: Int)
    @JvmStatic external fun nativeRelative(window: Int, dx: Float, dy: Float, dxRaw: Float, dyRaw: Float, timeUs: Long)
    @JvmStatic external fun nativeKey(window: Int, code: Int, isPressed: Boolean, timeMs: Long)
    @JvmStatic external fun nativeSetKeymap(table: IntArray)
    @JvmStatic external fun nativeSetDensity(density: Float)

    /** Android's keyboard repeat changed: keys per second (0: none) and the delay before the first repeat, in ms. */
    @JvmStatic external fun nativeSetKeyRepeat(rate: Int, delayMs: Int)

    /** One Android display, added or changed: pixels, density, refresh rate and where it sits among the others in dp. */
    @JvmStatic external fun nativeSetDisplay(
        id: Int, widthPx: Int, heightPx: Int, density: Float, refreshMilliHz: Int, leftDp: Int, topDp: Int,
        workWidthPx: Int, workHeightPx: Int,
    )
    @JvmStatic external fun nativeRemoveDisplay(id: Int)

    /** The display [window]'s Activity is on: its wl_output, scale and size follow. */
    @JvmStatic external fun nativeSetWindowDisplay(window: Int, display: Int)

    /** Android draws the title bar of every window opened from now on, whatever its client prefers ([TitleBarSync]). */
    @JvmStatic external fun nativeSetAlwaysServerSide(isAlwaysServerSide: Boolean)
    @JvmStatic external fun nativeTrayAction(item: Int, action: Int, argument: Int)
    @JvmStatic external fun nativeSetClip(kind: Int, data: ByteArray)

    /** A touch screen finger; [action] is one of WaylandView's TOUCH_* codes (FRAME ends a sample). */
    @JvmStatic external fun nativeTouch(window: Int, action: Int, id: Int, x: Float, y: Float, timeMs: Long)

    /** zwp_pointer_gestures_v1; [kind] is one of TouchpadGestures' KIND_* codes. */
    @JvmStatic external fun nativeGestureBegin(window: Int, kind: Int, fingers: Int, timeMs: Long)
    @JvmStatic external fun nativeGestureUpdate(window: Int, kind: Int, dx: Float, dy: Float, scale: Float, rotation: Float, timeMs: Long)
    @JvmStatic external fun nativeGestureEnd(window: Int, kind: Int, isCancelled: Boolean, timeMs: Long)

    /** A pen sample (StylusMapping's TOOL_* and TOOL_BUTTON_* codes), and its leaving the window. */
    @JvmStatic external fun nativeTool(
        window: Int, tool: Int, x: Float, y: Float, isDown: Boolean, pressure: Float, distance: Float,
        tiltX: Float, tiltY: Float, buttons: Int, timeMs: Long,
    )
    @JvmStatic external fun nativeToolOut(window: Int, tool: Int, timeMs: Long)

    /** What Android has: the seat offers touch and tablets only when it does. */
    @JvmStatic external fun nativeSetInputDevices(hasTouchScreen: Boolean, hasStylus: Boolean)

    /** An xdg_activation_v1 token made here (a click on a Linux notification), good once, as the compositor's. */
    @JvmStatic external fun nativeAddActivationToken(token: String)

    /** The container [window]'s app runs in (UTF-8): the one whose screen reader sees the window's keys first. */
    @JvmStatic external fun nativeSetWindowContainer(window: Int, container: ByteArray)

    /** What [container]'s screen reader grabbed: all keys, or modifiers (keysyms) and (keysym, modifiers) pairs; none clears it. */
    @JvmStatic external fun nativeSetKeyGrabs(container: ByteArray, isAllKeys: Boolean, isWatching: Boolean, modifiers: IntArray, keystrokes: IntArray)

    /**
     * Remote control: a key of [source] (a RemoteDesktop session) for the focused Linux window, pressed only when its
     * app runs in [container] (UTF-8). [value] is an X keysym when [isKeysym], else an evdev code.
     */
    @JvmStatic external fun nativeInjectKey(container: ByteArray, source: Long, value: Int, isKeysym: Boolean, isPressed: Boolean)

    /** Lets go of every key [source] still holds. */
    @JvmStatic external fun nativeReleaseInjected(source: Long)

    @JvmStatic external fun nativeDragOver(window: Int, x: Float, y: Float, types: ByteArray)
    @JvmStatic external fun nativeDragLeave()
    @JvmStatic external fun nativeDragDrop(window: Int, x: Float, y: Float, text: ByteArray?, uriList: ByteArray?)

    /** Every Linux window gets the end of an Android drag; [isDropped] when some target took the drop. */
    @JvmStatic external fun nativeDragEnd(isDropped: Boolean)

    /** Android could not start the drag a Linux app asked for. */
    @JvmStatic external fun nativeDragFailed()

    /**
     * zwp_text_input_v3 events and a done: a null [preedit] hides it; offsets and lengths are UTF-8 bytes. The
     * [keysBefore] Backspaces and [keysAfter] Deletes reach the client first, and the rest once it has read them.
     */
    @JvmStatic external fun nativeImeEdit(
        window: Int, preedit: ByteArray?, cursorBegin: Int, cursorEnd: Int, commit: ByteArray, deleteBefore: Int,
        deleteAfter: Int, isSubmit: Boolean, keysBefore: Int, keysAfter: Int,
    )
}
