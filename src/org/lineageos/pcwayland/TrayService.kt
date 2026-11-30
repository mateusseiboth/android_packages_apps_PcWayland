package org.lineageos.pcwayland

import android.app.Service
import android.content.Intent
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger

/**
 * SystemUI binds here, in the person's user, to show the tray icons of the containers' apps. Only an app
 * signed like the system holds [TrayContract.PERMISSION]. Every message is one-way: SystemUI never waits
 * on this process, nor this process on a container.
 */
class TrayService : Service() {
    private val messenger = Messenger(object : Handler(Looper.getMainLooper()) {
        override fun handleMessage(msg: Message) {
            HANDLERS[msg.what]?.invoke(msg)
        }
    })

    override fun onBind(intent: Intent?): IBinder = messenger.binder

    private companion object {
        val HANDLERS: Map<Int, (Message) -> Unit> = mapOf(
            TrayContract.MSG_REGISTER to { msg -> msg.replyTo?.let(TrayHub::register) },
            TrayContract.MSG_UNREGISTER to { msg -> msg.replyTo?.let(TrayHub::unregister) },
            TrayContract.MSG_ACTION to { msg ->
                TrayHub.onAction(msg.arg1, msg.arg2, msg.peekData()?.getInt(TrayContract.KEY_ARGUMENT) ?: 0)
            },
        )
    }
}
