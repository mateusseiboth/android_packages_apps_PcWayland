package org.lineageos.pcwayland

import android.app.UiModeManager
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.provider.DocumentsContract
import android.system.Os
import android.util.Log
import android.view.Display
import android.view.WindowManagerGlobal
import android.widget.Toast
import android.window.ScreenCaptureInternal
import org.lineageos.pcwayland.core.AndroidSettings
import org.lineageos.pcwayland.core.BridgeMessage
import org.lineageos.pcwayland.core.Portal
import org.lineageos.pcwayland.core.PortalAppearance
import org.lineageos.pcwayland.core.PortalFiles
import org.lineageos.pcwayland.core.PortalReplies
import org.lineageos.pcwayland.core.PortalRequest
import org.lineageos.pcwayland.core.ShortcutBinding
import java.io.File
import java.io.FileDescriptor
import java.io.FileOutputStream
import java.security.SecureRandom
import java.time.LocalDateTime
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import kotlin.reflect.KClass

/**
 * The containers' xdg-desktop-portal backend in Android (the bridge's "portal" service, BRIDGE.md; pc-portal
 * in the containers): the document picker, permission questions and printing through [PortalActivity],
 * screenshots of the screen into the shared home, screen casts ([ScreenCastSession], once the person agrees in
 * [PortalActivity]), wake locks while a Linux app inhibits idle or suspend, global shortcuts ([LinuxShortcuts]),
 * typing for an app into the focused Linux window ([LinuxRemoteInput]), both once the person agrees, and Android's look
 * for the Settings portal.
 */
class LinuxPortal(private val app: WaylandApp) : BridgeHandler {
    /**
     * A request the person answers in [PortalActivity]; [printFile] is the PDF of a print request, [shortcutPlan] what a
     * bind request asks for.
     */
    class Waiting(
        val peer: BridgePeer,
        val request: PortalRequest,
        val printFile: File? = null,
        val shortcutPlan: LinuxShortcuts.Plan? = null,
    )

    override val service = Portal.SERVICE

    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val random = SecureRandom()
    private val files by lazy { FileBridge(app) }
    private val peers = ConcurrentHashMap.newKeySet<BridgePeer>()
    private val waiting = ConcurrentHashMap<String, Waiting>()
    private val wakeLocks = ConcurrentHashMap<Pair<BridgePeer, Long>, PowerManager.WakeLock>()
    private val casts = ConcurrentHashMap<Pair<BridgePeer, Long>, ScreenCastSession>()

    @Volatile
    private var appearance: PortalAppearance? = null

    /**
     * The bindings of the containers' global shortcuts (LinuxShortcutsActivity shows and removes them). Made with the
     * portal, so the keys a crash left taken are freed before any app asks.
     */
    val shortcuts = LinuxShortcuts(app)

    /** Remote control sessions (RemoteInputStopReceiver stops them). */
    val remote = LinuxRemoteInput(app)

    private val handlers: Map<KClass<out PortalRequest>, (BridgePeer, PortalRequest, List<FileDescriptor>) -> Unit> = mapOf(
        PortalRequest.OpenFiles::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.SaveFile::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.Access::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.Print::class to ::print,
        PortalRequest.Screenshot::class to { peer, request, _ ->
            worker.execute { saveScreenshot(peer, request as PortalRequest.Screenshot) }
        },
        PortalRequest.Inhibit::class to { peer, request, _ -> inhibit(peer, request as PortalRequest.Inhibit) },
        PortalRequest.Uninhibit::class to { peer, request, _ -> wakeLocks.remove(peer to request.id)?.release() },
        PortalRequest.ScreenCastStart::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.ScreenCastStop::class to { peer, request, _ -> stopCast(peer, request.id) },
        PortalRequest.ShortcutsBind::class to { peer, request, _ -> bindShortcuts(peer, request as PortalRequest.ShortcutsBind) },
        PortalRequest.ShortcutsList::class to { peer, request, _ ->
            answerShortcuts(peer, request.id, shortcuts.bindingsOf(peer.container, (request as PortalRequest.ShortcutsList).appId))
        },
        PortalRequest.ShortcutsActive::class to { peer, request, _ ->
            (request as PortalRequest.ShortcutsActive).let { shortcuts.setHeld(peer, it.appId, it.shortcutIds) }
        },
        PortalRequest.ShortcutsConfigure::class to { peer, request, _ ->
            showShortcuts(peer.container, (request as PortalRequest.ShortcutsConfigure).appId)
        },
        PortalRequest.RemoteStart::class to { peer, request, _ ->
            if (remote.countOf(peer) >= Portal.MAX_REMOTES) answer(peer, request.id, Portal.RESPONSE_FAILED)
            else waitFor(Waiting(peer, request))
        },
        PortalRequest.RemoteKey::class to { peer, request, _ -> remote.key(peer, request as PortalRequest.RemoteKey) },
        PortalRequest.RemoteStop::class to { peer, request, _ ->
            remote.stop(peer, request.id)
            waiting.entries.removeIf { it.value.peer == peer && it.value.request.id == request.id }
        },
    )

    // What a "yes" in PortalActivity starts, by request kind; the others are answered with it at once.
    private val grants: Map<KClass<out PortalRequest>, (Waiting) -> Unit> = mapOf(
        PortalRequest.ScreenCastStart::class to { entry -> worker.execute { startCast(entry) } },
        PortalRequest.ShortcutsBind::class to { entry ->
            val plan = entry.shortcutPlan ?: LinuxShortcuts.Plan(emptyList(), emptyList(), emptyList())
            shortcuts.approve(plan.asked)
            answerShortcuts(entry.peer, entry.request.id, plan.known + plan.asked)
        },
        PortalRequest.RemoteStart::class to ::startRemote,
    )

    // What a "no" answers instead of "cancelled": a bind request keeps the shortcuts it had.
    private val refusals: Map<KClass<out PortalRequest>, (Waiting) -> Unit> = mapOf(
        PortalRequest.ShortcutsBind::class to { entry ->
            answerShortcuts(entry.peer, entry.request.id, entry.shortcutPlan?.known.orEmpty())
        },
    )

    // Paths of what the picker gave, per request kind; an empty list when none is in the shared home.
    private val pathReaders: Map<KClass<out PortalRequest>, (PortalRequest, List<Uri>) -> List<String>> = mapOf(
        PortalRequest.OpenFiles::class to { request, uris -> openedPathsOf(request as PortalRequest.OpenFiles, uris) },
        PortalRequest.SaveFile::class to { request, uris -> savedPathsOf(request as PortalRequest.SaveFile, uris) },
    )

    init {
        app.getSystemService(UiModeManager::class.java).addContrastChangeListener(app.mainExecutor) { sendAppearance() }
    }

    override fun onHello(peer: BridgePeer) {
        peers.add(peer)
        peer.send(PortalReplies.settings(readAppearance()))
    }

    // What the peer held goes with it: its wake locks, its screen casts, and the answers nobody waits for any more.
    override fun onDisconnected(peer: BridgePeer) {
        peers.remove(peer)
        wakeLocks.keys.filter { it.first == peer }.forEach { wakeLocks.remove(it)?.release() }
        casts.keys.filter { it.first == peer }.forEach { casts.remove(it)?.stop() }
        waiting.entries.removeIf { it.value.peer == peer }
        shortcuts.onDisconnected(peer)
        remote.onDisconnected(peer)
    }

    override fun onMessage(peer: BridgePeer, message: BridgeMessage, fds: List<FileDescriptor>) {
        val request = PortalRequest.of(message)
        val handler = request?.let { handlers[it::class] }
        if (request == null || handler == null) {
            Log.w(TAG, "portal: $peer: ${message.type} refused")
            return
        }
        handler(peer, request, fds)
    }

    /** Dark mode, the accent or the language may have changed (CompositorService). */
    fun onConfigurationChanged() = sendAppearance()

    /** PortalActivity: what it shows for [token]; null once answered or when its peer went away. */
    fun waitingOf(token: String): Waiting? = waiting[token]

    /** PortalActivity: the picker's documents (none when the person cancelled). */
    fun onDocuments(token: String, uris: List<Uri>) {
        val entry = waiting.remove(token) ?: return
        if (uris.isEmpty()) return answer(entry, Portal.RESPONSE_CANCELLED)
        worker.execute {
            val paths = pathReaders[entry.request::class]?.invoke(entry.request, uris).orEmpty()
            if (paths.isEmpty()) toast(R.string.portal_choose_storage)
            answer(entry, responseOf(paths.isNotEmpty(), Portal.RESPONSE_FAILED), paths)
        }
    }

    /** PortalActivity: the person's answer to a question, or how a print request ended. */
    fun onAnswered(token: String, isDone: Boolean) {
        val entry = waiting.remove(token) ?: return
        entry.printFile?.delete()
        grants[entry.request::class]?.takeIf { isDone }?.let { return it(entry) }
        refusals[entry.request::class]?.takeIf { !isDone }?.let { return it(entry) }
        answer(entry, responseOf(isDone, Portal.RESPONSE_CANCELLED))
    }

    /** The Stop of a screen cast's notification. */
    fun stopCast(serial: Int) {
        casts.values.filter { it.serial == serial }.forEach(ScreenCastSession::stop)
    }

    private fun stopCast(peer: BridgePeer, id: Long) {
        casts.remove(peer to id)?.stop()
        waiting.entries.removeIf { it.value.peer == peer && it.value.request.id == id }
    }

    // The mirror and its socket; the socket goes to pc-portal with the answer, for its pc-screencast. A peer that
    // went away while the person answered gets nothing: the cast stops at once.
    private fun startCast(entry: Waiting) {
        val key = entry.peer to entry.request.id
        val request = entry.request as PortalRequest.ScreenCastStart
        if (casts.keys.count { it.first == entry.peer } >= Portal.MAX_CASTS) return answer(entry, Portal.RESPONSE_FAILED)
        val session = ScreenCastSession(app, entry.peer.container, request.appId.ifEmpty { entry.peer.container }) { casts.remove(key, it) }
        val started = session.start()
        if (started == null) {
            toast(R.string.screencast_failed)
            return answer(entry, Portal.RESPONSE_FAILED)
        }
        casts[key] = session
        if (entry.peer !in peers) session.stop()
        entry.peer.send(PortalReplies.castStarted(request.id, started.width, started.height), listOf(started.socket))
    }

    // Shortcuts bound already need no question; new ones do, when Android has their keys free.
    private fun bindShortcuts(peer: BridgePeer, request: PortalRequest.ShortcutsBind) {
        val plan = shortcuts.planOf(peer.container, request)
        if (plan.asked.isEmpty() && plan.refused.isNotEmpty()) toast(R.string.shortcuts_unavailable)
        if (plan.asked.isEmpty()) return answerShortcuts(peer, request.id, plan.known)
        waitFor(Waiting(peer, request, shortcutPlan = plan))
    }

    private fun answerShortcuts(peer: BridgePeer, id: Long, bindings: List<ShortcutBinding>) =
        peer.send(PortalReplies.shortcuts(id, Portal.RESPONSE_OK, bindings))

    private fun showShortcuts(container: String, appId: String) {
        main.post {
            runCatching { app.startActivity(LinuxShortcutsActivity.intentOf(app, container, appId).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
                .onFailure { Log.w(TAG, "portal: ${it.message}") }
        }
    }

    // A peer that went away while the person answered gets nothing.
    private fun startRemote(entry: Waiting) {
        if (entry.peer !in peers) return
        remote.start(entry.peer, entry.request as PortalRequest.RemoteStart)
        answer(entry, Portal.RESPONSE_OK)
    }

    private fun answer(peer: BridgePeer, id: Long, response: Long) = peer.send(PortalReplies.response(id, response))

    private fun responseOf(isOk: Boolean, otherwise: Long) = Portal.RESPONSE_OK.takeIf { isOk } ?: otherwise

    private fun answer(entry: Waiting, response: Long, paths: List<String> = emptyList()) =
        entry.peer.send(PortalReplies.response(entry.request.id, response, paths))

    private fun waitFor(entry: Waiting) {
        val token = ByteArray(TOKEN_BYTES).also(random::nextBytes).joinToString("") { "%02x".format(it) }
        waiting[token] = entry
        main.post {
            runCatching { app.startActivity(PortalActivity.intentOf(app, token).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
                .onFailure {
                    Log.w(TAG, "portal: ${it.message}")
                    onAnswered(token, false)
                }
        }
    }

    // By isDirectory: files of the storage are in the home already, other documents are copied in; a folder
    // must be one of the storage's.
    private val openedPathReaders: Map<Boolean, (Uri, String) -> String?> = mapOf(
        false to { uri, home -> files.containerPathOf(uri, home) },
        true to { uri, home -> storagePathOf(uri, home, DocumentsContract::getTreeDocumentId) },
    )

    private fun openedPathsOf(request: PortalRequest.OpenFiles, uris: List<Uri>): List<String> =
        uris.mapNotNull { openedPathReaders.getValue(request.isDirectory)(it, request.home) }

    // The picker made the file; one made outside the storage cannot be written by the Linux app: it goes.
    private fun savedPathsOf(request: PortalRequest.SaveFile, uris: List<Uri>): List<String> =
        uris.mapNotNull { uri ->
            storagePathOf(uri, request.home, DocumentsContract::getDocumentId) ?: run {
                runCatching { DocumentsContract.deleteDocument(app.contentResolver, uri) }
                null
            }
        }

    private fun storagePathOf(uri: Uri, home: String, idOf: (Uri) -> String): String? {
        if (uri.authority != STORAGE_AUTHORITY) return null
        return runCatching { idOf(uri) }.getOrNull()?.let { PortalFiles.containerPathOfDocument(it, home) }
    }

    // The PDF is copied now: the line's fd is closed once this returns.
    private fun print(peer: BridgePeer, request: PortalRequest, fds: List<FileDescriptor>) {
        val folder = File(app.cacheDir, PRINT_FOLDER).apply { mkdirs() }
        val file = File(folder, "${System.nanoTime()}.pdf")
        val isCopied = fds.firstOrNull()?.let { copyFile(it, file) } ?: false
        if (!isCopied || !PortalFiles.isPdf(file.readHead())) {
            file.delete()
            toast(R.string.portal_print_failed)
            return peer.send(PortalReplies.response(request.id, Portal.RESPONSE_FAILED))
        }
        waitFor(Waiting(peer, request, file))
    }

    private fun copyFile(fd: FileDescriptor, target: File): Boolean = runCatching {
        val buffer = ByteArray(COPY_BUFFER)
        FileOutputStream(target).use { out ->
            var offset = 0L
            while (offset < MAX_PRINT_BYTES) {
                val count = Os.pread(fd, buffer, 0, buffer.size, offset)
                if (count <= 0) break
                out.write(buffer, 0, count)
                offset += count
            }
            offset in 1 until MAX_PRINT_BYTES
        }
    }.getOrDefault(false)

    private fun File.readHead(): ByteArray = runCatching { inputStream().use { it.readNBytes(PDF_HEAD) } }.getOrDefault(ByteArray(0))

    // The whole display, as Android's own screenshot sees it (secure windows blacked out), into
    // Pictures/Screenshots of the shared home.
    private fun saveScreenshot(peer: BridgePeer, request: PortalRequest.Screenshot) {
        val bitmap = captureScreen()
        val now = LocalDateTime.now()
        val name = PortalFiles.screenshotNameOf(now.year, now.monthValue, now.dayOfMonth, now.hour, now.minute, now.second)
        val created = bitmap?.let { files.createFile(PortalFiles.SCREENSHOT_FOLDER, PNG_TYPE, name, request.home) }
        val isSaved = created != null && runCatching {
            app.contentResolver.openOutputStream(created.first)?.use { bitmap.compress(Bitmap.CompressFormat.PNG, PNG_QUALITY, it) }
        }.getOrNull() == true
        val paths = listOfNotNull(created?.second?.takeIf { isSaved })
        peer.send(PortalReplies.response(request.id, responseOf(isSaved, Portal.RESPONSE_FAILED), paths))
    }

    private fun captureScreen(): Bitmap? = runCatching {
        val listener = ScreenCaptureInternal.createSyncCaptureListener()
        val windowManager = WindowManagerGlobal.getWindowManagerService() ?: return null
        windowManager.captureDisplay(Display.DEFAULT_DISPLAY, null, listener)
        listener.buffer?.asBitmap()?.copy(Bitmap.Config.ARGB_8888, false)
    }.onFailure { Log.w(TAG, "portal: screenshot: ${it.message}") }.getOrNull()

    // Blocking idle keeps the screen on (and the device awake with it); blocking suspend only the device.
    @Suppress("DEPRECATION")
    private fun inhibit(peer: BridgePeer, request: PortalRequest.Inhibit) {
        if (wakeLocks.keys.count { it.first == peer } >= Portal.MAX_INHIBITIONS) return
        val level = WAKE_LEVELS.getValue(request.isIdle)
        val lock = app.getSystemService(PowerManager::class.java).newWakeLock(level, "$TAG:linux:${peer.container}")
        lock.acquire()
        wakeLocks.put(peer to request.id, lock)?.release()
    }

    private fun readAppearance(): PortalAppearance = PortalAppearance(
        app.resources.configuration.isNightModeActive,
        AndroidSettings.hexOf(app.getColor(android.R.color.system_accent1_500)),
        PortalAppearance.isHighContrast(app.getSystemService(UiModeManager::class.java).contrast),
    )

    private fun sendAppearance() {
        val next = readAppearance()
        if (next == appearance) return
        appearance = next
        peers.forEach { it.send(PortalReplies.settings(next)) }
    }

    private fun toast(message: Int) {
        main.post { Toast.makeText(app, message, Toast.LENGTH_LONG).show() }
    }

    private companion object {
        const val TAG = "PcWayland"
        const val STORAGE_AUTHORITY = "com.android.externalstorage.documents"
        const val PRINT_FOLDER = "print"
        const val PNG_TYPE = "image/png"
        const val PNG_QUALITY = 100
        const val TOKEN_BYTES = 16
        const val COPY_BUFFER = 64 * 1024
        const val PDF_HEAD = 8
        const val MAX_PRINT_BYTES = 512L shl 20

        @Suppress("DEPRECATION")
        val WAKE_LEVELS = mapOf(true to PowerManager.SCREEN_BRIGHT_WAKE_LOCK, false to PowerManager.PARTIAL_WAKE_LOCK)
    }
}
