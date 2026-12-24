package org.lineageos.pcwayland.core

/**
 * The bridge's "portal" service (BRIDGE.md): x11/pc-portal, the containers' xdg-desktop-portal backend, asks
 * Android for what needs it (the document picker, a screenshot, a screen cast, printing, keeping the screen on)
 * and Android answers each request by its id.
 */
object Portal {
    const val SERVICE = "portal"

    /** The portal spec's responses: done, cancelled by the person, ended some other way. */
    const val RESPONSE_OK = 0L
    const val RESPONSE_CANCELLED = 1L
    const val RESPONSE_FAILED = 2L

    /** Inhibitions a connection may hold at once. */
    const val MAX_INHIBITIONS = 32

    /** The only display a screen cast shows for now (Display.DEFAULT_DISPLAY). */
    const val CAST_DISPLAY = 0

    /** Screen casts a connection may run at once. */
    const val MAX_CASTS = 4

    /** Shortcuts one bind request may name; remote control sessions a connection may run at once. */
    const val MAX_SHORTCUTS = 32
    const val MAX_REMOTES = 4
}

/** A shortcut an app asks for (GlobalShortcuts' BindShortcuts): its id, what it does, the keys it would like. */
data class ShortcutWish(val id: String, val description: String, val trigger: String)

/**
 * A global shortcut the person allowed: the app ([container], [appId], often empty outside Flatpak) and its
 * [shortcutId], with the keys Android takes for it ([trigger], the shortcuts spec's text).
 */
data class ShortcutBinding(
    val container: String,
    val appId: String,
    val shortcutId: String,
    val description: String,
    val trigger: String,
) {
    val keys: ShortcutTrigger? get() = ShortcutTrigger.parse(trigger)

    fun isOf(container: String, appId: String) = this.container == container && this.appId == appId

    fun toJson(): Map<String, Any?> =
        mapOf("container" to container, "app_id" to appId, "id" to shortcutId, "description" to description, "trigger" to trigger)

    companion object {
        /** The stored list (toJson's objects in an array); empty when it cannot be read. */
        fun parseList(text: String?): List<ShortcutBinding> =
            (text?.let(Json::parseOrNull) as? List<*>).orEmpty().mapNotNull { item ->
                val map = item as? Map<*, *> ?: return@mapNotNull null
                val fields = listOf("container", "app_id", "id", "description", "trigger").map { map[it] as? String ?: return@mapNotNull null }
                ShortcutBinding(fields[0], fields[1], fields[2], fields[3], fields[4])
            }

        fun write(bindings: List<ShortcutBinding>): String = Json.write(bindings.map { it.toJson() })
    }
}

/** What a container's pc-portal asked for; [id] is pc-portal's, unique on its connection. */
sealed interface PortalRequest {
    val id: Long

    /** Files (or one folder) to open, through Android's document picker. */
    data class OpenFiles(
        override val id: Long,
        val home: String,
        val title: String,
        val isMultiple: Boolean,
        val isDirectory: Boolean,
        val mimeTypes: List<String>,
    ) : PortalRequest

    /**
     * A file to save, named [name], made by the picker in the person's storage. [folder] is where the picker opens,
     * inside the storage ("Documents/Reports"; empty: the picker's own choice), the folder of the file being saved
     * over when the app named one.
     */
    data class SaveFile(
        override val id: Long,
        val home: String,
        val title: String,
        val name: String,
        val mimeType: String,
        val folder: String = "",
    ) : PortalRequest

    /** The screen, saved into the home's Pictures/Screenshots. */
    data class Screenshot(override val id: Long, val home: String) : PortalRequest

    /** The PDF in the line's fd, for Android's print framework. */
    data class Print(override val id: Long, val title: String) : PortalRequest

    /** Keeps the screen on ([isIdle]) or the device awake ([isSuspend]) until [Uninhibit] of the same id. */
    data class Inhibit(override val id: Long, val isIdle: Boolean, val isSuspend: Boolean) : PortalRequest

    data class Uninhibit(override val id: Long) : PortalRequest

    /**
     * The whole of [display], for a Linux app's screen cast (ScreenCast's Start), once the person agrees. [appId] is
     * the app's, as xdg-desktop-portal knows it (often empty outside Flatpak).
     */
    data class ScreenCastStart(override val id: Long, val appId: String, val display: Int) : PortalRequest

    /** The cast that [ScreenCastStart] of the same id started is over (the portal session closed). */
    data class ScreenCastStop(override val id: Long) : PortalRequest

    /** Global shortcuts the app wants (BindShortcuts): the person allows the ones Android does not know yet. */
    data class ShortcutsBind(override val id: Long, val appId: String, val shortcuts: List<ShortcutWish>) : PortalRequest

    /** The app's bindings, without a dialog (ListShortcuts before BindShortcuts). */
    data class ShortcutsList(override val id: Long, val appId: String) : PortalRequest

    /** The shortcut ids the app's sessions hold now (none: they are free again). No answer. */
    data class ShortcutsActive(override val id: Long, val appId: String, val shortcutIds: List<String>) : PortalRequest

    /** ConfigureShortcuts: the app's bindings shown to the person, who can remove them. No answer. */
    data class ShortcutsConfigure(override val id: Long, val appId: String) : PortalRequest

    /** RemoteDesktop's Start: the app may type into the focused Linux window of its container, once the person agrees. */
    data class RemoteStart(override val id: Long, val appId: String) : PortalRequest

    /** A key of the remote session [id]: an evdev code, or an X keysym when [isKeysym]. No answer. */
    data class RemoteKey(override val id: Long, val value: Int, val isKeysym: Boolean, val isPressed: Boolean) : PortalRequest

    /** The remote session [id] is over: its keys are released and its notification goes. No answer. */
    data class RemoteStop(override val id: Long) : PortalRequest

    /** A permission question of xdg-desktop-portal, in the Linux side's words; empty labels take Android's. */
    data class Access(
        override val id: Long,
        val title: String,
        val subtitle: String,
        val body: String,
        val denyLabel: String,
        val grantLabel: String,
    ) : PortalRequest

    companion object {
        private const val MAX_TYPES = 32
        private const val MAX_TEXT_CHARS = 1000
        private const val MAX_APP_ID_CHARS = 255
        private val HOME = Regex("/home/[a-z_][a-z0-9_.-]{0,31}|" + Regex.escape(OpenWith.ANDROID_STORAGE))
        private val MIME = Regex("[a-z0-9.+*-]+/[a-z0-9.+*-]+")
        private val ANY_FILE = listOf("*/*")

        private val READERS: Map<String, (BridgeMessage, Long) -> PortalRequest?> = mapOf(
            "open_file" to { m, id ->
                homeOf(m)?.let { OpenFiles(id, it, titleOf(m), m.flag("multiple"), m.flag("directory"), typesOf(m)) }
            },
            "save_file" to { m, id ->
                homeOf(m)?.let { SaveFile(id, it, titleOf(m), OpenWith.safeNameOf(m.string("name").orEmpty()), mimeOf(m), folderOf(m)) }
            },
            "screenshot" to { m, id -> homeOf(m)?.let { Screenshot(id, it) } },
            "print" to { m, id -> Print(id, titleOf(m)) },
            "inhibit" to { m, id -> Inhibit(id, m.flag("idle"), m.flag("suspend")).takeIf { it.isIdle || it.isSuspend } },
            "uninhibit" to { _, id -> Uninhibit(id) },
            "screencast_start" to { m, id ->
                ScreenCastStart(id, textOf(m, "app_id").take(MAX_APP_ID_CHARS), (m.long("display") ?: 0L).toInt())
                    .takeIf { it.display == Portal.CAST_DISPLAY }
            },
            "screencast_stop" to { _, id -> ScreenCastStop(id) },
            "shortcuts_bind" to { m, id -> ShortcutsBind(id, appIdOf(m), wishesOf(m)) },
            "shortcuts_list" to { m, id -> ShortcutsList(id, appIdOf(m)) },
            "shortcuts_active" to { m, id ->
                ShortcutsActive(id, appIdOf(m), stringsOf(m, "ids").distinct().take(Portal.MAX_SHORTCUTS))
            },
            "shortcuts_configure" to { m, id -> ShortcutsConfigure(id, appIdOf(m)) },
            "remote_start" to { m, id -> RemoteStart(id, appIdOf(m)).takeIf { m.flag("keyboard") } },
            "remote_key" to { m, id ->
                val keysym = m.long("keysym")
                (keysym ?: m.long("keycode"))?.let { RemoteKey(id, it.toInt(), keysym != null, m.flag("pressed")) }
            },
            "remote_stop" to { _, id -> RemoteStop(id) },
            "access" to { m, id ->
                Access(id, titleOf(m), textOf(m, "subtitle"), textOf(m, "body"), textOf(m, "deny_label"), textOf(m, "grant_label"))
            },
        )

        /** Null for an unknown verb, a line without an id, or a home that is not /home/<user>. */
        fun of(message: BridgeMessage): PortalRequest? {
            val id = message.long("id")?.takeIf { it >= 0 } ?: return null
            return READERS[message.verb]?.invoke(message, id)
        }

        private fun homeOf(message: BridgeMessage) = message.string("home")?.takeIf { HOME.matches(it) && ".." !in it }

        private fun titleOf(message: BridgeMessage) = textOf(message, "title")

        private fun appIdOf(message: BridgeMessage) = textOf(message, "app_id").take(MAX_APP_ID_CHARS)

        private fun stringsOf(message: BridgeMessage, key: String) =
            message.list(key).map { (it as? String).orEmpty().take(MAX_TEXT_CHARS) }

        // ids, descriptions and triggers side by side; a shortcut without an id is dropped.
        private fun wishesOf(message: BridgeMessage): List<ShortcutWish> {
            val descriptions = stringsOf(message, "descriptions")
            val triggers = stringsOf(message, "triggers")
            return stringsOf(message, "ids").mapIndexedNotNull { i, id ->
                ShortcutWish(id, descriptions.getOrElse(i) { "" }, triggers.getOrElse(i) { "" }).takeIf { id.isNotEmpty() }
            }.distinctBy { it.id }.take(Portal.MAX_SHORTCUTS)
        }

        private fun textOf(message: BridgeMessage, key: String) = message.string(key).orEmpty().take(MAX_TEXT_CHARS)

        // A container path in the storage, as the storage names it; anything else (another place, a climb out) is none.
        private fun folderOf(message: BridgeMessage) = message.string("folder")?.let(FileUris::storagePathOf).orEmpty()

        private fun mimeOf(message: BridgeMessage) = message.string("mime")?.lowercase()?.takeIf { MIME.matches(it) }.orEmpty()

        private fun typesOf(message: BridgeMessage): List<String> =
            message.list("types").filterIsInstance<String>().map { it.lowercase() }.filter { MIME.matches(it) }
                .distinct().take(MAX_TYPES).ifEmpty { ANY_FILE }
    }
}

/**
 * Android's look as the Settings portal serves it (org.freedesktop.appearance): dark mode, the accent
 * ("#rrggbb", Monet's system_accent1_500) and high contrast.
 */
data class PortalAppearance(val isDark: Boolean, val accent: String?, val isHighContrast: Boolean) {
    companion object {
        /** UiModeManager.getContrast's level for "high" (standard 0, medium 0.5). */
        private const val HIGH_CONTRAST_LEVEL = 1f

        fun isHighContrast(contrastLevel: Float) = contrastLevel >= HIGH_CONTRAST_LEVEL
    }
}

object PortalReplies {
    /** color-scheme: 1 prefers dark, 2 prefers light. contrast: 0 normal, 1 high. */
    private const val PREFER_DARK = 1L
    private const val PREFER_LIGHT = 2L

    fun response(id: Long, response: Long, paths: List<String> = emptyList()) = BridgeMessage(
        "${Portal.SERVICE}.response",
        mapOf("id" to id, "response" to response, "paths" to paths),
    )

    /** A screen cast started: the mirror's size; the line carries the cast socket (BRIDGE.md, "The cast socket"). */
    fun castStarted(id: Long, width: Int, height: Int) = BridgeMessage(
        "${Portal.SERVICE}.response",
        mapOf(
            "id" to id, "response" to Portal.RESPONSE_OK, "paths" to emptyList<String>(),
            "width" to width.toLong(), "height" to height.toLong(),
        ),
    )

    /** The shortcuts bound or listed (BRIDGE.md, "portal.shortcuts_bind"): ids, descriptions, keys as read. */
    fun shortcuts(id: Long, response: Long, bindings: List<ShortcutBinding>) = BridgeMessage(
        "${Portal.SERVICE}.response",
        mapOf("id" to id, "response" to response, "paths" to emptyList<String>()) + shortcutFieldsOf(bindings),
    )

    /** A held shortcut's key went down ([isActivated]) or up. */
    fun shortcut(appId: String, shortcutId: String, isActivated: Boolean) = BridgeMessage(
        "${Portal.SERVICE}.shortcut",
        mapOf("app_id" to appId, "shortcut" to shortcutId, "activated" to isActivated),
    )

    /** What remains of the app's bindings after the person removed some. */
    fun shortcutsChanged(appId: String, bindings: List<ShortcutBinding>) = BridgeMessage(
        "${Portal.SERVICE}.shortcuts_changed",
        mapOf<String, Any?>("app_id" to appId) + shortcutFieldsOf(bindings),
    )

    /** The person stopped the remote session [id] (its notification's Stop). */
    fun remoteStopped(id: Long) = BridgeMessage("${Portal.SERVICE}.remote_stopped", mapOf("id" to id))

    private fun shortcutFieldsOf(bindings: List<ShortcutBinding>): Map<String, Any?> = mapOf(
        "ids" to bindings.map { it.shortcutId },
        "descriptions" to bindings.map { it.description },
        "triggers" to bindings.map { it.keys?.label.orEmpty() },
    )

    fun settings(appearance: PortalAppearance) = BridgeMessage(
        "${Portal.SERVICE}.settings",
        listOfNotNull(
            "color_scheme" to if (appearance.isDark) PREFER_DARK else PREFER_LIGHT,
            appearance.accent?.let { "accent" to it },
            "contrast" to if (appearance.isHighContrast) 1L else 0L,
        ).toMap(),
    )
}

/** Where the portal's files are, in Android's storage and in the containers' shared home. */
object PortalFiles {
    /** ExternalStorageProvider's id of the user's own storage (/storage/emulated/<user>), the shared home. */
    const val STORAGE_ROOT = "primary"
    val SCREENSHOT_FOLDER = listOf("Pictures", "Screenshots")
    private val PDF_MAGIC = "%PDF-".toByteArray()

    /** The container path of a document of the user's storage ("primary:Download/a.txt"); null elsewhere. */
    fun containerPathOfDocument(documentId: String, home: String): String? {
        if (!documentId.startsWith("$STORAGE_ROOT:")) return null
        val parts = documentId.substringAfter(':').split('/').filter { it.isNotEmpty() && it != "." }
        if (".." in parts) return null
        return (listOf(home.trimEnd('/')) + parts).joinToString("/")
    }

    fun screenshotNameOf(year: Int, month: Int, day: Int, hour: Int, minute: Int, second: Int) =
        "Screenshot_%04d%02d%02d-%02d%02d%02d.png".format(year, month, day, hour, minute, second)

    /** Android prints PDF only: GTK and Qt send PDF through the portal. */
    fun isPdf(head: ByteArray) = head.size >= PDF_MAGIC.size && head.copyOf(PDF_MAGIC.size).contentEquals(PDF_MAGIC)
}
