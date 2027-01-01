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

    /** How long [readLine] may wait from now on, in ms (0: forever); past it the read fails with an IOException. */
    fun setReadTimeout(ms: Int) {}
}

sealed interface DaemonResult<out T> {
    data class Ok<T>(val value: T) : DaemonResult<T>

    /** [code] is the protocol's error code, or [DaemonClient.UNREACHABLE]; [message] its English detail for logs. */
    data class Failed(val code: String, val message: String = "") : DaemonResult<Nothing>
}

/**
 * A container, as `list` shows it; [user] is the person's account inside (home /home/<user>). With [isOwnHome] the
 * home is the container's own and Android's storage is at /mnt/android instead (PcTerminal, "Own home").
 * [microphone] is the person's choice for its microphone ([MicChoice]: allow, ask or deny).
 */
data class LinuxContainer(
    val name: String,
    val isRunning: Boolean,
    val user: String = "",
    val isOwnHome: Boolean = false,
    val microphone: String = MicChoice.ALLOW,
)

/** A [Desktop Action] of an app: a jump list entry. [execArgs] keeps the field codes (DesktopExec.expand). */
data class LinuxAppAction(val id: String, val name: String, val argv: List<String>, val execArgs: List<String>)

/**
 * A desktop entry of a container, as `apps` lists it (version 2, PROTOCOL.md). [execArgs] is Exec with its
 * field codes, empty from a daemon that only answers version 1; [isHidden] is NoDisplay=true (opens files,
 * no launcher entry); [workDir] is Path=; [file] the desktop file inside the container; [source] "user",
 * "system", "flatpak" or "flatpak-user"; [user] the container's account, filled from `list`; [isMultiWindow] the
 * desktop file says `SingleMainWindow=false` (`multi_window`): a second click may open a second copy.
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
    val isMultiWindow: Boolean = false,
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

/** An app started with `exec` and `"track":true`: [launch] is the id for `launch_status`, null from a daemon that does not follow launches. */
data class TrackedLaunch(val pid: Long, val launch: String?)

/**
 * How a followed launch ended (PROTOCOL.md, `exec` with `track`, and `launch_status`): its exit [status] (-1 when
 * [signal] ended it), how long it ran and the end of its stderr.
 */
data class LaunchExit(val status: Int, val signal: Int, val elapsedMs: Long, val stderr: String) {
    /** Ended with an error or by a signal; a status of 0 is a launcher that handed over to another process. */
    val isFailure: Boolean get() = status != 0

    /** The last [max] lines of [stderr] that are not blank. */
    fun lastLines(max: Int): List<String> = stderr.lines().filter { it.isNotBlank() }.takeLast(max)
}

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

    /** Runs [argv] without a terminal, in [cwd] (null: the home). */
    fun exec(container: String, argv: List<String>, env: Map<String, String>, cwd: String? = null): DaemonResult<Long> {
        val fields = mapOf("cmd" to "exec", "name" to container, "argv" to argv, "env" to env, "pty" to false) +
            listOfNotNull(cwd?.let { "cwd" to it })
        return request(fields) { reply -> (reply["pid"] as? Number)?.toLong() ?: 0L }
    }

    /**
     * Runs [argv] like [exec], followed by the daemon: the reply carries the launch id, and [awaitExit] then reads
     * how it ended on this connection. Keep the connection for this launch only (PROTOCOL.md, `exec`).
     */
    fun execTracked(container: String, argv: List<String>, env: Map<String, String>, cwd: String? = null): DaemonResult<TrackedLaunch> {
        val fields = mapOf("cmd" to "exec", "name" to container, "argv" to argv, "env" to env, "pty" to false, "track" to true) +
            listOfNotNull(cwd?.let { "cwd" to it })
        return request(fields) { reply ->
            TrackedLaunch((reply["pid"] as? Number)?.toLong() ?: 0L, (reply["launch"] as? String)?.ifEmpty { null })
        }
    }

    /**
     * After [execTracked]: the `exit` event of the launch, when the command ends within [timeoutMs] (the daemon sends
     * it only within 120 s). Null on a timeout, when the daemon hung up or sent something else.
     */
    fun awaitExit(timeoutMs: Int): LaunchExit? = try {
        transport.setReadTimeout(timeoutMs)
        readExitEvent()
    } catch (e: IOException) {
        null
    }

    private fun readExitEvent(): LaunchExit? {
        val launchId = nextId - 1
        while (true) {
            val line = transport.readLine() ?: return null
            val event = Json.parseOrNull(line) as? Map<*, *> ?: return null
            if (event["event"] != "exit" || (event["id"] as? Number)?.toLong() != launchId) continue
            return event.toExit()
        }
    }

    /**
     * How the launch [launch] ended, waiting at most [waitMs] (10 s at most) for it; null in the result while it runs.
     * Records are kept an hour (PROTOCOL.md, `launch_status`).
     */
    fun launchStatus(launch: String, waitMs: Int): DaemonResult<LaunchExit?> =
        request(mapOf("cmd" to "launch_status", "launch" to launch, "wait_ms" to waitMs.coerceIn(0, MAX_STATUS_WAIT_MS))) { reply ->
            reply.takeIf { it["state"] == "exited" }?.toExit()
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

    /**
     * Follows the containers' desktop files (PROTOCOL.md, `watch_apps`): [onWatching] gets the running containers named
     * in the reply, then [onChanged] each `apps_changed` event (the container and its reason: "files", "started" or
     * "stopped") until the daemon hangs up or the connection is closed. Blocks all that time: give it a connection of
     * its own. The result is the failure of the request (`bad_request` from a daemon without the watch), or
     * [UNREACHABLE] once the watch ended.
     */
    fun watchApps(onWatching: (List<String>) -> Unit, onChanged: (container: String, reason: String) -> Unit): DaemonResult<Unit> {
        val watching = request(mapOf("cmd" to "watch_apps")) { reply -> (reply["containers"] as? List<*>).orEmpty().filterIsInstance<String>() }
        val names = (watching as? DaemonResult.Ok)?.value ?: return watching as DaemonResult.Failed
        onWatching(names)
        return try {
            readAppEvents(onChanged)
        } catch (e: IOException) {
            DaemonResult.Failed(UNREACHABLE)
        }
    }

    private fun readAppEvents(onChanged: (container: String, reason: String) -> Unit): DaemonResult<Unit> {
        while (true) {
            val line = transport.readLine() ?: return DaemonResult.Failed(UNREACHABLE)
            val event = Json.parseOrNull(line) as? Map<*, *> ?: continue
            val name = event["name"] as? String ?: continue
            if (event["event"] == APPS_CHANGED) onChanged(name, event["reason"] as? String ?: REASON_FILES)
        }
    }

    /** Android's settings for the containers ([AndroidSettings]); the number of running containers updated. */
    fun settings(values: AndroidSettings): DaemonResult<Int> =
        request(mapOf("cmd" to "settings") + values.toFields()) { reply -> (reply["applied"] as? Number)?.toInt() ?: 0 }

    /** The person's microphone choice for [container] ([MicChoice]), kept by the daemon (`container_options`). */
    fun saveMicrophone(container: String, choice: String): DaemonResult<Unit> =
        request(mapOf("cmd" to "container_options", "name" to container, "microphone" to choice)) { }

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
            if (reply["ok"] != true) {
                return DaemonResult.Failed(reply["error"] as? String ?: BAD_REPLY, reply["message"] as? String ?: "")
            }
            return DaemonResult.Ok(build(reply))
        }
    }

    private fun Map<*, *>.toExit() = LaunchExit(
        (this["status"] as? Number)?.toInt() ?: 0,
        (this["signal"] as? Number)?.toInt() ?: 0,
        (this["elapsed_ms"] as? Number)?.toLong() ?: 0L,
        this["stderr"] as? String ?: "",
    )

    private fun Map<*, *>.toContainer(): LinuxContainer? {
        val name = this["name"] as? String ?: return null
        return LinuxContainer(
            name,
            this["state"] == "running",
            this["user"] as? String ?: "",
            this["own_home"] == true,
            this["microphone"] as? String ?: MicChoice.ALLOW,
        )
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
            isMultiWindow = this["multi_window"] == true,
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

        /** The protocol's error codes a client acts on. */
        const val BAD_REQUEST = "bad_request"
        const val IO = "io"

        private const val APPS_CHANGED = "apps_changed"
        private const val REASON_FILES = "files"
        const val BAD_REPLY = "bad_reply"

        /** The `apps` reply version asked for (PROTOCOL.md, "apps"). */
        private const val APPS_VERSION = 2

        /** The longest `wait_ms` `launch_status` takes. */
        const val MAX_STATUS_WAIT_MS = 10_000
    }
}
