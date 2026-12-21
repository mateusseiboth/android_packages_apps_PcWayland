package org.lineageos.pcwayland

import android.app.Activity
import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.ImageView
import android.widget.TextView
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.LinuxPackage
import org.lineageos.pcwayland.core.LinuxPackages

/**
 * "App info" of a Linux app (README, "Uninstalling"): Launcher3 opens this instead of PcWayland's own Android
 * app info. Shows the container, the desktop entry and the package with its version (asked from the
 * container's package manager), and opens or uninstalls the app. Global shortcuts of the container's apps, when
 * there are some, open LinuxShortcutsActivity.
 */
class LinuxAppInfoActivity : Activity() {
    private val waylandApp get() = application as WaylandApp
    private lateinit var entry: AppShortcut
    private lateinit var details: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        entry = intent.getStringExtra(LaunchActivity.EXTRA_SHORTCUT)?.let(AppCatalog(this)::find) ?: return finish()
        setContentView(R.layout.activity_app_info)
        title = entry.label
        findViewById<ImageView>(R.id.icon).setImageIcon(AppCatalog(this).iconFor(entry))
        findViewById<TextView>(R.id.label).text = entry.label
        details = findViewById(R.id.details)
        showDetails(null, isLoading = LinuxPackages.canUninstall(entry.app))
        findViewById<Button>(R.id.open).setOnClickListener {
            LaunchActivity.launch(applicationContext, entry.id, displayId = display.displayId)
            finish()
        }
        findViewById<Button>(R.id.uninstall).apply {
            visibility = if (LinuxPackages.canUninstall(entry.app)) View.VISIBLE else View.GONE
            setOnClickListener {
                startActivity(UninstallActivity.intentFor(this@LinuxAppInfoActivity, entry.id))
                finish()
            }
        }
        findViewById<Button>(R.id.shortcuts).apply {
            val container = entry.app.container
            visibility = if (waylandApp.portal.shortcuts.bindingsOf(container, null).isNotEmpty()) View.VISIBLE else View.GONE
            setOnClickListener { startActivity(LinuxShortcutsActivity.intentOf(this@LinuxAppInfoActivity, container)) }
        }
        if (LinuxPackages.canUninstall(entry.app)) loadPackage()
    }

    private fun loadPackage() {
        Thread {
            val pkg = Uninstaller.findPackage(entry)
            runOnUiThread { if (!isDestroyed) showDetails(pkg, isLoading = false) }
        }.start()
    }

    private fun showDetails(pkg: LinuxPackage?, isLoading: Boolean) {
        val app = entry.app
        val packageText = when {
            isLoading -> getString(R.string.app_info_loading)
            pkg == null -> getString(R.string.app_info_no_package)
            else -> pkg.name
        }
        val rows = listOfNotNull(
            getString(R.string.app_info_container) to app.container,
            getString(R.string.app_info_package) to packageText,
            pkg?.version?.takeIf { it.isNotEmpty() }?.let { getString(R.string.app_info_version) to it },
            getString(R.string.app_info_entry) to app.file.ifEmpty { app.id },
            getString(R.string.app_info_command) to app.argv.joinToString(" "),
        )
        details.text = rows.joinToString("\n") { (label, value) -> "$label: $value" }
    }
}
