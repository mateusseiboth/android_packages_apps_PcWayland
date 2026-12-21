package org.lineageos.pcwayland

import android.content.Context
import android.hardware.input.InputGestureData
import android.hardware.input.InputManager
import android.hardware.input.KeyGestureEvent
import android.util.Log
import android.view.KeyEvent
import org.lineageos.pcwayland.core.PortalReplies
import org.lineageos.pcwayland.core.PortalRequest
import org.lineageos.pcwayland.core.ShortcutBinding
import org.lineageos.pcwayland.core.ShortcutModifier
import org.lineageos.pcwayland.core.ShortcutTrigger
import org.lineageos.pcwayland.core.ShortcutWish

/**
 * Global shortcuts of Linux apps (the GlobalShortcuts portal, BRIDGE.md): the bindings the person allowed, kept for
 * this Android user, and the keys Android takes for them. A binding's keys are taken only while a session of its app
 * holds it (pc-portal's "portal.shortcuts_active"): a custom input gesture of type KEY_GESTURE_TYPE_PC_LINUX_SHORTCUT,
 * which frameworks/base reports here on the press of its key and on its release, whatever window has the focus. The
 * focused window never gets those keys; Android's own shortcuts keep theirs (a binding never takes keys in use).
 */
class LinuxShortcuts(private val app: WaylandApp) {
    /** What a bind request needs: the bindings it has already, the new ones to ask about, the ones it cannot have. */
    class Plan(val known: List<ShortcutBinding>, val asked: List<ShortcutBinding>, val refused: List<ShortcutWish>)

    private data class Keys(val keycode: Int, val modifiers: Int)

    private class Taken(val binding: ShortcutBinding, val gesture: InputGestureData)

    private val input = app.getSystemService(InputManager::class.java)
    private val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    private val lock = Any()
    private var bindings = ShortcutBinding.parseList(prefs.getString(KEY_BINDINGS, null))
    private val held = mutableMapOf<Pair<BridgePeer, String>, Set<String>>() // (peer, app id): ids its sessions hold
    private val taken = mutableMapOf<Keys, Taken>()
    private var isHandling = false

    private val handler = InputManager.KeyGestureEventHandler { event, _ -> onGesture(event) }

    init {
        dropStaleGestures()
    }

    /** The person's bindings, of one container (all of them when null) and one app (any when null). */
    fun bindingsOf(container: String?, appId: String?): List<ShortcutBinding> = synchronized(lock) {
        bindings.filter { (container == null || it.container == container) && (appId == null || it.appId == appId) }
    }

    /**
     * The request's shortcuts that are bound already, the ones the person is asked about (keys Android knows and
     * nothing uses), and the others, which stay unbound.
     */
    fun planOf(container: String, request: PortalRequest.ShortcutsBind): Plan = synchronized(lock) {
        val own = bindings.filter { it.isOf(container, request.appId) }.associateBy { it.shortcutId }
        val known = request.shortcuts.mapNotNull { own[it.id] }
        val usedKeys = bindings.mapNotNull { keysOf(it.trigger) }.toMutableSet()
        val asked = mutableListOf<ShortcutBinding>()
        val refused = mutableListOf<ShortcutWish>()
        for (wish in request.shortcuts.filter { it.id !in own }) {
            val keys = keysOf(wish.trigger)
            val isFree = keys != null && keys !in usedKeys && isFreeInAndroid(keys)
            if (!isFree) {
                refused.add(wish)
                continue
            }
            usedKeys.add(keys!!)
            asked.add(ShortcutBinding(container, request.appId, wish.id, wish.description, wish.trigger))
        }
        Plan(known, asked, refused)
    }

    /** The person allowed [added]: they are kept from now on. */
    fun approve(added: List<ShortcutBinding>) = synchronized(lock) {
        bindings = bindings + added
        save()
    }

    /** pc-portal's sessions of [appId] hold [shortcutIds] now. */
    fun setHeld(peer: BridgePeer, appId: String, shortcutIds: List<String>) = synchronized(lock) {
        if (shortcutIds.isEmpty()) held.remove(peer to appId) else held[peer to appId] = shortcutIds.toSet()
        sync()
    }

    fun onDisconnected(peer: BridgePeer) = synchronized(lock) {
        held.keys.removeAll { it.first == peer }
        sync()
    }

    /** The person removed [removed]: their keys are free at once, and the apps' sessions hear what remains. */
    fun remove(removed: List<ShortcutBinding>) = synchronized(lock) {
        bindings = bindings - removed.toSet()
        save()
        sync()
        for ((container, appId) in removed.map { it.container to it.appId }.distinct()) {
            val remaining = bindings.filter { it.isOf(container, appId) }
            held.keys.filter { (peer, id) -> peer.container == container && id == appId }
                .forEach { (peer, _) -> peer.send(PortalReplies.shortcutsChanged(appId, remaining)) }
        }
    }

    // Takes the keys of the held bindings and frees the others; the handler is there only while some are taken, so
    // another user's PcWayland can have it.
    private fun sync() {
        val wanted = bindings.filter { binding ->
            held.any { (key, ids) -> key.first.container == binding.container && key.second == binding.appId && binding.shortcutId in ids }
        }.mapNotNull { binding -> keysOf(binding.trigger)?.let { it to binding } }.toMap()
        taken.keys.filter { wanted[it] != taken[it]?.binding }.forEach { keys ->
            taken.remove(keys)?.let { runCatching { input.removeCustomInputGesture(it.gesture) } }
        }
        for ((keys, binding) in wanted.filterKeys { it !in taken }) {
            val gesture = gestureOf(keys) ?: continue
            val result = runCatching { input.addCustomInputGesture(gesture) }.getOrNull()
            if (result == InputManager.CUSTOM_INPUT_GESTURE_RESULT_SUCCESS) taken[keys] = Taken(binding, gesture)
            if (result != InputManager.CUSTOM_INPUT_GESTURE_RESULT_SUCCESS) Log.w(TAG, "shortcuts: ${binding.trigger} not taken ($result)")
        }
        setHandling(taken.isNotEmpty())
    }

    private fun setHandling(isWanted: Boolean) {
        if (isWanted == isHandling) return
        runCatching {
            if (isWanted) input.registerKeyGestureEventHandler(listOf(GESTURE), handler)
            if (!isWanted) input.unregisterKeyGestureEventHandler(handler)
            isHandling = isWanted
        }.onFailure { Log.w(TAG, "shortcuts: handler", it) }
    }

    // A press (START) or the release (COMPLETE, also when cancelled) of a taken shortcut: to the sessions holding it.
    private fun onGesture(event: KeyGestureEvent) {
        if (event.keyGestureType != GESTURE) return
        val keys = Keys(event.keycodes.firstOrNull() ?: return, event.modifierState and META_MASK)
        val isActivated = event.action == KeyGestureEvent.ACTION_GESTURE_START
        synchronized(lock) {
            val binding = taken[keys]?.binding ?: return
            held.filter { (key, ids) ->
                key.first.container == binding.container && key.second == binding.appId && binding.shortcutId in ids
            }.keys.forEach { (peer, appId) -> peer.send(PortalReplies.shortcut(appId, binding.shortcutId, isActivated)) }
        }
    }

    // A crash may leave our gestures behind (Android keeps custom gestures): nothing is held at start.
    private fun dropStaleGestures() {
        runCatching {
            input.getCustomInputGestures(InputGestureData.Filter.KEY)
                .filter { it.action.keyGestureType() == GESTURE }
                .forEach { input.removeCustomInputGesture(it) }
        }.onFailure { Log.w(TAG, "shortcuts: stale gestures", it) }
    }

    private fun isFreeInAndroid(keys: Keys): Boolean {
        val trigger = InputGestureData.createKeyTrigger(keys.keycode, keys.modifiers)
        return runCatching { input.getInputGesture(trigger) == null }.getOrDefault(false)
    }

    private fun keysOf(trigger: String): Keys? {
        val parsed = ShortcutTrigger.parse(trigger) ?: return null
        val keycode = KeyEvent.keyCodeFromString(KEYCODE_PREFIX + parsed.key).takeIf { it != KeyEvent.KEYCODE_UNKNOWN } ?: return null
        return Keys(keycode, parsed.modifiers.fold(0) { meta, modifier -> meta or META.getValue(modifier) })
    }

    private fun gestureOf(keys: Keys): InputGestureData? = runCatching {
        InputGestureData.Builder()
            .setTrigger(InputGestureData.createKeyTrigger(keys.keycode, keys.modifiers))
            .setKeyGestureType(GESTURE)
            .build()
    }.onFailure { Log.w(TAG, "shortcuts: gesture", it) }.getOrNull()

    private fun save() {
        prefs.edit().putString(KEY_BINDINGS, ShortcutBinding.write(bindings)).apply()
    }

    private companion object {
        const val TAG = "PcWayland"
        const val PREFS = "linux_shortcuts"
        const val KEY_BINDINGS = "bindings"
        const val KEYCODE_PREFIX = "KEYCODE_"
        const val GESTURE = KeyGestureEvent.KEY_GESTURE_TYPE_PC_LINUX_SHORTCUT
        val META = mapOf(
            ShortcutModifier.CTRL to KeyEvent.META_CTRL_ON,
            ShortcutModifier.ALT to KeyEvent.META_ALT_ON,
            ShortcutModifier.SHIFT to KeyEvent.META_SHIFT_ON,
            ShortcutModifier.LOGO to KeyEvent.META_META_ON,
        )
        val META_MASK = META.values.fold(0) { mask, bit -> mask or bit }
    }
}
