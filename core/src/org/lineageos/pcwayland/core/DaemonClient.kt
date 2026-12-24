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

/**
 * A container, as `list` shows it; [user] is the person's account inside (home /home/<user>). With [isOwnHome] the
 * home is the container's own and Android's storage is at /mnt/android instead (PcTerminal, "Own home").
 */
data class LinuxContainer(val name: String, val isRunning: Boolean, val user: String = "", val isOwnHome: Boolean = false)

/** A [Desktop Action] of an app: a jump list entry. [execArgs] keeps the field codes (DesktopExec.expand). */
data class LinuxAppAction(val id: String, val name: String, val argv: List<String>, val execArgs: List<String>)

/**
 * A desktop entry of a container, as `apps` lists it (version 2, PROTOCOL.md). [execArgs] is Exec with its
 * field codes, empty from a daemon that only answers version 1; [isHidden] is NoDisplay=true (opens files,
 * no launcher entry); [workDir] is Path=; [file] the desktop file inside the container; [source] "user",
 * "system", "flatpak" or "flatpak-user"; [user] the container's account, filled from `list`.
 */
/** The active VPN's netd network id (0 when there is none) and its name servers, as pc-containerd's `start` takes them. */
data class VpnNetwork(val netId: Int, val dns: List<String>) {
    companion object {
        val NONE = VpnNetwork(0, emptyList())
    }
}

data class LinuxApp(
    val container: String,
    val id: String,
    val name: String,
    val argv: List<String>,
    val iconFormat: String?,
    val isTerminal: Boolean,
    val execArgs: List<String> = emptyList(),
    val icon: String = "",
    val startupWmClass: String? = null,
    val categories: List<String> = emptyList(),
    val keywords: List<String> = emptyList(),
    val mimeTypes: List<String> = emptyList(),
    val actions: List<LinuxAppAction> = emptyList(),
    val workDir: String? = null,
    val isHidden: Boolean = false,
    val file: String = "",
    val source: String = "system",
    val flatpak: String? = null,
    val user: String = "",
    val isOwnHome: Boolean = false,
) {
    /** Installed with Flatpak (its desktop file comes from Flatpak's exports), not as a package of the distro. */
    val isFlatpak: Boolean get() = source.startsWith("flatpak") || flatpak != null

    /**
     * What runs, and where: two desktop files of a container with the same Exec are one app under two ids, such
     * as the NoDisplay com.google.Chrome.desktop Google's RPM ships next to google-chrome.desktop for the portal.
     */
    val commandKey: Pair<String, List<String>> get() = container to execArgs.ifEmpty { argv }
}

data class IconFile<F>(val fd: F, val format: String)

/** A command started with a pseudo terminal: its output is read from [pty] until the command ends. */
data class PtyProcess<F>(val pid: Long, val pty: F)

class DaemonClient<F>(private val transport: DaemonTransport<F>) {
    private var nextId = 1L

    fun containers(): DaemonResult<List<LinuxContainer>> = request(mapOf("cmd" to "list")) { reply ->
        (reply["containers"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toContainer() }
    }

    /** Every app, NoDisplay=true ones too (they open files), with the version 2 fields. */
    fun apps(container: String, locale: String?): DaemonResult<List<LinuxApp>> {
        val fields = mapOf("cmd" to "apps", "name" to container, "version" to APPS_VERSION, "all" to true) +
            listOfNotNull(locale?.let { "locale" to it })
        return request(fields) { reply ->
            (reply["apps"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toApp(container) }
        }
    }

    fun icon(container: String, appId: String): DaemonResult<IconFile<F>> =
        request(mapOf("cmd" to "icon", "name" to container, "app" to appId)) { reply ->
            IconFile(transport.takeFd() ?: throw IOException("no icon fd"), reply["format"] as? String ?: "")
        }

    /**
     * Starts [container] (or only its missing session pieces) with [dns] as its name servers, so a Linux app opened
     * from the launcher does not run with the resolv.conf of the last network. An empty [dns] leaves the file as it is.
     * [vpn] is the active VPN (PcTerminal's `start`, PROTOCOL.md): with it the daemon applies the containers' "follow
     * the VPN" setting before the app runs, the same as for an app started from the Terminal. Null leaves the policy.
     */
    fun start(container: String, dns: List<String>, vpn: VpnNetwork? = null): DaemonResult<Unit> =
        request(mapOf("cmd" to "start", "name" to container) + dnsMembers(dns, vpn)) { }

    private fun dnsMembers(dns: List<String>, vpn: VpnNetwork?): Map<String, Any?> =
        (if (dns.isEmpty()) emptyMap() else mapOf("dns" to dns)) +
            (if (vpn == null) emptyMap() else mapOf("vpn_net_id" to vpn.netId, "vpn_dns" to vpn.dns))

    /**
     * Runs [argv] without a terminal, in [cwd] (null: the home). With [log] its output goes to the session's log, which
     * Diagnostics collects (PcTerminal's PROTOCOL.md, exec); else to /dev/null.
     */
    fun exec(container: String, argv: List<String>, env: Map<String, String>, cwd: String? = null, log: Boolean = false): DaemonResult<Long> {
        val fields = mapOf("cmd" to "exec", "name" to container, "argv" to argv, "env" to env, "pty" to false) +
            listOfNotNull(cwd?.let { "cwd" to it }, ("log" to true).takeIf { log })
        return request(fields) { reply -> (reply["pid"] as? Number)?.toLong() ?: 0L }
    }

    /** Runs [argv] as [user] ("root" or null for the container's user) with a pty to read its output from. */
    fun execPty(container: String, argv: List<String>, user: String?, env: Map<String, String> = emptyMap()): DaemonResult<PtyProcess<F>> {
        val fields = mapOf("cmd" to "exec", "name" to container, "argv" to argv, "env" to env, "pty" to true, "rows" to 50, "cols" to 200) +
            listOfNotNull(user?.let { "user" to it })
        return request(fields) { reply ->
            PtyProcess((reply["pid"] as? Number)?.toLong() ?: 0L, transport.takeFd() ?: throw IOException("no pty"))
        }
    }

    /**
     * Ends the app of a window that does not answer a close, by its host [pid] (SIGTERM, SIGKILL after a grace).
     * True in the result when the process is the X11 bridge: nothing was ended and the X11 app must be found.
     */
    fun kill(pid: Int): DaemonResult<Boolean> = request(mapOf("cmd" to "kill", "pid" to pid)) { reply -> reply["x11"] == true }

    /** Android's settings for the containers ([AndroidSettings]); the number of running containers updated. */
    fun settings(values: AndroidSettings): DaemonResult<Int> =
        request(mapOf("cmd" to "settings") + values.toFields()) { reply -> (reply["applied"] as? Number)?.toInt() ?: 0 }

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
        return LinuxContainer(name, this["state"] == "running", this["user"] as? String ?: "", this["own_home"] == true)
    }

    private fun Map<*, *>.toApp(container: String): LinuxApp? {
        val id = this["id"] as? String ?: return null
        return LinuxApp(
            container,
            id,
            this["name"] as? String ?: id,
            argvOf(),
            this["icon_format"] as? String,
            this["terminal"] == true,
            execArgs = strings("exec_args"),
            icon = this["icon"] as? String ?: "",
            startupWmClass = (this["startup_wm_class"] as? String)?.ifEmpty { null },
            categories = strings("categories"),
            keywords = strings("keywords"),
            mimeTypes = strings("mime_types"),
            actions = (this["actions"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toAction() },
            workDir = (this["path"] as? String)?.ifEmpty { null },
            isHidden = this["no_display"] == true,
            file = this["file"] as? String ?: "",
            source = this["source"] as? String ?: "system",
            flatpak = (this["flatpak"] as? String)?.ifEmpty { null },
        )
    }

    private fun Map<*, *>.toAction(): LinuxAppAction? {
        val id = this["id"] as? String ?: return null
        val name = this["name"] as? String ?: return null
        return LinuxAppAction(id, name, argvOf(), strings("exec_args")).takeIf { it.argv.isNotEmpty() }
    }

    private fun Map<*, *>.argvOf(): List<String> = strings("argv").ifEmpty { DesktopExec.argvOf(this["exec"] as? String ?: "") }

    private fun Map<*, *>.strings(key: String): List<String> = (this[key] as? List<*>)?.filterIsInstance<String>().orEmpty()

    companion object {
        const val UNREACHABLE = "unreachable"
        const val BAD_REPLY = "bad_reply"

        /** The `apps` reply version asked for (PROTOCOL.md, "apps"). */
        private const val APPS_VERSION = 2
    }
}
