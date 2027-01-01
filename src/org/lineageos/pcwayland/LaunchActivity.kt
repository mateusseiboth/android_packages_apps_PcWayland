package org.lineageos.pcwayland

import android.app.Activity
import android.app.ActivityOptions
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.os.Bundle
import android.os.SystemClock
import android.util.Log
import android.widget.Toast
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.DaemonClient
import org.lineageos.pcwayland.core.DaemonResult
import org.lineageos.pcwayland.core.DesktopExec
import org.lineageos.pcwayland.core.Launch
import org.lineageos.pcwayland.core.LaunchExit
import org.lineageos.pcwayland.core.VpnNetwork
import java.io.FileDescriptor

/**
 * What a Linux app's launcher entry opens: asks pc-containerd to run the app and goes away. The app's
 * window then comes back from the compositor as its own WindowActivity; until it does, [LaunchNotice] shows
 * that the app is opening. Through the LaunchAction alias
 * (only launchers may start it), Launcher3's jump list opens one of the app's actions.
 */
class LaunchActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // A copy Android recreated for a configuration change the manifest does not list: the first one
        // already ran the app (savedInstanceState is null here, since finish() came first).
        if (lastNonConfigurationInstance != null) return finish()
        val id = intent.getStringExtra(EXTRA_SHORTCUT)
        val action = intent.getStringExtra(EXTRA_ACTION)
        // The launcher or taskbar that started this is on a display: the app's window opens on it too.
        val displayId = intent.getIntExtra(EXTRA_DISPLAY, display.displayId)
        finish()
        Log.i(TAG, "launch $id from display $displayId")
        if (id != null) launch(applicationContext, id, action, displayId = displayId)
    }

    override fun onRetainNonConfigurationInstance(): Any = LAUNCHED

    companion object {
        const val EXTRA_SHORTCUT = "org.lineageos.pcwayland.extra.SHORTCUT"
        private const val TAG = "PcWayland"
        private val LAUNCHED = Any()
        const val EXTRA_ACTION = "org.lineageos.pcwayland.extra.ACTION"

        /** The display the launch is for, when the caller knows it better than the display this Activity landed on. */
        const val EXTRA_DISPLAY = "org.lineageos.pcwayland.extra.DISPLAY"

        // PcTerminal runs a Linux app made for a terminal in a new tab (its MainActivity, RunActivity).
        private const val TERMINAL_PACKAGE = "org.lineageos.pcterminal"
        private const val TERMINAL_RUN = "org.lineageos.pcterminal.RunActivity"
        private const val TERMINAL_NETWORK_POLICY = "org.lineageos.pcterminal.NetworkPolicyService"
        private const val ACTION_RUN = "org.lineageos.pcterminal.action.RUN"
        private const val EXTRA_CONTAINER = "org.lineageos.pcterminal.extra.CONTAINER"
        private const val EXTRA_ARGV = "org.lineageos.pcterminal.extra.ARGV"
        private const val EXTRA_CWD = "org.lineageos.pcterminal.extra.CWD"

        fun intentFor(context: Context, shortcutId: String): Intent =
            Intent(context, LaunchActivity::class.java)
                .setAction(Intent.ACTION_VIEW)
                .putExtra(EXTRA_SHORTCUT, shortcutId)

        /**
         * Runs the app of [shortcutId] (only apps the catalog knows: never an argv from an intent), or its
         * action [actionId], with [files] (paths inside its container) in place of its Exec field codes.
         * [displayId] is the display it was launched from (null: unknown): the window opens there.
         */
        fun launch(
            context: Context, shortcutId: String, actionId: String? = null, files: List<String> = emptyList(),
            displayId: Int? = null,
        ) {
            val shortcut = AppCatalog(context).find(shortcutId) ?: return
            val commands = DesktopExec.commandsOf(shortcut.app, actionId, files)
            if (commands.isEmpty()) return toast(context, context.getString(R.string.launch_failed, shortcut.label))
            if (shortcut.app.isTerminal) return commands.forEach { openInTerminal(context, shortcut, it, displayId) }
            // Files and actions are different requests from the one still opening; a desktop file that allows several copies too.
            val isRepeatable = shortcut.app.isMultiWindow || files.isNotEmpty() || actionId != null
            if (!LaunchNotice.begin(context, shortcut, isRepeatable)) return
            displayId?.let { (context.applicationContext as WaylandApp).windows.expectLaunchOn(shortcut.id, it) }
            Thread { run(context, shortcut, commands) }.start()
        }

        // The container comes up once; then each command runs on a connection of its own, which stays open to hear
        // how it ended (README, "Opening an app").
        private fun run(context: Context, shortcut: AppShortcut, commands: List<List<String>>) {
            val isPrepared = DaemonConnection.withClient { client -> prepare(context, shortcut, client) }
            if (isPrepared != true) return fail(context, shortcut, null)
            commands.forEach { argv -> Thread { runTracked(context, shortcut, argv) }.start() }
        }

        // Null when the compositor cannot serve, so the app would have no screen to open on.
        private fun prepare(context: Context, shortcut: AppShortcut, client: DaemonClient<FileDescriptor>): Boolean? {
            val app = context.applicationContext as WaylandApp
            // Connecting makes pc-containerd create the socket folder: serve before the app connects.
            if (!app.ensureCompositor()) return null
            askNetworkPolicy(context)
            // The network first: the container may be stopped, or running on an older network. The VPN goes
            // along so the app follows it like one started from the Terminal (the container's own setting).
            val isStopped = (client.containers() as? DaemonResult.Ok)?.value
                ?.firstOrNull { it.name == shortcut.app.container }?.isRunning == false
            if (isStopped) LaunchNotice.showStarting(context, shortcut)
            client.start(shortcut.app.container, findDnsServers(context), findVpnNetwork(context))
            if (isStopped) LaunchNotice.showOpening(context, shortcut)
            // The launcher's apps are followed only while a container runs: this one does now.
            if (isStopped) CompositorService.wakeAppWatch()
            return true
        }

        private fun runTracked(context: Context, shortcut: AppShortcut, argv: List<String>) {
            val result = DaemonConnection.withClient { client ->
                client.execTracked(shortcut.app.container, argv, Launch.environment(), shortcut.app.workDir).also { started ->
                    (started as? DaemonResult.Ok)?.value?.launch?.let { followExit(context, shortcut, client, it) }
                }
            }
            if (result is DaemonResult.Ok) return
            fail(context, shortcut, result)
        }

        // Blocks until the app ends or the daemon stops following it (120 s). A connection that broke before that
        // asks launch_status on a new one.
        private fun followExit(context: Context, shortcut: AppShortcut, client: DaemonClient<FileDescriptor>, launch: String) {
            val startedAt = SystemClock.elapsedRealtime()
            val exit = client.awaitExit(EXIT_WAIT_MS) ?: readLaunchStatus(launch, startedAt)
            exit?.takeIf { it.isFailure }?.let { LaunchNotice.onClosed(context, shortcut, it) }
        }

        private fun readLaunchStatus(launch: String, startedAt: Long): LaunchExit? {
            if (SystemClock.elapsedRealtime() - startedAt >= TRACK_MS) return null
            val status = DaemonConnection.withClient { it.launchStatus(launch, DaemonClient.MAX_STATUS_WAIT_MS) }
            return (status as? DaemonResult.Ok)?.value
        }

        private fun fail(context: Context, shortcut: AppShortcut, result: DaemonResult<*>?) {
            val app = context.applicationContext as WaylandApp
            (result as? DaemonResult.Failed)?.let { Log.w(TAG, "launch ${shortcut.id} failed: ${it.code} ${it.message}") }
            LaunchNotice.cancel(context, shortcut.id)
            val message = when {
                result == null && !app.ensureCompositor() -> context.getString(R.string.windows_unavailable)
                result == null -> context.getString(R.string.daemon_unreachable)
                else -> context.getString(R.string.launch_failed, shortcut.label)
            }
            toast(context, message)
        }

        /** How long pc-containerd follows a launch on its connection (PROTOCOL.md, `exec` `track`). */
        private const val TRACK_MS = 120_000L

        /** A little past [TRACK_MS], so an event sent at its end is still read. */
        private const val EXIT_WAIT_MS = 125_000

        // PcTerminal's service keeps the containers on the VPN after this launch; it checks itself that a container exists.
        private fun askNetworkPolicy(context: Context) {
            val intent = Intent().setClassName(TERMINAL_PACKAGE, TERMINAL_NETWORK_POLICY)
            runCatching { context.startService(intent) }
        }

        private fun openInTerminal(context: Context, shortcut: AppShortcut, argv: List<String>, displayId: Int?) {
            val intent = Intent(ACTION_RUN)
                .setClassName(TERMINAL_PACKAGE, TERMINAL_RUN)
                .putExtra(EXTRA_CONTAINER, shortcut.app.container)
                .putExtra(EXTRA_ARGV, argv.toTypedArray())
                .putExtra(EXTRA_CWD, shortcut.app.workDir)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            val options = displayId?.let { ActivityOptions.makeBasic().setLaunchDisplayId(it).toBundle() }
            try {
                context.startActivity(intent, options)
            } catch (e: ActivityNotFoundException) {
                toast(context, context.getString(R.string.launch_failed, shortcut.label))
            }
        }

        private fun toast(context: Context, message: String) {
            context.mainExecutor.execute { Toast.makeText(context, message, Toast.LENGTH_LONG).show() }
        }
    }
}

/**
 * The name servers of the network the containers use, for their resolv.conf (at most three, no scoped addresses).
 * Same choice as PcTerminal's: for containers that bypass the VPN, a VPN's own name server is not one they can reach
 * (the daemon swaps in [findVpnNetwork]'s servers when they follow it).
 */
fun findDnsServers(context: Context): List<String> {
    val connectivity = context.getSystemService(ConnectivityManager::class.java) ?: return emptyList()
    val properties = findContainerNetwork(connectivity)?.let(connectivity::getLinkProperties) ?: return emptyList()
    return properties.dnsServers.mapNotNull { it.hostAddress }.filterNot { '%' in it }.take(MAX_DNS)
}

/**
 * The active network when it is a VPN: its netd id (read from the network handle, `netId << 32 | 0xcafed00d`) and
 * its name servers. Same choice as PcTerminal's `findVpnNetwork`; pc-containerd decides whether the containers follow it.
 */
fun findVpnNetwork(context: Context): VpnNetwork {
    val connectivity = context.getSystemService(ConnectivityManager::class.java) ?: return VpnNetwork.NONE
    val active = connectivity.activeNetwork?.takeIf { isVpn(connectivity, it) } ?: return VpnNetwork.NONE
    val netId = (active.networkHandle shr NET_ID_SHIFT).toInt()
    val dns = connectivity.getLinkProperties(active)?.dnsServers.orEmpty().mapNotNull { it.hostAddress }.filterNot { '%' in it }.take(MAX_DNS)
    return VpnNetwork(netId, dns)
}

private fun findContainerNetwork(connectivity: ConnectivityManager): Network? {
    val active = connectivity.activeNetwork ?: return null
    if (!isVpn(connectivity, active)) return active
    @Suppress("DEPRECATION")
    return connectivity.allNetworks.firstOrNull { isPhysicalInternet(connectivity, it) } ?: active
}

private fun isVpn(connectivity: ConnectivityManager, network: Network): Boolean =
    connectivity.getNetworkCapabilities(network)?.hasTransport(NetworkCapabilities.TRANSPORT_VPN) == true

private fun isPhysicalInternet(connectivity: ConnectivityManager, network: Network): Boolean {
    val capabilities = connectivity.getNetworkCapabilities(network) ?: return false
    return capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN) &&
        capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
}

private const val MAX_DNS = 3
private const val NET_ID_SHIFT = 32
