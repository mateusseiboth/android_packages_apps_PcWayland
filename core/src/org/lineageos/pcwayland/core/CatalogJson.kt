package org.lineageos.pcwayland.core

/**
 * The app's copy of the Linux apps (AppCatalog's apps.json): every entry the daemon listed, so launching,
 * window icons, "Open with" and uninstalling work without asking the daemon again. Lossless, so a new
 * listing can be compared with the saved one.
 */
object CatalogJson {
    fun write(entries: List<AppShortcut>): String = Json.write(entries.map(::buildEntry))

    /** The entries of [text]; an older file (no "entry" object) keeps what it had: id, label and argv. */
    fun read(text: String): List<AppShortcut> =
        (Json.parseOrNull(text) as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toShortcut() }

    private fun buildEntry(shortcut: AppShortcut): Map<String, Any?> {
        val app = shortcut.app
        return mapOf(
            "id" to shortcut.id,
            "label" to shortcut.label,
            "container" to app.container,
            "app" to app.id,
            "argv" to app.argv,
            "entry" to mapOf(
                "name" to app.name,
                "icon_format" to app.iconFormat,
                "terminal" to app.isTerminal,
                "exec_args" to app.execArgs,
                "icon" to app.icon,
                "startup_wm_class" to app.startupWmClass,
                "categories" to app.categories,
                "keywords" to app.keywords,
                "mime_types" to app.mimeTypes,
                "actions" to app.actions.map { mapOf("id" to it.id, "name" to it.name, "argv" to it.argv, "exec_args" to it.execArgs) },
                "path" to app.workDir,
                "no_display" to app.isHidden,
                "file" to app.file,
                "source" to app.source,
                "flatpak" to app.flatpak,
                "user" to app.user,
                "own_home" to app.isOwnHome,
            ),
        )
    }

    private fun Map<*, *>.toShortcut(): AppShortcut? {
        val id = this["id"] as? String ?: return null
        val label = this["label"] as? String ?: id
        val container = this["container"] as? String ?: return null
        val appId = this["app"] as? String ?: return null
        val entry = this["entry"] as? Map<*, *> ?: emptyMap<String, Any?>()
        val app = LinuxApp(
            container,
            appId,
            entry["name"] as? String ?: label,
            strings("argv"),
            entry["icon_format"] as? String,
            entry["terminal"] == true,
            execArgs = entry.strings("exec_args"),
            icon = entry["icon"] as? String ?: "",
            startupWmClass = entry["startup_wm_class"] as? String,
            categories = entry.strings("categories"),
            keywords = entry.strings("keywords"),
            mimeTypes = entry.strings("mime_types"),
            actions = (entry["actions"] as? List<*>).orEmpty().mapNotNull { (it as? Map<*, *>)?.toAction() },
            workDir = entry["path"] as? String,
            isHidden = entry["no_display"] == true,
            file = entry["file"] as? String ?: "",
            source = entry["source"] as? String ?: "system",
            flatpak = entry["flatpak"] as? String,
            user = entry["user"] as? String ?: "",
            isOwnHome = entry["own_home"] == true,
        )
        return AppShortcut(id, label, app)
    }

    private fun Map<*, *>.toAction(): LinuxAppAction? {
        val id = this["id"] as? String ?: return null
        return LinuxAppAction(id, this["name"] as? String ?: id, strings("argv"), strings("exec_args"))
    }

    private fun Map<*, *>.strings(key: String): List<String> = (this[key] as? List<*>)?.filterIsInstance<String>().orEmpty()
}
