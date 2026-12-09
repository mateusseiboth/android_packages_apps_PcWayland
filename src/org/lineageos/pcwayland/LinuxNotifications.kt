package org.lineageos.pcwayland

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationChannelGroup
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.os.Bundle
import android.system.Os
import android.text.Html
import android.util.Log
import org.lineageos.pcwayland.core.AppShortcut
import org.lineageos.pcwayland.core.BridgeMessage
import org.lineageos.pcwayland.core.BridgePicture
import org.lineageos.pcwayland.core.LinuxNotification
import org.lineageos.pcwayland.core.NotificationReplies
import org.lineageos.pcwayland.core.TrayIcon
import java.io.FileDescriptor
import java.security.SecureRandom
import java.util.concurrent.ConcurrentHashMap

/**
 * The containers' notifications in Android (the bridge's "notifications" service, BRIDGE.md). Each Linux
 * app has its own channel, in a group per container, so the person mutes or silences it in Settings like
 * an Android app, and Do Not Disturb treats it the same way. Buttons, clicks and dismissals go back to the
 * container's pc-notifications, which tells the app.
 */
class LinuxNotifications(private val app: WaylandApp) : BridgeHandler {
    /** The Linux app a notification is from: its launcher entry when there is one. */
    private data class LinuxAppRef(val container: String, val key: String, val label: String, val shortcut: AppShortcut?) {
        val channelId get() = "$CHANNEL_PREFIX$container/$key"

        fun isWindowOf(appId: String) =
            appId.equals(key, ignoreCase = true) || AppShortcut.ofAppId(listOfNotNull(shortcut), appId) != null
    }

    private data class Key(val container: String, val id: Int)

    private data class Shown(val app: LinuxAppRef, val hasDefault: Boolean)

    override val service = LinuxNotification.SERVICE

    private val manager get() = app.getSystemService(NotificationManager::class.java)
    private val catalog get() = AppCatalog(app)
    private val random = SecureRandom()

    /** The connection of each container's pc-notifications: replies go there. */
    private val owners = ConcurrentHashMap<String, BridgePeer>()
    private val shown = ConcurrentHashMap<Key, Shown>()
    private val channels = ConcurrentHashMap.newKeySet<String>()

    private val verbs: Map<String, (BridgePeer, BridgeMessage, List<FileDescriptor>) -> Unit> = mapOf(
        "notify" to ::post,
        "close" to { peer: BridgePeer, message: BridgeMessage, _: List<FileDescriptor> ->
            message.long("id")?.let { cancel(peer.container, it.toInt()) }
            Unit
        },
    )

    private val intentActions: Map<String, (String, Int, String) -> Unit> = mapOf(
        ACTION_INVOKE to ::onInvoked,
        ACTION_DISMISS to { container: String, id: Int, _: String -> onDismissed(container, id) },
    )

    // A new pc-notifications of the container: what an earlier one showed can no longer be answered. It
    // sends again the notifications it still has.
    override fun onHello(peer: BridgePeer) {
        owners[peer.container] = peer
        cancelAll(peer.container)
    }

    override fun onDisconnected(peer: BridgePeer) {
        if (owners.remove(peer.container, peer)) cancelAll(peer.container)
    }

    override fun onMessage(peer: BridgePeer, message: BridgeMessage, fds: List<FileDescriptor>) {
        val verb = verbs[message.verb]
        if (verb == null) {
            Log.w(TAG, "notifications: $peer: ${message.type} unknown")
            return
        }
        verb(peer, message, fds)
    }

    /** NotificationActionReceiver, main thread: a click, a button or a dismissal. */
    fun onIntent(intent: Intent) {
        val uri = intent.data ?: return
        val container = uri.authority ?: return
        val id = uri.pathSegments.getOrNull(0)?.toIntOrNull() ?: return
        intentActions[intent.action]?.invoke(container, id, uri.pathSegments.getOrNull(1).orEmpty())
    }

    private fun post(peer: BridgePeer, message: BridgeMessage, fds: List<FileDescriptor>) {
        val notification = LinuxNotification.of(message) ?: return
        val linuxApp = appOf(peer.container, notification)
        ensureChannel(linuxApp)
        shown[Key(peer.container, notification.id)] = Shown(linuxApp, notification.hasDefault)
        manager.notify(tagOf(peer.container), notification.id, build(linuxApp, notification, fds))
    }

    private fun cancel(container: String, id: Int) {
        shown.remove(Key(container, id))
        manager.cancel(tagOf(container), id)
    }

    private fun cancelAll(container: String) {
        val tag = tagOf(container)
        manager.activeNotifications.filter { it.tag == tag }.forEach { manager.cancel(tag, it.id) }
        shown.keys.removeIf { it.container == container }
    }

    // The launcher's entry names the channel (the .desktop's Name); an app without one goes by the name
    // it gave the server.
    private fun appOf(container: String, notification: LinuxNotification): LinuxAppRef {
        val shortcuts = catalog.shortcuts().filter { it.app.container == container }
        val shortcut = AppShortcut.ofAppId(shortcuts, notification.desktopEntry) ?: AppShortcut.ofAppId(shortcuts, notification.appName)
        val key = shortcut?.app?.id ?: notification.appKey
        return LinuxAppRef(container, key, shortcut?.label ?: notification.appName.ifEmpty { key }, shortcut)
    }

    // Once per process and name: creating it again only renames it, and the person's settings stay.
    // Blockable: the system uid's apps are not, unless their channels say so.
    private fun ensureChannel(linuxApp: LinuxAppRef) {
        if (!channels.add(linuxApp.channelId + "\n" + linuxApp.label)) return
        val group = GROUP_PREFIX + linuxApp.container
        manager.createNotificationChannelGroup(
            NotificationChannelGroup(group, app.getString(R.string.notification_group, linuxApp.container)),
        )
        val channel = NotificationChannel(linuxApp.channelId, linuxApp.label, NotificationManager.IMPORTANCE_HIGH)
        channel.group = group
        channel.setBlockable(true)
        manager.createNotificationChannel(channel)
    }

    private fun build(linuxApp: LinuxAppRef, notification: LinuxNotification, fds: List<FileDescriptor>): Notification {
        val container = linuxApp.container
        val body = textOf(notification.body)
        val builder = Notification.Builder(app, linuxApp.channelId)
            .setSmallIcon(R.drawable.ic_notification)
            .setLargeIcon(pictureOf(notification, fds) ?: linuxApp.shortcut?.let { catalog.bitmapFor(it.id) })
            .setContentTitle(notification.summary.ifEmpty { linuxApp.label })
            .setContentText(body)
            .setStyle(Notification.BigTextStyle().bigText(body))
            .setCategory(categoryOf(notification.category))
            .setGroup(linuxApp.channelId)
            .setSilent(notification.isSilent)
            .setOnlyAlertOnce(true)
            .setShowWhen(true)
            .setContentIntent(intentOf(ACTION_INVOKE, container, notification.id, LinuxNotification.DEFAULT_ACTION))
            .setDeleteIntent(intentOf(ACTION_DISMISS, container, notification.id, ""))
            .addExtras(Bundle().apply { putString(Notification.EXTRA_SUBSTITUTE_APP_NAME, linuxApp.label) })
        notification.actions.take(MAX_BUTTONS).forEach { action ->
            builder.addAction(Notification.Action.Builder(null, action.label, intentOf(ACTION_INVOKE, container, notification.id, action.key)).build())
        }
        if (notification.progress >= 0) builder.setProgress(PROGRESS_MAX, notification.progress, false)
        return builder.build()
    }

    // The image first (image-data, image-path), else the icon the app named.
    private fun pictureOf(notification: LinuxNotification, fds: List<FileDescriptor>): Bitmap? =
        listOfNotNull(notification.image, notification.icon).firstNotNullOfOrNull { decode(it, fds) }

    private fun decode(picture: BridgePicture, fds: List<FileDescriptor>): Bitmap? {
        val bytes = bytesOf(fds.getOrNull(picture.fd) ?: return null) ?: return null
        return IconBitmaps.decode(TrayIcon(picture.format, picture.width, picture.height, bytes), PICTURE_PX)
    }

    // pread: the memfd's offset is the sender's, already at the end.
    private fun bytesOf(fd: FileDescriptor): ByteArray? = runCatching {
        val size = Os.fstat(fd).st_size
        if (size <= 0 || size > MAX_PICTURE_BYTES) return null
        val bytes = ByteArray(size.toInt())
        var done = 0
        while (done < bytes.size) {
            val count = Os.pread(fd, bytes, done, bytes.size - done, done.toLong())
            if (count <= 0) return null
            done += count
        }
        bytes
    }.getOrNull()

    // The spec's markup (b, i, u, a; img has no place here) and its line breaks.
    private fun textOf(markup: String): CharSequence =
        Html.fromHtml(markup.replace(IMAGE_TAG, "").replace("\n", "<br>"), Html.FROM_HTML_MODE_LEGACY).trim()

    private fun intentOf(action: String, container: String, id: Int, key: String): PendingIntent {
        val uri = Uri.Builder().scheme(URI_SCHEME).authority(container).appendPath(id.toString()).appendPath(key).build()
        val intent = Intent(action, uri, app, NotificationActionReceiver::class.java)
        return PendingIntent.getBroadcast(app, 0, intent, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
    }

    // A click raises the app's window right away; the token lets the app pick the window itself
    // (xdg-activation), and the action reaches it as ActionInvoked. Without pc-notifications nobody would
    // answer: the notification goes.
    private fun onInvoked(container: String, id: Int, key: String) {
        val entry = shown[Key(container, id)]
        if (key == LinuxNotification.DEFAULT_ACTION) entry?.let(::raise)
        val owner = owners[container] ?: return cancel(container, id)
        owner.send(NotificationReplies.action(id, key, issueToken()))
    }

    private fun onDismissed(container: String, id: Int) {
        shown.remove(Key(container, id))
        owners[container]?.send(NotificationReplies.closed(id))
    }

    // Its newest window, else, when the notification has no default action of its own, the app itself.
    private fun raise(entry: Shown) {
        if (app.windows.activateNewest(entry.app::isWindowOf) || entry.hasDefault) return
        entry.app.shortcut?.let { LaunchActivity.launch(app, it.id) }
    }

    private fun issueToken(): String {
        if (!CompositorService.isServing) return ""
        val token = ByteArray(TOKEN_BYTES).also(random::nextBytes).joinToString("") { "%02x".format(it) }
        NativeCompositor.nativeAddActivationToken(token)
        return token
    }

    private fun tagOf(container: String) = TAG_PREFIX + container

    private fun categoryOf(category: String): String? =
        CATEGORIES[category] ?: CATEGORY_CLASSES[category.substringBefore('.')]

    companion object {
        private const val TAG = "PcWayland"
        const val ACTION_INVOKE = "org.lineageos.pcwayland.action.NOTIFICATION_INVOKE"
        const val ACTION_DISMISS = "org.lineageos.pcwayland.action.NOTIFICATION_DISMISS"
        private const val URI_SCHEME = "pc-linux-notification"
        private const val TAG_PREFIX = "linux:"
        private const val CHANNEL_PREFIX = "linux:"
        private const val GROUP_PREFIX = "linux:"
        private const val MAX_BUTTONS = 3
        private const val PROGRESS_MAX = 100
        private const val PICTURE_PX = 256
        private const val MAX_PICTURE_BYTES = 1L shl 20
        private const val TOKEN_BYTES = 16
        private val IMAGE_TAG = Regex("<img\\b[^>]*>", RegexOption.IGNORE_CASE)

        // The spec's categories: the exact ones first, then by class.
        private val CATEGORIES = mapOf(
            "call.incoming" to Notification.CATEGORY_CALL,
            "call.unanswered" to Notification.CATEGORY_MISSED_CALL,
            "email.bounced" to Notification.CATEGORY_ERROR,
            "transfer.complete" to Notification.CATEGORY_STATUS,
            "transfer.error" to Notification.CATEGORY_ERROR,
            "network.error" to Notification.CATEGORY_ERROR,
            "device.error" to Notification.CATEGORY_ERROR,
        )
        private val CATEGORY_CLASSES = mapOf(
            "call" to Notification.CATEGORY_CALL,
            "email" to Notification.CATEGORY_EMAIL,
            "im" to Notification.CATEGORY_MESSAGE,
            "presence" to Notification.CATEGORY_SOCIAL,
            "transfer" to Notification.CATEGORY_PROGRESS,
            "device" to Notification.CATEGORY_SYSTEM,
            "network" to Notification.CATEGORY_STATUS,
        )
    }
}
