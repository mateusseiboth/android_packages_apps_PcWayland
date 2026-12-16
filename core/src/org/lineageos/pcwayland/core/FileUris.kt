package org.lineageos.pcwayland.core

/**
 * The text/uri-list of the files that cross between Android and the Linux apps (a dragged or copied file
 * list), and where those files are: the shared home, "/home/<user>" in a container, is the user's Android
 * storage.
 */
object FileUris {
    private const val SCHEME = "file://"
    private const val HOME_ROOT = "/home/"
    private val UNRESERVED = (('a'..'z') + ('A'..'Z') + ('0'..'9') + "-._~/").toSet()

    /** The container paths a uri-list names: its file: URIs of this machine; comments and other URIs are skipped. */
    fun pathsOf(uriList: String): List<String> =
        uriList.lineSequence().map { it.trim() }.filter { it.startsWith(SCHEME) }.mapNotNull(::pathOf).toList()

    /** The list as the Linux apps read it: one URI per line, each ended by CR LF. */
    fun uriListOf(paths: List<String>): String = paths.joinToString("") { SCHEME + encode(it) + "\r\n" }

    /**
     * Where [path] is in the storage ("Download/a.txt" for "/home/ana/Download/a.txt", or for
     * "/mnt/android/Download/a.txt" in a container with its own home); null when it is not in the storage or
     * climbs out of it.
     */
    fun storagePathOf(path: String): String? {
        val inside = when {
            path.startsWith(OpenWith.ANDROID_STORAGE + "/") -> path.removePrefix(OpenWith.ANDROID_STORAGE).split('/')
            path.startsWith(HOME_ROOT) -> path.removePrefix(HOME_ROOT).split('/').drop(1)
            else -> return null
        }.filter { it.isNotEmpty() && it != "." }
        return inside.takeIf { it.isNotEmpty() && ".." !in it }?.joinToString("/")
    }

    // "file:///a/b", or "file://localhost/a/b" as some apps write it.
    private fun pathOf(uri: String): String? {
        val rest = uri.removePrefix(SCHEME)
        val path = rest.takeIf { it.startsWith("/") } ?: rest.removePrefix("localhost").takeIf { it.startsWith("/") } ?: return null
        return decode(path)
    }

    private fun encode(path: String): String = buildString {
        path.toByteArray().forEach { byte ->
            val char = (byte.toInt() and 0xff).toChar()
            if (char in UNRESERVED) append(char) else append("%%%02X".format(byte.toInt() and 0xff))
        }
    }

    private fun decode(text: String): String? {
        val out = java.io.ByteArrayOutputStream()
        var i = 0
        val bytes = text.toByteArray()
        while (i < bytes.size) {
            if (bytes[i] != '%'.code.toByte()) {
                out.write(bytes[i].toInt())
                i++
                continue
            }
            val value = text.substring(i + 1, minOf(i + 3, text.length)).toIntOrNull(16) ?: return null
            out.write(value)
            i += 3
        }
        return out.toString(Charsets.UTF_8.name())
    }
}
