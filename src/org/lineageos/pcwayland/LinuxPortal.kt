package org.lineageos.pcwayland

import android.app.Activity
import android.app.UiModeManager
import android.app.WallpaperManager
import android.graphics.BitmapFactory
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.Bitmap
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.os.UserHandle
import android.os.UserManager
import android.provider.DocumentsContract
import android.system.Os
import android.util.Log
import android.webkit.MimeTypeMap
import android.view.Display
import android.view.WindowManagerGlobal
import android.widget.Toast
import android.window.ScreenCaptureInternal
import org.lineageos.pcwayland.core.AndroidSettings
import org.lineageos.pcwayland.core.BridgeMessage
import org.lineageos.pcwayland.core.CastGrant
import org.lineageos.pcwayland.core.Portal
import org.lineageos.pcwayland.core.PortalAppearance
import org.lineageos.pcwayland.core.PortalFiles
import org.lineageos.pcwayland.core.PortalParent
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
     * bind request asks for, [screen] the picture of the display a color is picked from, [picture] the file a wallpaper is set from.
     * [onAnswer] takes the answer of a question asked for Android itself (the camera): the button chosen, or null when
     * the question went without one.
     */
    class Waiting(
        val peer: BridgePeer,
        val request: PortalRequest,
        val printFile: File? = null,
        val shortcutPlan: LinuxShortcuts.Plan? = null,
        val screen: Bitmap? = null,
        val picture: File? = null,
        val onAnswer: ((Boolean?) -> Unit)? = null,
    ) {
        /** A screen share: the display the person picked and whether they asked to remember it (PortalActivity). */
        @Volatile
        var castDisplay: Int = Portal.CAST_DISPLAY

        @Volatile
        var isRemembered = false

        /** The remembered share that let this one skip the question. */
        @Volatile
        var grant: CastGrant? = null
    }

    override val service = Portal.SERVICE

    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val random = SecureRandom()
    private val files by lazy { FileBridge(app) }
    private val mail by lazy { LinuxEmail(app) }
    private val peers = ConcurrentHashMap.newKeySet<BridgePeer>()
    private val waiting = ConcurrentHashMap<String, Waiting>()
    private val wakeLocks = ConcurrentHashMap<Pair<BridgePeer, Long>, PowerManager.WakeLock>()
    private val casts = ConcurrentHashMap<Pair<BridgePeer, Long>, ScreenCastSession>()

    /** The screen shares apps may repeat without asking (ScreenCastGrantsActivity revokes them). */
    val castGrants = ScreenCastGrants(app)

    @Volatile
    private var appearance: PortalAppearance? = null

    /**
     * The bindings of the containers' global shortcuts (LinuxShortcutsActivity shows and removes them). Made with the
     * portal, so the keys a crash left taken are freed before any app asks.
     */
    val shortcuts = LinuxShortcuts(app)

    /** Location fixes for the containers' GeoClue clients. */
    private val location by lazy { LinuxLocation(app) }

    /** Remote control sessions (RemoteInputStopReceiver stops them). */
    val remote = LinuxRemoteInput(app)

    private val handlers: Map<KClass<out PortalRequest>, (BridgePeer, PortalRequest, List<FileDescriptor>) -> Unit> = mapOf(
        PortalRequest.OpenFiles::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.SaveFile::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.SaveFiles::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.Access::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.Print::class to ::print,
        PortalRequest.Screenshot::class to { peer, request, _ ->
            worker.execute { saveScreenshot(peer, request as PortalRequest.Screenshot) }
        },
        PortalRequest.Wallpaper::class to { peer, request, fds -> receiveWallpaper(peer, request, fds) },
        PortalRequest.LocationStart::class to { peer, request, _ -> startLocation(peer, request as PortalRequest.LocationStart) },
        PortalRequest.LocationStop::class to { peer, request, _ -> location.stop(peer, request.id) },
        PortalRequest.Account::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.Email::class to { peer, request, fds -> composeEmail(peer, request as PortalRequest.Email, fds) },
        PortalRequest.ChooseApp::class to { peer, request, _ -> waitFor(Waiting(peer, request)) },
        PortalRequest.PickColor::class to { peer, request, _ -> worker.execute { pickColor(peer, request) } },
        PortalRequest.Inhibit::class to { peer, request, _ -> inhibit(peer, request as PortalRequest.Inhibit) },
        PortalRequest.Uninhibit::class to { peer, request, _ -> uninhibit(peer to request.id) },
        PortalRequest.ScreenCastStart::class to { peer, request, _ -> askOrRestoreCast(peer, request as PortalRequest.ScreenCastStart) },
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
        PortalRequest.CameraAccess::class to { peer, request, _ ->
            app.camera.access.ask(peer, (request as PortalRequest.CameraAccess).appId) { isAllowed ->
                answer(peer, request.id, responseOf(isAllowed, Portal.RESPONSE_CANCELLED))
            }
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
        PortalRequest.Account::class to { entry -> worker.execute { answerAccount(entry) } },
        PortalRequest.Wallpaper::class to { entry -> worker.execute { setWallpaper(entry) } },
        PortalRequest.LocationStart::class to { entry -> runLocation(entry.peer, entry.request as PortalRequest.LocationStart) },
    )

    // What a "no" answers instead of "cancelled": a bind request keeps the shortcuts it had.
    private val refusals: Map<KClass<out PortalRequest>, (Waiting) -> Unit> = mapOf(
        PortalRequest.LocationStart::class to { entry -> entry.peer.send(PortalReplies.locationStopped(entry.request.id)) },
        PortalRequest.ShortcutsBind::class to { entry ->
            answerShortcuts(entry.peer, entry.request.id, entry.shortcutPlan?.known.orEmpty())
        },
    )

    // The member of portal.response that a request's picked value goes in (onPicked).
    private val pickKeys: Map<KClass<out PortalRequest>, String> = mapOf(
        PortalRequest.PickColor::class to "color",
        PortalRequest.ChooseApp::class to "choice",
    )

    // Paths of what the picker gave, per request kind; an empty list when none is in the shared home.
    private val pathReaders: Map<KClass<out PortalRequest>, (PortalRequest, List<Uri>) -> List<String>> = mapOf(
        PortalRequest.OpenFiles::class to { request, uris -> openedPathsOf(request as PortalRequest.OpenFiles, uris) },
        PortalRequest.SaveFile::class to { request, uris -> savedPathsOf(request as PortalRequest.SaveFile, uris) },
        PortalRequest.SaveFiles::class to { request, uris -> savedFilesIn(request as PortalRequest.SaveFiles, uris) },
    )

    // Putting the device to sleep (lid, power key, Sleep) wins over a Linux app's inhibitions, as logind ignores
    // inhibitors on a lid close: their wake locks go until the screen is back, for the inhibitions still held. A screen
    // that only timed out keeps them (a suspend inhibition is meant to outlast the screen).
    private val screenReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            holdInhibitions(intent.action == Intent.ACTION_SCREEN_ON || isScreenTimeout())
        }
    }

    @Volatile
    private var isSleepChosen = false

    init {
        app.getSystemService(UiModeManager::class.java).addContrastChangeListener(app.mainExecutor) { sendAppearance() }
        val screen = IntentFilter(Intent.ACTION_SCREEN_OFF).apply { addAction(Intent.ACTION_SCREEN_ON) }
        app.registerReceiver(screenReceiver, screen, null, main, Context.RECEIVER_NOT_EXPORTED)
    }

    override fun onHello(peer: BridgePeer) {
        peers.add(peer)
        peer.send(PortalReplies.settings(readAppearance()))
    }

    // What the peer held goes with it: its wake locks, its screen casts, and the answers nobody waits for any more.
    override fun onDisconnected(peer: BridgePeer) {
        peers.remove(peer)
        wakeLocks.keys.filter { it.first == peer }.forEach(::uninhibit)
        casts.keys.filter { it.first == peer }.forEach { casts.remove(it)?.stop() }
        if (peers.none { it.container == peer.container }) castGrants.onSessionEnded(peer.container)
        waiting.entries.filter { it.value.peer == peer }.forEach { (token, entry) ->
            if (waiting.remove(token, entry)) entry.onAnswer?.invoke(null)
        }
        shortcuts.onDisconnected(peer)
        remote.onDisconnected(peer)
        location.onDisconnected(peer)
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

    /** PortalActivity: what the person picked (a color, a choice), or null when nothing was. */
    fun onPicked(token: String, value: String?) {
        val entry = waiting.remove(token) ?: return
        entry.screen?.recycle()
        val key = pickKeys[entry.request::class]
        if (value == null || key == null) return answer(entry, Portal.RESPONSE_CANCELLED)
        entry.peer.send(PortalReplies.picked(entry.request.id, key, value))
    }

    /**
     * PortalActivity: the person's answer to a question, or how a print request ended. A question asked for Android
     * itself that ends here was not answered by a button (dismissed, or it could not be shown).
     */
    fun onAnswered(token: String, isDone: Boolean) {
        val entry = waiting.remove(token) ?: return
        entry.onAnswer?.let { return it(null) }
        entry.printFile?.delete()
        entry.screen?.recycle()
        if (entry.request !is PortalRequest.Wallpaper || !isDone) entry.picture?.delete()
        grants[entry.request::class]?.takeIf { isDone }?.let { return it(entry) }
        refusals[entry.request::class]?.takeIf { !isDone }?.let { return it(entry) }
        answer(entry, responseOf(isDone, Portal.RESPONSE_CANCELLED))
    }

    /** PortalActivity: the button the person chose for a question asked for Android itself ([Waiting.onAnswer]). */
    fun onChosen(token: String, isAllowed: Boolean) {
        waiting.remove(token)?.onAnswer?.invoke(isAllowed)
    }

    /**
     * LinuxCameraAccess: may the Linux apps of [peer]'s container use the camera? [onAnswer] gets the button, or null
     * when the question went without one. [appId] is the asking app's, when the portal knows it.
     */
    fun askCamera(peer: BridgePeer, appId: String, onAnswer: (Boolean?) -> Unit) =
        waitFor(Waiting(peer, PortalRequest.CameraAccess(CAMERA_QUESTION_ID, appId), onAnswer = onAnswer))

    /** The Stop of a screen cast's notification. */
    fun stopCast(serial: Int) {
        casts.values.filter { it.serial == serial }.forEach(ScreenCastSession::stop)
    }

    private fun stopCast(peer: BridgePeer, id: Long) {
        casts.remove(peer to id)?.stop()
        waiting.entries.removeIf { it.value.peer == peer && it.value.request.id == id }
    }

    // An app that brings the token of a share the person remembered, for a display that is still there, starts at once;
    // any other asks (the question lists the displays and may offer to remember).
    private fun askOrRestoreCast(peer: BridgePeer, request: PortalRequest.ScreenCastStart) {
        val entry = Waiting(peer, request)
        request.display?.let { entry.castDisplay = it }
        val grant = castGrants.find(peer.container, request.appId, request.restoreToken)
        val display = grant?.let { CastDisplays.find(app, it.displayKey) }
        if (grant == null || display == null) return waitFor(entry)
        entry.castDisplay = display.id
        entry.grant = grant
        worker.execute { startCast(entry) }
    }

    /** PortalActivity: the display the person picked for the share [token] asks about, and whether to remember it. */
    fun onCastChosen(token: String, displayId: Int, isRemembered: Boolean) {
        val entry = waiting[token] ?: return
        entry.castDisplay = displayId
        entry.isRemembered = isRemembered
    }

    // The mirror and its socket; the socket goes to pc-portal with the answer, for its pc-screencast. A peer that
    // went away while the person answered gets nothing: the cast stops at once.
    private fun startCast(entry: Waiting) {
        val key = entry.peer to entry.request.id
        val request = entry.request as PortalRequest.ScreenCastStart
        if (casts.keys.count { it.first == entry.peer } >= Portal.MAX_CASTS) return answer(entry, Portal.RESPONSE_FAILED)
        val label = request.appId.ifEmpty { entry.peer.container }
        val session = ScreenCastSession(app, entry.peer.container, label, entry.castDisplay, request.cursor) { casts.remove(key, it) }
        val started = session.start()
        if (started == null) {
            toast(R.string.screencast_failed)
            return answer(entry, Portal.RESPONSE_FAILED)
        }
        casts[key] = session
        if (entry.peer !in peers) session.stop()
        val grant = entry.grant ?: rememberCast(entry, request)
        val persistMode = grant?.let { if (it.isPersistent) Portal.PERSIST_UNTIL_REVOKED else Portal.PERSIST_WHILE_RUNNING } ?: 0
        entry.peer.send(
            PortalReplies.castStarted(request.id, started.width, started.height, started.cursor, grant?.token.orEmpty(), persistMode),
            listOf(started.socket),
        )
    }

    // The person asked to remember this share and the app asked to be able to: a token for it to bring next time.
    private fun rememberCast(entry: Waiting, request: PortalRequest.ScreenCastStart): CastGrant? {
        if (!entry.isRemembered || request.persistMode <= 0) return null
        val display = CastDisplays.byId(app, entry.castDisplay) ?: return null
        return castGrants.remember(entry.peer.container, request.appId, display.key, request.persistMode)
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
        val handle = PortalParent.handleOf(entry.request.parentWindow)
        main.post {
            if (handle == null) return@post showFor(token, null)
            app.windows.findActivityOfHandle(handle) { showFor(token, it) }
        }
    }

    // Over the parent window's task when the app named one (the way xdg_toplevel.set_parent places a dialog: the
    // picker and the question open in that task, on its display); else a task of its own.
    private fun showFor(token: String, parent: Activity?) {
        if (waiting[token] == null) return
        val intent = PortalActivity.intentOf(app, token)
        runCatching { parent?.startActivity(intent) ?: app.startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
            .onFailure {
                Log.w(TAG, "portal: ${it.message}")
                onAnswered(token, false)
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

    // The person picked a folder: each name is made in it (a name taken gets Android's suffix), and all or none, so
    // the app never gets some of its files. A folder outside the storage is not one the Linux app can write to.
    private fun savedFilesIn(request: PortalRequest.SaveFiles, uris: List<Uri>): List<String> {
        val tree = uris.singleOrNull()?.takeIf { it.authority == STORAGE_AUTHORITY } ?: return emptyList()
        val folder = runCatching { DocumentsContract.getTreeDocumentId(tree) }.getOrNull() ?: return emptyList()
        if (PortalFiles.containerPathOfDocument(folder, request.home) == null) return emptyList()
        val parent = DocumentsContract.buildDocumentUriUsingTree(tree, folder)
        val made = request.names.mapNotNull { name ->
            runCatching { DocumentsContract.createDocument(app.contentResolver, parent, typeOfName(name), name) }.getOrNull()
        }
        val paths = made.mapNotNull { storagePathOf(it, request.home, DocumentsContract::getDocumentId) }
        if (paths.size == request.names.size) return paths
        made.forEach { runCatching { DocumentsContract.deleteDocument(app.contentResolver, it) } }
        return emptyList()
    }

    private fun typeOfName(name: String): String =
        MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substringAfterLast('.', "").lowercase()) ?: BINARY_TYPE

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

    // The attachments are copied now, as the PDF is: the line's fds are closed once this returns. The draft opens in
    // Android's chooser; the answer says it was handed over, not that it was sent.
    private fun composeEmail(peer: BridgePeer, request: PortalRequest.Email, fds: List<FileDescriptor>) {
        val targets = fds.mapIndexed { i, _ -> mail.fileFor(request.attachmentNames.getOrNull(i)?.ifEmpty { null } ?: ATTACHMENT_NAME) }
        val isCopied = fds.zip(targets).all { (fd, target) -> copyFile(fd, target, Portal.MAX_ATTACHMENT_BYTES) }
        if (!isCopied) {
            targets.forEach { it.parentFile?.deleteRecursively() }
            toast(R.string.portal_email_failed)
            return peer.send(PortalReplies.response(request.id, Portal.RESPONSE_FAILED))
        }
        main.post {
            val isStarted = runCatching { app.startActivity(mail.intentOf(request, targets)) }
                .onFailure { Log.w(TAG, "portal: email: ${it.message}") }.isSuccess
            if (!isStarted) toast(R.string.portal_email_failed)
            peer.send(PortalReplies.response(request.id, responseOf(isStarted, Portal.RESPONSE_FAILED)))
        }
    }

    private fun copyFile(fd: FileDescriptor, target: File, limit: Long = MAX_PRINT_BYTES): Boolean = runCatching {
        val buffer = ByteArray(COPY_BUFFER)
        FileOutputStream(target).use { out ->
            var offset = 0L
            while (offset < limit) {
                val count = Os.pread(fd, buffer, 0, buffer.size, offset)
                if (count <= 0) break
                out.write(buffer, 0, count)
                offset += count
            }
            offset in 1 until limit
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

    // The picture is copied now (the line's fd is closed once this returns) and checked as an image before the person
    // is asked.
    private fun receiveWallpaper(peer: BridgePeer, request: PortalRequest, fds: List<FileDescriptor>) {
        val file = File(File(app.cacheDir, WALLPAPER_FOLDER).apply { mkdirs() }, "${System.nanoTime()}")
        val isCopied = fds.firstOrNull()?.let { copyFile(it, file, Portal.MAX_ATTACHMENT_BYTES) } ?: false
        val size = BitmapFactory.Options().apply { inJustDecodeBounds = true }.also { BitmapFactory.decodeFile(file.path, it) }
        if (!isCopied || size.outWidth <= 0) {
            file.delete()
            toast(R.string.portal_wallpaper_failed)
            return peer.send(PortalReplies.response(request.id, Portal.RESPONSE_FAILED))
        }
        waitFor(Waiting(peer, request, picture = file))
    }

    // The person said yes: the picture, as large as the display needs, becomes the wallpaper for what was asked.
    private fun setWallpaper(entry: Waiting) {
        val request = entry.request as PortalRequest.Wallpaper
        val file = entry.picture
        val bitmap = file?.let { WallpaperPictures.decode(it, app.resources.displayMetrics) }
        val flags = WALLPAPER_FLAGS.getOrDefault(request.setOn, WALLPAPER_BOTH)
        val isSet = bitmap != null && runCatching {
            app.getSystemService(WallpaperManager::class.java).setBitmap(bitmap, null, true, flags)
        }.onFailure { Log.w(TAG, "portal: wallpaper: ${it.message}") }.isSuccess
        file?.delete()
        if (!isSet) toast(R.string.portal_wallpaper_failed)
        answer(entry, responseOf(isSet, Portal.RESPONSE_FAILED))
    }

    // Without Android's permission the person is asked first (PortalActivity); with location off, a toast says where.
    private fun startLocation(peer: BridgePeer, request: PortalRequest.LocationStart) {
        if (!location.hasPermission()) return waitFor(Waiting(peer, request))
        runLocation(peer, request)
    }

    private fun runLocation(peer: BridgePeer, request: PortalRequest.LocationStart) {
        if (peer !in peers) return
        if (!location.isEnabled()) toast(R.string.portal_location_off)
        if (!location.start(peer, request)) peer.send(PortalReplies.locationStopped(request.id))
    }

    // The Android user's name and photo (the photo saved in the shared home, where the container reads it); an
    // empty name and no photo are answered as they are, and pc-portal falls back to the login.
    private fun answerAccount(entry: Waiting) {
        val request = entry.request as PortalRequest.Account
        val users = app.getSystemService(UserManager::class.java)
        val photo = runCatching { users.getUserIcon(UserHandle.myUserId()) }.getOrNull()
        val saved = photo?.let { saveAvatar(it, request.home) }
        entry.peer.send(PortalReplies.account(request.id, users.userName.orEmpty(), listOfNotNull(saved)))
    }

    private fun saveAvatar(photo: Bitmap, home: String): String? {
        val created = files.replaceFile(AVATAR_FOLDER, PNG_TYPE, AVATAR_NAME, home) ?: return null
        val isSaved = runCatching {
            app.contentResolver.openOutputStream(created.first)?.use { photo.compress(Bitmap.CompressFormat.PNG, PNG_QUALITY, it) }
        }.getOrNull() == true
        return created.second.takeIf { isSaved }
    }

    // The display as it is now, frozen: the person taps the pixel on it (PortalActivity).
    private fun pickColor(peer: BridgePeer, request: PortalRequest) {
        val screen = captureScreen()
        if (screen == null) {
            toast(R.string.portal_pick_color_failed)
            return peer.send(PortalReplies.response(request.id, Portal.RESPONSE_FAILED))
        }
        waitFor(Waiting(peer, request, screen = screen))
    }

    private fun captureScreen(): Bitmap? = runCatching {
        val listener = ScreenCaptureInternal.createSyncCaptureListener()
        val windowManager = WindowManagerGlobal.getWindowManagerService() ?: return null
        windowManager.captureDisplay(Display.DEFAULT_DISPLAY, null, listener)
        listener.buffer?.asBitmap()?.copy(Bitmap.Config.ARGB_8888, false)
    }.onFailure { Log.w(TAG, "portal: screenshot: ${it.message}") }.getOrNull()

    // Blocking idle keeps the screen on (and the device awake with it); blocking suspend only the device. Neither
    // after the person put the device to sleep: the lock then waits for the screen (screenReceiver).
    private fun inhibit(peer: BridgePeer, request: PortalRequest.Inhibit) {
        synchronized(wakeLocks) { holdInhibition(peer, request) }
    }

    @Suppress("DEPRECATION")
    private fun holdInhibition(peer: BridgePeer, request: PortalRequest.Inhibit) {
        if (wakeLocks.keys.count { it.first == peer } >= Portal.MAX_INHIBITIONS) return
        val power = app.getSystemService(PowerManager::class.java)
        val lock = power.newWakeLock(WAKE_LEVELS.getValue(request.isIdle), "$TAG:linux:${peer.container}")
        lock.setReferenceCounted(false)
        if (!isSleepChosen) lock.acquire()
        wakeLocks.put(peer to request.id, lock)?.release()
    }

    private fun uninhibit(key: Pair<BridgePeer, Long>) {
        synchronized(wakeLocks) { wakeLocks.remove(key)?.release() }
    }

    private fun holdInhibitions(isHeld: Boolean) {
        val hold = SCREEN_HOLDS.getValue(isHeld)
        synchronized(wakeLocks) {
            isSleepChosen = !isHeld
            wakeLocks.values.forEach(hold)
        }
    }

    private fun isScreenTimeout(): Boolean =
        app.getSystemService(PowerManager::class.java).lastSleepReason in TIMEOUT_REASONS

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
        const val AVATAR_NAME = "avatar.png"
        const val WALLPAPER_FOLDER = "wallpaper"
        const val WALLPAPER_BOTH = WallpaperManager.FLAG_SYSTEM or WallpaperManager.FLAG_LOCK
        val WALLPAPER_FLAGS = mapOf(
            "background" to WallpaperManager.FLAG_SYSTEM,
            "lockscreen" to WallpaperManager.FLAG_LOCK,
            "both" to WALLPAPER_BOTH,
        )
        val AVATAR_FOLDER = listOf(".cache", "pc-wayland", "account")
        const val BINARY_TYPE = "application/octet-stream"
        const val PNG_QUALITY = 100
        const val TOKEN_BYTES = 16
        const val COPY_BUFFER = 64 * 1024
        const val ATTACHMENT_NAME = "attachment"
        const val PDF_HEAD = 8
        const val MAX_PRINT_BYTES = 512L shl 20
        const val CAMERA_QUESTION_ID = 0L // never sent: the answer goes to Waiting.onAnswer

        @Suppress("DEPRECATION")
        val WAKE_LEVELS = mapOf(true to PowerManager.SCREEN_BRIGHT_WAKE_LOCK, false to PowerManager.PARTIAL_WAKE_LOCK)
        val TIMEOUT_REASONS = setOf(PowerManager.GO_TO_SLEEP_REASON_TIMEOUT, PowerManager.GO_TO_SLEEP_REASON_INATTENTIVE)
        val SCREEN_HOLDS = mapOf<Boolean, (PowerManager.WakeLock) -> Unit>(true to { it.acquire() }, false to { it.release() })
    }
}
