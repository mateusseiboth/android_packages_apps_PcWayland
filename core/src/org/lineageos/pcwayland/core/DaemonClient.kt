package org.lineageos.pcwayland.core

import java.io.IOException

/**
 * One connection to pc-containerd (packages/apps/PcTerminal/containerd/PROTOCOL.md). [F] is how the
 * platform holds a file descriptor. Implementations block: call them off the main thread.
 */
interface DaemonTransport<F> {
    fun send(line: String, fd: F?)

    /** The next line without its newline, or null when the daemon hung up. */
    fun readLine(): String?

    /** The fd that came with the last line read, once. */
    fun takeFd(): F?
}

sealed interface DaemonResult<out T> {
    data class Ok<T>(val value: T) : DaemonResult<T>

    /** [code] is the protocol's error code, or [DaemonClient.UNREACHABLE]. */
    data class Failed(val code: String) : DaemonResult<Nothing>
}

/** A container, as `list` shows it. */
data class LinuxContainer(val name: String, val isRunning: Boolean)

/** A desktop entry of a container, as `apps` lists it. */
data class LinuxApp(
    val container: String,
    val id: String,
    val name: String,
    val argv: List<String>,
    val iconFormat: String?,
    val isTerminal: Boolean,
)

data class IconFile<F>(val fd: F, val format: String)

class DaemonClient<F>(private val transport: DaemonTransport<F>) {
    private var nextId = 1L

    fun containers(): DaemonResult<List<LinuxContainer>> = request(mapOf("cmd" to "list")) { reply ->
        (reply["containers"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toContainer() }
    }

    fun apps(container: String, locale: String?): DaemonResult<List<LinuxApp>> {
        val fields = mapOf("cmd" to "apps", "name" to container) + listOfNotNull(locale?.let { "locale" to it })
        return request(fields) { reply ->
            (reply["apps"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toApp(container) }
        }
    }

    fun icon(container: String, appId: String): DaemonResult<IconFile<F>> =
        request(mapOf("cmd" to "icon", "name" to container, "app" to appId)) { reply ->
            IconFile(transport.takeFd() ?: throw IOException("no icon fd"), reply["format"] as? String ?: "")
        }

    fun exec(container: String, argv: List<String>, env: Map<String, String>): DaemonResult<Long> =
        request(mapOf("cmd" to "exec", "name" to container, "argv" to argv, "env" to env, "pty" to false)) { reply ->
            (reply["pid"] as? Number)?.toLong() ?: 0L
        }

    private fun <T> request(fields: Map<String, Any?>, build: (Map<*, *>) -> T): DaemonResult<T> = try {
        transport.send(Json.write(mapOf("id" to nextId++) + fields) + "\n", null)
        readReply(build)
    } catch (e: IOException) {
        DaemonResult.Failed(UNREACHABLE)
    }

    private fun <T> readReply(build: (Map<*, *>) -> T): DaemonResult<T> {
        while (true) {
            val line = transport.readLine() ?: return DaemonResult.Failed(UNREACHABLE)
            val reply = Json.parseOrNull(line) as? Map<*, *> ?: return DaemonResult.Failed(BAD_REPLY)
            if (reply.containsKey("event")) continue
            if (reply["ok"] != true) return DaemonResult.Failed(reply["error"] as? String ?: BAD_REPLY)
            return DaemonResult.Ok(build(reply))
        }
    }

    private fun Map<*, *>.toContainer(): LinuxContainer? {
        val name = this["name"] as? String ?: return null
        return LinuxContainer(name, this["state"] == "running")
    }

    private fun Map<*, *>.toApp(container: String): LinuxApp? {
        val id = this["id"] as? String ?: return null
        val argv = (this["argv"] as? List<*>)?.filterIsInstance<String>().orEmpty()
        return LinuxApp(
            container,
            id,
            this["name"] as? String ?: id,
            argv.ifEmpty { DesktopExec.argvOf(this["exec"] as? String ?: "") },
            this["icon_format"] as? String,
            this["terminal"] == true,
        )
    }

    companion object {
        const val UNREACHABLE = "unreachable"
        const val BAD_REPLY = "bad_reply"
    }
}
