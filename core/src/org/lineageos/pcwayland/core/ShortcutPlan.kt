package org.lineageos.pcwayland.core

/** One launcher entry: a Linux app of one container. */
data class AppShortcut(val id: String, val label: String, val app: LinuxApp) {
    companion object {
        fun idOf(app: LinuxApp) = "${app.container}/${app.id}"

        /**
         * The entry a window is of, by its Wayland app_id (WM_CLASS for X11 apps), in any case: the entry's
         * StartupWMClass, else the desktop file id, else its last dotted part. Launcher entries win over
         * NoDisplay ones at each step.
         */
        fun ofAppId(shortcuts: List<AppShortcut>, appId: String): AppShortcut? {
            if (appId.isEmpty()) return null
            val ordered = shortcuts.sortedBy { it.app.isHidden }
            return WINDOW_MATCHES.firstNotNullOfOrNull { matches -> ordered.firstOrNull { matches(it.app, appId) } }
        }

        private val WINDOW_MATCHES: List<(LinuxApp, String) -> Boolean> = listOf(
            { app, appId -> app.startupWmClass?.equals(appId, ignoreCase = true) == true },
            { app, appId -> app.id.equals(appId, ignoreCase = true) },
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
            val repeatedNames = runnable.filter { !it.isHidden }.groupBy { it.name }.filterValues { it.size > 1 }.keys
            val entries = runnable
                .map { AppShortcut(AppShortcut.idOf(it), labelOf(it, it.name in repeatedNames), it) }
                .sortedBy { it.label.lowercase() }
            val shortcuts = entries.filter { !it.app.isHidden }
            return ShortcutPlan(shortcuts, published - shortcuts.map { it.id }.toSet(), entries)
        }

        private fun labelOf(app: LinuxApp, isRepeated: Boolean) = if (isRepeated) "${app.name} (${app.container})" else app.name
    }
}
