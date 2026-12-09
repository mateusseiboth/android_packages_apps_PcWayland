package org.lineageos.pcwayland

import android.os.Bundle
import android.os.DeadObjectException
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.RemoteException
import android.util.Log
import org.lineageos.pcwayland.core.TrayItem
import org.lineageos.pcwayland.core.TrayMenuEntry

/**
 * The tray icons of the containers' apps, kept for SystemUI ([TrayService], contract in [TrayContract]).
 * Icons come from inside a container: they are decoded here, off the main thread and capped in size,
 * so SystemUI only gets small bitmaps. Additions and removals go through the same thread, in order.
 */
object TrayHub : NativeCompositor.TrayListener {
    private const val TAG = "PcWaylandTray"
    private const val ICON_PX = 48

    // One message carries every item: together they stay well under what a one-way binder call takes,
    // whatever the containers send.
    private const val MAX_SENT_ITEMS = 24
    private const val MAX_SENT_MENU_ENTRIES = 400
    private const val PUBLISH_DELAY_MS = 50L

    private val main = Handler(Looper.getMainLooper())
    private val decoder = Handler(HandlerThread("tray-icons").apply { start() }.looper)
    private val items = LinkedHashMap<Int, Bundle>()  // main thread
    private val clients = LinkedHashMap<IBinder, Messenger>()

    override fun onTrayItem(item: TrayItem) {
        decoder.post {
            val bundle = bundleOf(item)
            main.post {
                items[item.id] = bundle
                publish()
            }
        }
    }

    override fun onTrayItemRemoved(id: Int) {
        decoder.post {
            main.post {
                if (items.remove(id) != null) publish()
            }
        }
    }

    /** Main thread. */
    fun register(client: Messenger) {
        val binder = client.binder
        if (clients.containsKey(binder)) return
        try {
            binder.linkToDeath({ main.post { clients.remove(binder) } }, 0)
        } catch (e: RemoteException) {
            return
        }
        clients[binder] = client
        send(client)
    }

    fun unregister(client: Messenger) {
        clients.remove(client.binder)
    }

    fun onAction(id: Int, actionCode: Int, argument: Int) {
        val action = NativeCompositor.TrayAction.entries.firstOrNull { it.code == actionCode } ?: return
        if (!items.containsKey(id)) return
        NativeCompositor.sendTrayAction(id, action, argument)
    }

    private val publishNow = Runnable { clients.values.toList().forEach(::send) }

    // An app may change its icon many times a second: the changes of a moment go out together.
    private fun publish() {
        if (main.hasCallbacks(publishNow)) return
        main.postDelayed(publishNow, PUBLISH_DELAY_MS)
    }

    private fun itemsToSend(): ArrayList<Bundle> {
        var entriesLeft = MAX_SENT_MENU_ENTRIES
        return items.values.take(MAX_SENT_ITEMS).mapTo(ArrayList()) { item ->
            val count = countEntries(item)
            if (count > entriesLeft) return@mapTo Bundle(item).apply { remove(TrayContract.KEY_MENU) }
            entriesLeft -= count
            item
        }
    }

    private fun countEntries(menu: Bundle): Int =
        listOf(TrayContract.KEY_MENU, TrayContract.KEY_CHILDREN)
            .flatMap { key -> menu.getParcelableArrayList(key, Bundle::class.java).orEmpty() }
            .sumOf { entry -> 1 + countEntries(entry) }

    private fun send(client: Messenger) {
        val message = Message.obtain(null, TrayContract.MSG_ITEMS)
        message.data = Bundle().apply { putParcelableArrayList(TrayContract.KEY_ITEMS, itemsToSend()) }
        try {
            client.send(message)
        } catch (e: DeadObjectException) {
            clients.remove(client.binder)
        } catch (e: RemoteException) {
            Log.w(TAG, "tray items not sent: ${e.javaClass.simpleName}")
        }
    }

    private fun bundleOf(item: TrayItem) = Bundle().apply {
        putInt(TrayContract.KEY_ID, item.id)
        putString(TrayContract.KEY_TITLE, item.title)
        putString(TrayContract.KEY_TOOLTIP, item.tooltip)
        putInt(TrayContract.KEY_STATUS, item.status.code)
        putBoolean(TrayContract.KEY_IS_MENU, item.isMenu)
        putParcelable(TrayContract.KEY_ICON, IconBitmaps.decode(item.icon, ICON_PX))
        putParcelableArrayList(TrayContract.KEY_MENU, menuOf(item.menu))
    }

    private fun menuOf(entries: List<TrayMenuEntry>): ArrayList<Bundle> =
        entries.mapTo(ArrayList()) { entry ->
            Bundle().apply {
                putInt(TrayContract.KEY_ID, entry.id)
                putString(TrayContract.KEY_LABEL, entry.label)
                putInt(TrayContract.KEY_FLAGS, entry.flags)
                putParcelableArrayList(TrayContract.KEY_CHILDREN, menuOf(entry.children))
            }
        }
}

/**
 * How SystemUI talks to [TrayService], by Messenger (no shared interface file between the two repos).
 * SystemUI keeps a copy of these values: change both together (README, "System tray").
 */
object TrayContract {
    const val PERMISSION = "org.lineageos.pcwayland.permission.TRAY"

    /** SystemUI to the service: replyTo gets [MSG_ITEMS] now and after every change. */
    const val MSG_REGISTER = 1
    const val MSG_UNREGISTER = 2

    /** SystemUI to the service: arg1 the item's id, arg2 the action (NativeCompositor.TrayAction), [KEY_ARGUMENT]. */
    const val MSG_ACTION = 3

    /** The service to SystemUI: [KEY_ITEMS], every item in the order they came. */
    const val MSG_ITEMS = 100

    const val KEY_ITEMS = "items"
    const val KEY_ID = "id"
    const val KEY_TITLE = "title"
    const val KEY_TOOLTIP = "tooltip"
    const val KEY_STATUS = "status"
    const val KEY_IS_MENU = "isMenu"
    const val KEY_ICON = "icon"
    const val KEY_MENU = "menu"
    const val KEY_LABEL = "label"
    const val KEY_FLAGS = "flags"
    const val KEY_CHILDREN = "children"
    const val KEY_ARGUMENT = "argument"
}
