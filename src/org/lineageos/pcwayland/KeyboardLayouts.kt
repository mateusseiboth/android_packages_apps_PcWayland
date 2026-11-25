package org.lineageos.pcwayland

import android.content.Context
import android.hardware.input.InputManager
import android.util.Log
import android.view.InputDevice
import android.view.KeyCharacterMap
import android.view.KeyEvent
import org.lineageos.pcwayland.core.KeyLayout
import org.lineageos.pcwayland.core.KeymapTable
import java.io.File

/**
 * The keyboard layout Android uses, turned into the table the compositor builds its xkb keymap from:
 * Generic.kl gives each evdev code its key, the physical keyboard's KeyCharacterMap (with the layout the
 * person picked in Settings) gives what each key types.
 */
class KeyboardLayouts(private val context: Context) : InputManager.InputDeviceListener {
    private val input = context.getSystemService(InputManager::class.java)
    val layout: KeyLayout = readGenericLayout()

    fun start() {
        input.registerInputDeviceListener(this, null)
        sendKeymap()
    }

    fun stop() = input.unregisterInputDeviceListener(this)

    override fun onInputDeviceAdded(deviceId: Int) = sendKeymap()
    override fun onInputDeviceRemoved(deviceId: Int) = sendKeymap()
    override fun onInputDeviceChanged(deviceId: Int) = sendKeymap()

    private fun sendKeymap() {
        val keyboard = physicalKeyboard()
        val characters = keyboard?.keyCharacterMap ?: KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD)
        val table = KeymapTable.build(layout) { keyName, level ->
            val keyCode = KeyEvent.keyCodeFromString("KEYCODE_$keyName")
            if (keyCode == KeyEvent.KEYCODE_UNKNOWN) return@build 0
            val placed = keyboard?.getKeyCodeForKeyLocation(keyCode) ?: keyCode
            characters.get(placed, LEVEL_META[level])
        }
        NativeCompositor.nativeSetKeymap(table)
    }

    private fun physicalKeyboard(): InputDevice? = input.inputDeviceIds.asSequence()
        .mapNotNull { input.getInputDevice(it) }
        .firstOrNull { !it.isVirtual && it.keyboardType == InputDevice.KEYBOARD_TYPE_ALPHABETIC }

    private fun readGenericLayout(): KeyLayout = runCatching { KeyLayout.parse(File(GENERIC_KL).readText()) }
        .onFailure { Log.w("PcWayland", "no $GENERIC_KL: ${it.message}") }
        .getOrDefault(KeyLayout.parse(""))

    companion object {
        private const val GENERIC_KL = "/system/usr/keylayout/Generic.kl"

        // Plain, Shift, AltGr (right Alt), Shift+AltGr.
        private val LEVEL_META = intArrayOf(
            0,
            KeyEvent.META_SHIFT_ON or KeyEvent.META_SHIFT_LEFT_ON,
            KeyEvent.META_ALT_ON or KeyEvent.META_ALT_RIGHT_ON,
            KeyEvent.META_SHIFT_ON or KeyEvent.META_SHIFT_LEFT_ON or KeyEvent.META_ALT_ON or KeyEvent.META_ALT_RIGHT_ON,
        )
    }
}
