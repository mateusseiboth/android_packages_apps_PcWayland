package org.lineageos.pcwayland

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Intent
import android.net.Uri
import org.lineageos.pcwayland.core.PortalReplies
import org.lineageos.pcwayland.core.PortalRequest
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger

/**
 * Remote control of the Linux session (the RemoteDesktop portal, BRIDGE.md): once the person agrees, an app types
 * into the focused Linux window of its own container (dictation, paste). The keys go into the compositor's seat as
 * if typed (NativeCompositor.nativeInjectKey), never into Android's input: Android apps and the windows of other
 * containers do not get them. An ongoing notification says who may type and stops it.
 */
class LinuxRemoteInput(private val app: WaylandApp) {
    private class Session(val peer: BridgePeer, val id: Long, val serial: Int)

    private val sessions = ConcurrentHashMap<Pair<BridgePeer, Long>, Session>()
    private val notifications = app.getSystemService(NotificationManager::class.java)

    fun countOf(peer: BridgePeer) = sessions.keys.count { it.first == peer }

    /** The person agreed: the session may type from now on. */
    fun start(peer: BridgePeer, request: PortalRequest.RemoteStart) {
        val session = Session(peer, request.id, SERIALS.incrementAndGet())
        sessions[peer to request.id] = session
        showNotification(session, request.appId.ifEmpty { peer.container })
    }

    fun key(peer: BridgePeer, request: PortalRequest.RemoteKey) {
        val session = sessions[peer to request.id] ?: return
        NativeCompositor.nativeInjectKey(
            peer.container.toByteArray(), session.serial.toLong(), request.value, request.isKeysym, request.isPressed,
        )
    }

    /** pc-portal ended the session (the app closed it). */
    fun stop(peer: BridgePeer, id: Long) {
        sessions.remove(peer to id)?.let(::end)
    }

    /** The notification's Stop: the app hears that its session closed. */
    fun stopFromNotification(serial: Int) {
        sessions.values.filter { it.serial == serial }.forEach { session ->
            sessions.remove(session.peer to session.id)
            end(session)
            session.peer.send(PortalReplies.remoteStopped(session.id))
        }
    }

    fun onDisconnected(peer: BridgePeer) {
        sessions.keys.filter { it.first == peer }.forEach { key -> sessions.remove(key)?.let(::end) }
    }

    private fun end(session: Session) {
        NativeCompositor.nativeReleaseInjected(session.serial.toLong())
        notifications.cancel(NOTIFICATION_TAG, session.serial)
    }

    private fun showNotification(session: Session, label: String) {
        notifications.createNotificationChannel(
            NotificationChannel(CHANNEL, app.getString(R.string.remote_channel), NotificationManager.IMPORTANCE_DEFAULT).apply {
                setSound(null, null)
                enableVibration(false)
            },
        )
        val intent = Intent(ACTION_STOP, Uri.fromParts(URI_SCHEME, session.serial.toString(), null), app, RemoteInputStopReceiver::class.java)
        val stop = PendingIntent.getBroadcast(app, session.serial, intent, PendingIntent.FLAG_IMMUTABLE)
        val notification = Notification.Builder(app, CHANNEL)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(app.getString(R.string.remote_active, label))
            .setContentText(app.getString(R.string.remote_active_text))
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setCategory(Notification.CATEGORY_STATUS)
            .addAction(Notification.Action.Builder(null, app.getString(R.string.remote_stop), stop).build())
            .build()
        notifications.notify(NOTIFICATION_TAG, session.serial, notification)
    }

    companion object {
        private const val CHANNEL = "remote_input"
        private const val NOTIFICATION_TAG = "remote_input"
        private const val URI_SCHEME = "pcwayland-remote"
        const val ACTION_STOP = "org.lineageos.pcwayland.action.STOP_REMOTE_INPUT"
        private val SERIALS = AtomicInteger()

        /** The session a Stop intent names (RemoteInputStopReceiver). */
        fun serialOf(intent: Intent): Int? = intent.data?.schemeSpecificPart?.toIntOrNull()
    }
}
