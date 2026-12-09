package org.lineageos.pcwayland

import android.content.Context
import android.hardware.input.InputManager
import android.os.Handler
import android.os.Looper
import android.view.InputDevice

/**
 * Tells the compositor whether Android has a touch screen and a stylus, at start and whenever a device
 * comes, goes or changes: the seat offers wl_touch and the tablet only then.
 */
object InputDevices : InputManager.InputDeviceListener {
    private var isWatching = false
    private val STYLUS_SOURCES = listOf(InputDevice.SOURCE_STYLUS, InputDevice.SOURCE_BLUETOOTH_STYLUS)

    fun watch(context: Context) {
        if (isWatching) return
        isWatching = true
        context.getSystemService(InputManager::class.java)
            .registerInputDeviceListener(this, Handler(Looper.getMainLooper()))
        update()
    }

    override fun onInputDeviceAdded(deviceId: Int) = update()

    override fun onInputDeviceRemoved(deviceId: Int) = update()

    override fun onInputDeviceChanged(deviceId: Int) = update()

    private fun update() {
        val devices = InputDevice.getDeviceIds().toList().mapNotNull { InputDevice.getDevice(it) }
        val hasTouchScreen = devices.any { it.supportsSource(InputDevice.SOURCE_TOUCHSCREEN) }
        val hasStylus = devices.any { device -> STYLUS_SOURCES.any(device::supportsSource) }
        NativeCompositor.nativeSetInputDevices(hasTouchScreen, hasStylus)
    }
}
