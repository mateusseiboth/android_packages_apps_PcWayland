package org.lineageos.pcwayland.core

/**
 * Opening Android files with Linux apps (README, "Open with Linux apps"): which apps take a file type, which
 * of OpenWithActivity's filters to turn on, and where a file of Android's storage is inside a container.
 */
object OpenWith {
    /** The filters OpenWithActivity's aliases declare, one per major type (AndroidManifest.xml). */
    val MAJOR_TYPES = listOf("text", "image", "audio", "video", "application", "font", "model")

    private const val PLAIN_TEXT = "text/plain"

    /**
     * The apps that open [mime], best first: those that declare it, then those that take its whole major type
     * (image/ *), then for any text type the plain text editors; launcher entries before NoDisplay ones. An app
     * whose desktop file is there twice (a NoDisplay alias with the same Exec) is listed once.
     */
    fun handlersOf(entries: List<AppShortcut>, mime: String): List<AppShortcut> {
        val type = mime.lowercase().substringBefore(';').trim()
        val major = type.substringBefore('/')
        val matchers: List<(String) -> Boolean> = listOf(
            { declared -> declared == type },
            { declared -> declared == "$major/*" },
            { declared -> major == "text" && declared == PLAIN_TEXT },
        )
        val ordered = entries.sortedBy { it.app.isHidden }
        return matchers.flatMap { matches -> ordered.filter { e -> e.app.mimeTypes.any { matches(it.lowercase()) } } }.distinctBy { it.app.commandKey }
    }

    /** The major types some app declares, among [MAJOR_TYPES]: the filters to turn on. */
    fun majorTypesOf(entries: List<AppShortcut>): Set<String> =
        entries.flatMap { e -> e.app.mimeTypes.map { it.lowercase().substringBefore('/') } }.filter { it in MAJOR_TYPES }.toSet()

    /**
     * The path inside the container of [path], a file of Android's storage: the container's /home/<user> is
     * the user's storage, whichever of [storageRoots] (/storage/emulated/<u>, /data/media/<u>) names it.
     * Null when the file is elsewhere (another volume, an app's own files): it is copied in first.
     */
    fun containerPathOf(path: String, storageRoots: List<String>, home: String): String? {
        val parts = normalizedParts(path) ?: return null
        val inside = storageRoots.firstNotNullOfOrNull { root ->
            val rootParts = normalizedParts(root) ?: return@firstNotNullOfOrNull null
            parts.drop(rootParts.size).takeIf { rootParts.isNotEmpty() && parts.take(rootParts.size) == rootParts }
        } ?: return null
        return (listOf(home.trimEnd('/')) + inside).joinToString("/")
    }

    /** The home of a container's user, "/home/<user>". */
    fun homeOf(user: String) = "/home/$user"

    /** Where Android's storage is in a container with its own home (pc-containerd's ANDROID_STORAGE_TARGET). */
    const val ANDROID_STORAGE = "/mnt/android"

    /**
     * Where Android's storage is in a container: the home of [user], or [ANDROID_STORAGE] when the container has
     * [isOwnHome] (its home is then the container's own folder, not Android's files).
     */
    fun storageOf(user: String, isOwnHome: Boolean) = if (isOwnHome) ANDROID_STORAGE else homeOf(user)

    /** A file name safe to create: no folders, no hidden or empty names. */
    fun safeNameOf(name: String): String =
        name.substringAfterLast('/').replace(Regex("[\u0000-\u001F]"), "").trimStart('.').ifEmpty { "file" }.take(200)

    // "." and empty parts dropped, ".." applied; null when it climbs above the root or is relative.
    private fun normalizedParts(path: String): List<String>? {
        if (!path.startsWith("/")) return null
        val parts = ArrayDeque<String>()
        for (part in path.split('/')) {
            if (part.isEmpty() || part == ".") continue
            if (part != "..") {
                parts.addLast(part)
                continue
            }
            parts.removeLastOrNull() ?: return null
        }
        return parts.toList()
    }
}
