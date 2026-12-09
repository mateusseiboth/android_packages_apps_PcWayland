package org.lineageos.pcwayland.core

/** The package that installed a Linux app: the container's package manager, its name and version. */
data class LinuxPackage(val manager: String, val name: String, val version: String)

/** How a package is removed: [argv] run as [user] ("root", or null for the container's user). */
data class RemoveCommand(val argv: List<String>, val user: String?)

/**
 * The package behind a Linux app's desktop entry and how to remove it (README, "Uninstalling"). The
 * scripts run in the container with a pty (DaemonClient.execPty) and print one marked line the app reads
 * back: distro packages through dpkg, rpm, pacman or apk, Flatpak apps through flatpak. Entries of the
 * home (wine, user-made) belong to no package.
 */
object LinuxPackages {
    private const val MARKER = "PCPKG"
    private const val NO_PACKAGE = "none"
    private const val ROOT = "root"

    // $1: the desktop file. One line: PCPKG <tab> manager <tab> name <tab> version.
    private val OWNER_SCRIPT = listOf(
        "f=\"\$1\"",
        "say() { printf '$MARKER\\t%s\\t%s\\t%s\\n' \"\$1\" \"\$2\" \"\$3\"; exit 0; }",
        "if command -v dpkg-query >/dev/null 2>&1; then",
        "  p=\$(dpkg-query -S \"\$f\" 2>/dev/null | sed -n '1s/:.*//p'); p=\${p%%,*}",
        "  [ -n \"\$p\" ] && say apt \"\$p\" \"\$(dpkg-query -W -f='\${Version}' \"\$p\" 2>/dev/null)\"",
        "fi",
        "if command -v rpm >/dev/null 2>&1 && p=\$(rpm -qf --qf '%{NAME}\\n' \"\$f\" 2>/dev/null | head -n1) && [ -n \"\$p\" ]; then",
        "  m=rpm; command -v zypper >/dev/null 2>&1 && m=zypper; command -v dnf >/dev/null 2>&1 && m=dnf",
        "  say \"\$m\" \"\$p\" \"\$(rpm -q --qf '%{VERSION}-%{RELEASE}' \"\$p\" 2>/dev/null)\"",
        "fi",
        "if command -v pacman >/dev/null 2>&1 && p=\$(pacman -Qoq \"\$f\" 2>/dev/null | head -n1) && [ -n \"\$p\" ]; then",
        "  say pacman \"\$p\" \"\$(pacman -Q \"\$p\" 2>/dev/null | cut -d' ' -f2)\"",
        "fi",
        "if command -v apk >/dev/null 2>&1; then",
        "  o=\$(apk info --who-owns \"\$f\" 2>/dev/null | sed -n 's/.* is owned by //p' | head -n1)",
        "  n=\$(printf '%s' \"\$o\" | sed 's/-[0-9][^-]*-r[0-9]*\$//')",
        "  [ -n \"\$n\" ] && say apk \"\$n\" \"\${o#\"\$n\"-}\"",
        "fi",
        "say $NO_PACKAGE '' ''",
    ).joinToString("\n")

    // $1: the Flatpak app id, $2: --system or --user. No package when it is not installed (any more).
    private val FLATPAK_SCRIPT = listOf(
        "if i=\$(flatpak info \"\$2\" \"\$1\" 2>/dev/null); then",
        "  v=\$(printf '%s\\n' \"\$i\" | sed -n 's/^ *Version: *//p' | head -n1)",
        "  printf '$MARKER\\t%s\\t%s\\t%s\\n' flatpak \"\$1\" \"\$v\"",
        "else printf '$MARKER\\t$NO_PACKAGE\\t\\t\\n'; fi",
    ).joinToString("\n")

    private val FLATPAK_SCOPES = mapOf("flatpak" to "--system", "flatpak-user" to "--user")

    /** Distro packages are removed by root; Flatpak apps by their installation's owner (removeCommand). */
    private val REMOVERS: Map<String, (String) -> List<String>> = mapOf(
        "apt" to { name -> listOf("apt-get", "remove", "-y", name) },
        "dnf" to { name -> listOf("dnf", "remove", "-y", name) },
        "zypper" to { name -> listOf("zypper", "--non-interactive", "remove", name) },
        "rpm" to { name -> listOf("rpm", "-e", name) },
        "pacman" to { name -> listOf("pacman", "-R", "--noconfirm", name) },
        "apk" to { name -> listOf("apk", "del", name) },
    )

    /** False for entries of the home: no package to remove. */
    fun canUninstall(app: LinuxApp) = app.source != "user" && (app.file.isNotEmpty() || app.flatpak != null)

    /** The command that prints the app's package (one [MARKER] line), or null when it has none. */
    fun ownerArgv(app: LinuxApp): List<String>? {
        if (!canUninstall(app)) return null
        val scope = FLATPAK_SCOPES[app.source]
        if (scope != null && app.flatpak != null) return listOf("sh", "-c", FLATPAK_SCRIPT, "sh", app.flatpak, scope)
        return listOf("sh", "-c", OWNER_SCRIPT, "sh", app.file)
    }

    /** The package in the output of [ownerArgv] (a pty's: lines may end in \r), or null for none. */
    fun parseOwner(output: String): LinuxPackage? {
        val line = output.lineSequence().map { it.trimEnd('\r') }.firstOrNull { it.startsWith("$MARKER\t") } ?: return null
        val parts = line.split('\t')
        val manager = parts.getOrNull(1).orEmpty()
        val name = parts.getOrNull(2).orEmpty()
        if (manager == NO_PACKAGE || manager.isEmpty() || name.isEmpty()) return null
        return LinuxPackage(manager, name, parts.getOrNull(3).orEmpty())
    }

    /** How to remove [pkg], or null for a manager this does not know. */
    fun removeCommand(app: LinuxApp, pkg: LinuxPackage): RemoveCommand? {
        val scope = FLATPAK_SCOPES[app.source]
        if (pkg.manager == "flatpak" && scope != null) {
            val user = if (app.source == "flatpak-user") null else ROOT
            return RemoveCommand(listOf("flatpak", "uninstall", "-y", "--noninteractive", scope, pkg.name), user)
        }
        val argv = REMOVERS[pkg.manager]?.invoke(pkg.name) ?: return null
        return RemoveCommand(argv, ROOT)
    }

    /** Environment for removing: no question from apt's configuration dialogs. */
    val REMOVE_ENVIRONMENT = mapOf("DEBIAN_FRONTEND" to "noninteractive")

    /** The last line worth showing of a package manager's output so far (progress in a notification). */
    fun lastLineOf(output: String): String =
        output.split('\n', '\r').map { stripControls(it).trim() }.lastOrNull { it.isNotEmpty() }.orEmpty().take(120)

    // ANSI escape sequences (colors, cursor moves) and other control characters.
    private val CONTROLS = Regex("\u001B\\[[0-?]*[ -/]*[@-~]|\u001B[@-_]|[\u0000-\u0008\u000B-\u001F\u007F]")

    private fun stripControls(line: String) = CONTROLS.replace(line, "")
}
