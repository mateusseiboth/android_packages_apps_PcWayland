package org.lineageos.pcwayland

import android.app.Activity
import android.os.Bundle
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.view.ViewGroup
import android.widget.BaseAdapter
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import org.lineageos.pcwayland.core.AppShortcut

/**
 * The "Linux apps" launcher entry: every graphical app of every container, also reachable as the
 * entry's shortcuts (long press or right click in the launcher).
 */
class AppsActivity : Activity() {
    private lateinit var list: ListView
    private lateinit var empty: TextView
    private var shortcuts: List<AppShortcut> = emptyList()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_apps)
        list = findViewById(R.id.apps)
        empty = findViewById(R.id.empty)
        list.emptyView = empty
        list.adapter = Adapter()
        list.setOnItemClickListener { _, _, position, _ -> LaunchActivity.launch(applicationContext, shortcuts[position].id, displayId = display.displayId) }
    }

    override fun onResume() {
        super.onResume()
        show()
        refresh()
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        menu.add(0, MENU_REFRESH, 0, R.string.apps_refresh).setShowAsAction(MenuItem.SHOW_AS_ACTION_IF_ROOM)
        return true
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        if (item.itemId != MENU_REFRESH) return super.onOptionsItemSelected(item)
        refresh()
        return true
    }

    private fun show() {
        shortcuts = AppCatalog(this).shortcuts()
        (list.adapter as BaseAdapter).notifyDataSetChanged()
    }

    private fun refresh() {
        Thread {
            val isReached = ShortcutSync(applicationContext).run()
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                empty.setText(if (isReached) R.string.apps_empty else R.string.daemon_unreachable)
                show()
            }
        }.start()
    }

    private inner class Adapter : BaseAdapter() {
        override fun getCount() = shortcuts.size
        override fun getItem(position: Int) = shortcuts[position]
        override fun getItemId(position: Int) = position.toLong()

        override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
            val row = convertView as? LinearLayout ?: layoutInflater.inflate(R.layout.item_app, parent, false) as LinearLayout
            val shortcut = shortcuts[position]
            row.findViewById<TextView>(R.id.label).text = shortcut.label
            row.findViewById<TextView>(R.id.container).text = shortcut.app.container
            row.findViewById<ImageView>(R.id.icon).setImageIcon(AppCatalog(this@AppsActivity).iconFor(shortcut))
            return row
        }
    }

    companion object {
        private const val MENU_REFRESH = 1
    }
}
