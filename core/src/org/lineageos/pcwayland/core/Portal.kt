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

    /** A file to save, named [name], made by the picker in the person's storage. */
    data class SaveFile(override val id: Long, val home: String, val title: String, val name: String, val mimeType: String) :
        PortalRequest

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
                homeOf(m)?.let { SaveFile(id, it, titleOf(m), OpenWith.safeNameOf(m.string("name").orEmpty()), mimeOf(m)) }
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

        private fun textOf(message: BridgeMessage, key: String) = message.string(key).orEmpty().take(MAX_TEXT_CHARS)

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
