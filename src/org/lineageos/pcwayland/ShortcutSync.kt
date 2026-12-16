package org.lineageos.pcwayland

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.os.PersistableBundle
import android.util.Log
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.AppWatch
import org.lineageos.pcwayland.core.DaemonClient
import org.lineageos.pcwayland.core.DaemonResult
import org.lineageos.pcwayland.core.LinuxApp
import org.lineageos.pcwayland.core.LinuxContainer
import org.lineageos.pcwayland.core.LinuxPackages
import org.lineageos.pcwayland.core.OpenWith
import org.lineageos.pcwayland.core.ShortcutPlan
import java.io.FileDescriptor
import java.util.Locale

/**
 * Publishes every Linux app with a launcher entry as a dynamic shortcut of the "Linux apps" launcher entry
 * (README, "Launcher entries"), with the icon the container ships and, in its extras, what Launcher3 shows
 * of it (jump list, search keywords, categories). Turns on the "Open with" filters of the file types the
 * apps open. Keep one instance and [poll] it to follow installs and removals ([AppWatch]). Blocking: run
 * it off the main thread.
 */
class ShortcutSync(private val context: Context) {
    private val catalog = AppCatalog(context)
    private val shortcuts = context.getSystemService(ShortcutManager::class.java)
    private val watch = AppWatch()

    /** False when pc-containerd could not be asked. */
    fun run(): Boolean = DaemonConnection.withClient(::syncWith) != null

    /** One look at the containers, publishing what changed; returns the delay before the next look. */
    fun poll(): Long = watch.nextDelayMs(DaemonConnection.withClient(::syncWith))

    // The containers pc-containerd listed, or null when it could not be asked.
    private fun syncWith(client: DaemonClient<FileDescriptor>): List<LinuxContainer>? {
        val containers = (client.containers() as? DaemonResult.Ok)?.value ?: return null
        val locale = Locale.getDefault().let { "${it.language}_${it.country}" }
        val read = watch.containersToRead(containers, locale)
            .mapNotNull { name -> (client.apps(name, locale) as? DaemonResult.Ok)?.value?.let { name to it } }
            .toMap()
        val users = containers.associate { it.name to it.user }
        val ownHomes = containers.filter { it.isOwnHome }.map { it.name }.toSet()
        val apps = watch.update(containers, read)
            ?.map { it.copy(user = users[it.container].orEmpty(), isOwnHome = it.container in ownHomes) } ?: return containers
        val hasNewIcons = fetchIcons(client, apps)
        val plan = ShortcutPlan.of(apps, shortcuts.dynamicShortcuts.map { it.id }.toSet())
        val hasChanged = catalog.entries() != plan.entries
        catalog.save(plan.entries)
        publish(plan, hasNewIcons || hasChanged)
        enableOpenWith(plan.entries)
        return containers
    }

    /** True when an icon was stored that the launcher does not show yet. */
    private fun fetchIcons(client: DaemonClient<FileDescriptor>, apps: List<LinuxApp>): Boolean {
        var hasNewIcons = false
        for (app in apps.filter { it.iconFormat in DRAWN_FORMATS && it.argv.isNotEmpty() }) {
            val id = AppShortcut.idOf(app)
            if (catalog.hasIcon(id)) continue
            val icon = client.icon(app.container, app.id) as? DaemonResult.Ok ?: continue
            runCatching { catalog.storeIcon(id, icon.value.fd, icon.value.format) }
                .onSuccess { hasNewIcons = hasNewIcons || catalog.hasIcon(id) }
                .onFailure { Log.w(TAG, "icon of $id: ${it.message}") }
        }
        return hasNewIcons
    }

    // Publishing makes every launcher reload the entries: only when something changed.
    private fun publish(plan: ShortcutPlan, hasChanged: Boolean) {
        val published = shortcuts.dynamicShortcuts.associate { it.id to it.shortLabel.toString() }
        if (plan.isSameAs(published) && plan.remove.isEmpty() && !hasChanged) return
        val hosts = findHosts()
        val groups = plan.byHost(shortcuts.maxShortcutCountPerActivity, hosts.size)
        val shown = groups.sumOf { it.size }
        if (shown < plan.publish.size) Log.w(TAG, "${plan.publish.size} Linux apps, the launcher takes $shown")
        val infos = groups.flatMapIndexed { host, group -> group.mapIndexed { rank, s -> infoOf(s, rank, hosts[host]) } }
        shortcuts.setDynamicShortcuts(infos)
        if (plan.remove.isNotEmpty()) shortcuts.disableShortcuts(plan.remove.toList())
    }

    /**
     * The launcher activities that hold the shortcuts: AppsActivity and every LinuxApps<n> alias the manifest
     * declares, in order. ShortcutManager takes a limited number per activity; adding aliases to the manifest
     * is all it takes to hold more apps.
     */
    private fun findHosts(): List<String> {
        val launcher = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setPackage(context.packageName)
        val names = context.packageManager.queryIntentActivities(launcher, 0)
            .map { it.activityInfo.name }
            .filter { it == APPS_ACTIVITY || it.startsWith(HOLDER_PREFIX) }
        return names.sortedBy { it.removePrefix(HOLDER_PREFIX).toIntOrNull() ?: 0 }.ifEmpty { listOf(APPS_ACTIVITY) }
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
            .setExtras(extrasOf(shortcut.app))
            .build()

    // What Launcher3 reads of a Linux app (packages/apps/Launcher3, LinuxApps.kt): keep both in step.
    private fun extrasOf(app: LinuxApp) = PersistableBundle().apply {
        putString(EXTRA_CONTAINER, app.container)
        putString(EXTRA_APP, app.id)
        putStringArray(EXTRA_KEYWORDS, app.keywords.toTypedArray())
        putStringArray(EXTRA_CATEGORIES, app.categories.toTypedArray())
        putStringArray(EXTRA_ACTION_IDS, app.actions.map { it.id }.toTypedArray())
        putStringArray(EXTRA_ACTION_NAMES, app.actions.map { it.name }.toTypedArray())
        putBoolean(EXTRA_CAN_UNINSTALL, LinuxPackages.canUninstall(app))
    }

    /** Android's chooser lists OpenWithActivity for a major type only while some Linux app opens it. */
    private fun enableOpenWith(entries: List<AppShortcut>) {
        val majors = OpenWith.majorTypesOf(entries)
        for (major in OpenWith.MAJOR_TYPES) {
            val component = ComponentName(context, OpenWithActivity.aliasOf(major))
            val state = if (major in majors) PackageManager.COMPONENT_ENABLED_STATE_ENABLED else PackageManager.COMPONENT_ENABLED_STATE_DISABLED
            if (context.packageManager.getComponentEnabledSetting(component) == state) continue
            runCatching { context.packageManager.setComponentEnabledSetting(component, state, PackageManager.DONT_KILL_APP) }
                .onFailure { Log.w(TAG, "open with $major: ${it.message}") }
        }
    }

    companion object {
        private const val TAG = "PcWayland"
        private val DRAWN_FORMATS = setOf("png", "svg")

        /** Launcher3 lists the shortcuts of this category as apps of their own (packages/apps/Launcher3, LinuxApps). */
        const val CATEGORY_LINUX_APP = "org.lineageos.pcwayland.category.LINUX_APP"

        // The shortcut extras Launcher3 reads (LinuxApps.kt there).
        const val EXTRA_CONTAINER = "container"
        const val EXTRA_APP = "app"
        const val EXTRA_KEYWORDS = "keywords"
        const val EXTRA_CATEGORIES = "categories"
        const val EXTRA_ACTION_IDS = "action_ids"
        const val EXTRA_ACTION_NAMES = "action_names"
        const val EXTRA_CAN_UNINSTALL = "can_uninstall"

        private const val APPS_ACTIVITY = "org.lineageos.pcwayland.AppsActivity"
        private const val HOLDER_PREFIX = "org.lineageos.pcwayland.LinuxApps"
    }
}
