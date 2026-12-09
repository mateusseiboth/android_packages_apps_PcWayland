package org.lineageos.pcwayland

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.DaemonResult
import org.lineageos.pcwayland.core.LinuxPackage
import org.lineageos.pcwayland.core.LinuxPackages
import java.io.FileDescriptor
import java.io.FileInputStream
import java.io.IOException

/**
 * Removes a Linux app with its container's package manager (README, "Uninstalling"): finds the package
 * that installed its desktop entry, removes it as the package manager wants (root for the distro's
 * packages), shows the progress in a notification and refreshes the launcher. Blocking: off the main thread.
 */
object Uninstaller {
    private const val CHANNEL = "uninstall"
    private const val UPDATE_MS = 500L

    /** The package of [entry], or null when it has none or the container could not be asked. */
    fun findPackage(entry: AppShortcut): LinuxPackage? {
        val argv = LinuxPackages.ownerArgv(entry.app) ?: return null
        return LinuxPackages.parseOwner(runForOutput(entry, argv, null, emptyMap()) { } ?: return null)
    }

    /** Removes [pkg] on a thread of its own, with a notification that follows it. */
    fun start(context: Context, entry: AppShortcut, pkg: LinuxPackage) {
        val app = context.applicationContext
        Thread { uninstall(app, entry, pkg) }.start()
    }

    private fun uninstall(context: Context, entry: AppShortcut, pkg: LinuxPackage) {
        val notifications = context.getSystemService(NotificationManager::class.java)
        notifications.createNotificationChannel(
            NotificationChannel(CHANNEL, context.getString(R.string.uninstall_channel), NotificationManager.IMPORTANCE_LOW),
        )
        val id = entry.id.hashCode()
        val title = context.getString(R.string.uninstall_running, entry.label)
        notifications.notify(id, progressOf(context, title, ""))
        val command = LinuxPackages.removeCommand(entry.app, pkg)
        var lastUpdate = 0L
        command?.let {
            runForOutput(entry, it.argv, it.user, LinuxPackages.REMOVE_ENVIRONMENT) { output ->
                val now = SystemClock.elapsedRealtime()
                if (now - lastUpdate < UPDATE_MS) return@runForOutput
                lastUpdate = now
                notifications.notify(id, progressOf(context, title, LinuxPackages.lastLineOf(output)))
            }
        }
        // A pty gives no exit status: the package is gone when the entry's owner, asked again, is another.
        val ownerAfter = LinuxPackages.ownerArgv(entry.app)?.let { runForOutput(entry, it, null, emptyMap()) { } }
        val isRemoved = command != null && ownerAfter != null && LinuxPackages.parseOwner(ownerAfter)?.name != pkg.name
        val done = if (isRemoved) R.string.uninstall_done else R.string.uninstall_failed
        notifications.notify(id, resultOf(context, context.getString(done, entry.label)))
        if (isRemoved) ShortcutSync(context).run()
    }

    /** Runs [argv] in the app's container with a pty; the whole output, or null when it could not run. */
    private fun runForOutput(
        entry: AppShortcut,
        argv: List<String>,
        user: String?,
        env: Map<String, String>,
        onOutput: (String) -> Unit,
    ): String? {
        val started = DaemonConnection.withClient { it.execPty(entry.app.container, argv, user, env) }
        val pty = (started as? DaemonResult.Ok)?.value?.pty ?: return null
        return readAll(pty, onOutput)
    }

    // Until the command ends: its side of the pty closes, and reading fails with EIO.
    private fun readAll(pty: FileDescriptor, onOutput: (String) -> Unit): String {
        val output = StringBuilder()
        val buffer = ByteArray(4096)
        ParcelFileDescriptor.dup(pty).use { copy ->
            FileInputStream(copy.fileDescriptor).use { input ->
                while (true) {
                    val n = try { input.read(buffer) } catch (e: IOException) { -1 }
                    if (n < 0) break
                    output.append(String(buffer, 0, n, Charsets.UTF_8))
                    onOutput(output.takeLast(OUTPUT_TAIL).toString())
                }
            }
        }
        runCatching { android.system.Os.close(pty) }
        return output.toString()
    }

    private const val OUTPUT_TAIL = 4096

    private fun progressOf(context: Context, title: String, text: String): Notification =
        Notification.Builder(context, CHANNEL)
            .setSmallIcon(android.R.drawable.ic_menu_delete)
            .setContentTitle(title)
            .setContentText(text)
            .setProgress(0, 0, true)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .build()

    private fun resultOf(context: Context, title: String): Notification =
        Notification.Builder(context, CHANNEL)
            .setSmallIcon(android.R.drawable.ic_menu_delete)
            .setContentTitle(title)
            .setAutoCancel(true)
            .build()
}
