package org.lineageos.pcwayland.core

/** One launcher entry: a Linux app of one container. */
data class AppShortcut(val id: String, val label: String, val app: LinuxApp) {
    companion object {
        fun idOf(app: LinuxApp) = "${app.container}/${app.id}"

        /**
         * The entry a window is of, by its Wayland app_id (WM_CLASS for X11 apps), in any case: the desktop file
         * id, else the entry's StartupWMClass, else the id's last dotted part. Launcher entries win over NoDisplay
         * ones at each step. The id comes first: a distro package and its Flatpak (Chromium) share a
         * StartupWMClass, and only the id tells their windows, and so their icons, apart.
         */
        fun ofAppId(shortcuts: List<AppShortcut>, appId: String): AppShortcut? {
            if (appId.isEmpty()) return null
            val ordered = shortcuts.sortedBy { it.app.isHidden }
            return WINDOW_MATCHES.firstNotNullOfOrNull { matches -> ordered.firstOrNull { matches(it.app, appId) } }
        }

        private val WINDOW_MATCHES: List<(LinuxApp, String) -> Boolean> = listOf(
            { app, appId -> app.id.equals(appId, ignoreCase = true) },
            { app, appId -> app.startupWmClass?.equals(appId, ignoreCase = true) == true },
            { app, appId -> app.id.endsWith(".$appId", ignoreCase = true) },
        )

        /** (container, app id) of a shortcut id, or null for ids that are not ours. */
        fun split(id: String): Pair<String, String>? {
            val slash = id.indexOf('/')
            if (slash <= 0 || slash == id.length - 1) return null
            return id.substring(0, slash) to id.substring(slash + 1)
        }
    }
}

/**
 * What the launcher should show next: every app with a launcher entry ([publish]; Terminal=true ones open in
 * a Terminal tab), the old entries to take away, and every app that can run ([entries]: also the NoDisplay
 * ones, which only open files).
 */
data class ShortcutPlan(val publish: List<AppShortcut>, val remove: Set<String>, val entries: List<AppShortcut> = publish) {
    /**
     * ShortcutManager takes a limited number of shortcuts per launcher activity: the app has several
     * (activity-aliases the launcher hides), each holding up to [perHost] shortcuts.
     */
    fun byHost(perHost: Int, hosts: Int): List<List<AppShortcut>> = publish.chunked(perHost.coerceAtLeast(1)).take(hosts)

    /** True when [published] (id to label) already shows exactly these entries. */
    fun isSameAs(published: Map<String, String>): Boolean = publish.associate { it.id to it.label } == published

    companion object {
        fun of(apps: List<LinuxApp>, published: Set<String>): ShortcutPlan {
            val runnable = apps.filter { it.argv.isNotEmpty() }
            val repeated = runnable.sortedBy { it.isHidden }.distinctBy { it.commandKey }.groupBy { it.name }.filterValues { it.size > 1 }
            val entries = runnable
                .map { AppShortcut(AppShortcut.idOf(it), labelOf(it, repeated[it.name].orEmpty()), it) }
                .sortedBy { it.label.lowercase() }
            val shortcuts = launcherEntriesOf(entries)
            return ShortcutPlan(shortcuts, published - shortcuts.map { it.id }.toSet(), entries)
        }

        /** The entries the launcher shows: no NoDisplay ones, and one per app when two desktop files run the same Exec. */
        fun launcherEntriesOf(entries: List<AppShortcut>): List<AppShortcut> =
            entries.filter { !it.app.isHidden }.distinctBy { it.app.commandKey }

        /**
         * The name, then what tells the entries of that name apart: "(Flatpak)" on the Flatpak one when the same
         * container also has it as a distro package (Chromium from Debian and from Flathub), the container when
         * the name comes from more than one container. NoDisplay apps count too, as "Open with" lists them, but
         * not an alias of another entry (same Exec): it is the same app and listed once.
         */
        private fun labelOf(app: LinuxApp, sameName: List<LinuxApp>): String {
            val isFlatpakTwin = app.isFlatpak && sameName.any { it.container == app.container && !it.isFlatpak }
            val flatpakMark = if (isFlatpakTwin) " (Flatpak)" else ""
            val containerMark = if (sameName.map { it.container }.distinct().size > 1) " (${app.container})" else ""
            return app.name + flatpakMark + containerMark
        }
    }
}
