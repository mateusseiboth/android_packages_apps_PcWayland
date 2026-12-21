package org.lineageos.pcwayland

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.WindowManager
import android.widget.Toast
import org.lineageos.pcwayland.core.ShortcutBinding

/**
 * The global shortcuts Linux apps have (LinuxShortcuts), where the person removes them: from an app's
 * ConfigureShortcuts (its own) and from a Linux app's "App info" (those of its container). A removed shortcut frees
 * its keys at once. No window of its own: an application overlay over the desktop, as PortalActivity's questions.
 */
class LinuxShortcutsActivity : Activity() {
    private val shortcuts get() = (application as WaylandApp).portal.shortcuts
    private var list: AlertDialog? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (savedInstanceState != null) return finish()
        val bindings = shortcuts.bindingsOf(intent.getStringExtra(EXTRA_CONTAINER), intent.getStringExtra(EXTRA_APP_ID))
        if (bindings.isEmpty()) {
            Toast.makeText(this, R.string.shortcuts_none, Toast.LENGTH_SHORT).show()
            return finish()
        }
        val checked = BooleanArray(bindings.size)
        list = AlertDialog.Builder(this)
            .setTitle(R.string.shortcuts_list_title)
            .setMultiChoiceItems(Array<CharSequence>(bindings.size) { labelOf(bindings[it]) }, checked) { _, which, isChecked -> checked[which] = isChecked }
            .setPositiveButton(R.string.shortcuts_remove) { _, _ -> shortcuts.remove(bindings.filterIndexed { i, _ -> checked[i] }) }
            .setNegativeButton(R.string.shortcuts_close, null)
            .setOnDismissListener { finish() }
            .create()
            .apply {
                window?.setType(WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY)
                show()
            }
    }

    override fun onDestroy() {
        list?.dismiss()
        super.onDestroy()
    }

    private fun labelOf(binding: ShortcutBinding): String {
        val keys = binding.keys?.label.orEmpty()
        val app = binding.appId.ifEmpty { binding.container }
        return "$keys: ${binding.description.ifEmpty { binding.shortcutId }}\n$app"
    }

    companion object {
        private const val EXTRA_CONTAINER = "org.lineageos.pcwayland.extra.SHORTCUTS_CONTAINER"
        private const val EXTRA_APP_ID = "org.lineageos.pcwayland.extra.SHORTCUTS_APP_ID"

        /** The shortcuts of [container] (all when null), of [appId] only when it is given (it may be empty). */
        fun intentOf(context: Context, container: String?, appId: String? = null): Intent =
            Intent(context, LinuxShortcutsActivity::class.java)
                .putExtra(EXTRA_CONTAINER, container)
                .putExtra(EXTRA_APP_ID, appId)
    }
}
