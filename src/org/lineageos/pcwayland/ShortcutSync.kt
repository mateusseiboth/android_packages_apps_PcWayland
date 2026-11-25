package org.lineageos.pcwayland

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.util.Log
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.DaemonClient
import org.lineageos.pcwayland.core.DaemonResult
import org.lineageos.pcwayland.core.LinuxApp
import org.lineageos.pcwayland.core.ShortcutPlan
import java.io.FileDescriptor
import java.util.Locale

/**
 * Publishes every graphical Linux app as a dynamic shortcut of the "Linux apps" launcher entry
 * (README, "Launcher entries"), with the icon the container ships. Blocking: run it off the main thread.
 */
class ShortcutSync(private val context: Context) {
    private val catalog = AppCatalog(context)
    private val shortcuts = context.getSystemService(ShortcutManager::class.java)
    private var hasNewIcons = false

    /** False when pc-containerd could not be asked. */
    fun run(): Boolean {
        val apps = DaemonConnection.withClient { client -> readApps(client)?.also { fetchIcons(client, it) } } ?: return false
        val plan = ShortcutPlan.of(apps, shortcuts.dynamicShortcuts.map { it.id }.toSet())
        catalog.save(plan.publish)
        publish(plan)
        return true
    }

    private fun readApps(client: DaemonClient<FileDescriptor>): List<LinuxApp>? {
        val containers = client.containers() as? DaemonResult.Ok ?: return null
        val locale = Locale.getDefault().let { "${it.language}_${it.country}" }
        return containers.value.flatMap { name -> (client.apps(name, locale) as? DaemonResult.Ok)?.value.orEmpty() }
    }

    private fun fetchIcons(client: DaemonClient<FileDescriptor>, apps: List<LinuxApp>) {
        for (app in apps.filter { it.iconFormat in DRAWN_FORMATS }) {
            val id = AppShortcut.idOf(app)
            if (catalog.hasIcon(id)) continue
            val icon = client.icon(app.container, app.id) as? DaemonResult.Ok ?: continue
            runCatching { catalog.storeIcon(id, icon.value.fd, icon.value.format) }
                .onSuccess { hasNewIcons = hasNewIcons || catalog.hasIcon(id) }
                .onFailure { Log.w(TAG, "icon of $id: ${it.message}") }
        }
    }

    // Publishing makes every launcher reload the entries: only when something changed.
    private fun publish(plan: ShortcutPlan) {
        val published = shortcuts.dynamicShortcuts.associate { it.id to it.shortLabel.toString() }
        if (plan.isSameAs(published) && plan.remove.isEmpty() && !hasNewIcons) return
        val groups = plan.byHost(shortcuts.maxShortcutCountPerActivity, HOSTS.size)
        val shown = groups.sumOf { it.size }
        if (shown < plan.publish.size) Log.w(TAG, "${plan.publish.size} Linux apps, the launcher takes $shown")
        val infos = groups.flatMapIndexed { host, group -> group.mapIndexed { rank, s -> infoOf(s, rank, HOSTS[host]) } }
        shortcuts.setDynamicShortcuts(infos)
        if (plan.remove.isNotEmpty()) shortcuts.disableShortcuts(plan.remove.toList())
    }

    private fun infoOf(shortcut: AppShortcut, rank: Int, host: String): ShortcutInfo =
        ShortcutInfo.Builder(context, shortcut.id)
            .setShortLabel(shortcut.label)
            .setLongLabel(shortcut.label)
            .setIcon(catalog.iconFor(shortcut))
            .setRank(rank)
            .setActivity(ComponentName(context, host))
            .setCategories(setOf(CATEGORY_LINUX_APP))
            .setIntent(LaunchActivity.intentFor(context, shortcut.id))
            .build()

    companion object {
        private const val TAG = "PcWayland"
        private val DRAWN_FORMATS = setOf("png", "svg")

        /** Launcher3 lists the shortcuts of this category as apps of their own (packages/apps/Launcher3, LinuxApps). */
        const val CATEGORY_LINUX_APP = "org.lineageos.pcwayland.category.LINUX_APP"

        /** Launcher activities that hold the shortcuts (AppsActivity and its aliases in the manifest). */
        private val HOSTS = listOf("org.lineageos.pcwayland.AppsActivity") +
            (1..7).map { "org.lineageos.pcwayland.LinuxApps$it" }
    }
}
