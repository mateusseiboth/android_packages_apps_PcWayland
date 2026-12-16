package org.lineageos.pcwayland.core

import java.net.URI

/** What a container asked Android to open. */
sealed interface OpenTarget {
    /** A web or mail link, for Android's default app of its scheme. */
    data class Link(val uri: String) : OpenTarget

    /** A file or folder of the shared home, relative to it: Android's storage (empty for the home itself). */
    data class HomeFile(val path: String) : OpenTarget
}

/**
 * The xdg-open contract with the containers: the bundle's xdg-open (packages/apps/PcWayland/x11/xdg-open,
 * /run/pc-x11/bin/xdg-open inside) writes one line per request into a FIFO next to the Wayland socket
 * (/run/pc-wayland/open): the caller's home, a tab, then a URL or an absolute path. A line is at most
 * [MAX_LINE_BYTES], so writers never interleave (PIPE_BUF).
 */
object OpenRequest {
    const val FIFO_NAME = "open"
    const val MAX_LINE_BYTES = 4096

    /**
     * The person's files are their container home: /home/<user> is Android's storage (PcTerminal, Sharing), or
     * /mnt/android when the container has its own home. The caller sends PC_STORAGE as its "home".
     */
    private const val HOMES = "/home/"
    private val SCHEME = Regex("^([A-Za-z][A-Za-z0-9+.-]*):")

    // Links any app may open. Others (intent:, content:, javascript:, app schemes) are refused: the
    // compositor runs as the system uid, which reaches components an ordinary app cannot.
    private val LINK_SCHEMES = setOf("http", "https", "mailto")
    private val LOCAL_HOSTS = setOf("", "localhost")

    private val RESOLVERS: Map<String, (String, String) -> OpenTarget?> =
        mapOf<String, (String, String) -> OpenTarget?>(
            "" to { home, path -> homeFileOf(home, path) },
            "file" to { home, uri -> pathOfFileUri(uri)?.let { homeFileOf(home, it) } },
        ) + LINK_SCHEMES.associateWith { { _: String, uri: String -> OpenTarget.Link(uri) } }

    fun fifoPath(socketRoot: String, user: Int) = "$socketRoot/$user/$FIFO_NAME"

    /** The target of one line, or null when it is malformed or not something Android may open. */
    fun parse(line: String): OpenTarget? {
        val parts = line.split('\t', limit = 2)
        if (parts.size != 2 || parts[1].isEmpty()) return null
        val (home, target) = parts
        val scheme = SCHEME.find(target)?.groupValues?.get(1)?.lowercase().orEmpty()
        return RESOLVERS[scheme]?.invoke(home, target)
    }

    private fun pathOfFileUri(uri: String): String? {
        val parsed = runCatching { URI(uri) }.getOrNull() ?: return null
        if (parsed.host.orEmpty() !in LOCAL_HOSTS) return null
        return parsed.path
    }

    // Only inside the shared home: everything else of the container is not on Android's side.
    private fun homeFileOf(home: String, path: String): OpenTarget? {
        if (!(home.startsWith(HOMES) || home == OpenWith.ANDROID_STORAGE) || !path.startsWith("/")) return null
        val homeParts = normalizedParts(home) ?: return null
        val pathParts = normalizedParts(path) ?: return null
        if (homeParts.size < 2 || pathParts.take(homeParts.size) != homeParts) return null
        return OpenTarget.HomeFile(pathParts.drop(homeParts.size).joinToString("/"))
    }

    // "." and empty parts dropped, ".." applied; null when it climbs above the root.
    private fun normalizedParts(path: String): List<String>? {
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

/** Bytes read from the FIFO, cut into lines (UTF-8, without the newline). A line too long is dropped whole. */
class RequestLines(private val maxBytes: Int = OpenRequest.MAX_LINE_BYTES) {
    private val pending = java.io.ByteArrayOutputStream()
    private var isTooLong = false

    /** The first [count] of [bytes] were read; returns the lines they complete. */
    fun add(bytes: ByteArray, count: Int): List<String> {
        val lines = mutableListOf<String>()
        for (i in 0 until count) {
            if (bytes[i] != NEWLINE) {
                append(bytes[i])
                continue
            }
            if (!isTooLong) lines += String(pending.toByteArray(), Charsets.UTF_8)
            pending.reset()
            isTooLong = false
        }
        return lines
    }

    private fun append(byte: Byte) {
        if (isTooLong) return
        if (pending.size() >= maxBytes) {
            isTooLong = true
            pending.reset()
            return
        }
        pending.write(byte.toInt())
    }

    private companion object {
        const val NEWLINE = '\n'.code.toByte()
    }
}
