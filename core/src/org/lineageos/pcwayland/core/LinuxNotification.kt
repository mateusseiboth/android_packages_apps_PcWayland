package org.lineageos.pcwayland.core

/** A picture that came with a notification: its format, and which of the line's fds holds the bytes. */
data class BridgePicture(val format: TrayIconFormat, val fd: Int, val width: Int, val height: Int)

data class NotificationAction(val key: String, val label: String)

/**
 * A container's notification as pc-notifications sends it ("notifications.notify", BRIDGE.md). [id] is
 * the server's, unique in its container; [body] is the spec's markup.
 */
data class LinuxNotification(
    val id: Int,
    val appName: String,
    val desktopEntry: String,
    val summary: String,
    val body: String,
    val actions: List<NotificationAction>,
    val hasDefault: Boolean,
    val urgency: Int,
    val category: String,
    val isSilent: Boolean,
    val isReplay: Boolean,
    val progress: Int,
    val icon: BridgePicture?,
    val image: BridgePicture?,
) {
    /** The Linux app it is from, for its channel: the desktop entry, else the name it gave. */
    val appKey get() = desktopEntry.ifEmpty { appName }.ifEmpty { UNKNOWN_APP }

    val isCritical get() = urgency == URGENCY_CRITICAL

    companion object {
        const val SERVICE = "notifications"
        const val DEFAULT_ACTION = "default"
        const val URGENCY_CRITICAL = 2
        private const val UNKNOWN_APP = "linux"
        private const val MAX_ID = 0xffff_ffffL

        private val FORMATS = mapOf("png" to TrayIconFormat.Png, "svg" to TrayIconFormat.Svg, "argb32" to TrayIconFormat.Argb32)

        /** Null when the message has no usable id. */
        fun of(message: BridgeMessage): LinuxNotification? {
            val id = message.long("id")?.takeIf { it in 1..MAX_ID } ?: return null
            return LinuxNotification(
                id.toInt(),
                message.string("app_name").orEmpty(),
                message.string("desktop_entry").orEmpty(),
                message.string("summary").orEmpty(),
                message.string("body").orEmpty(),
                message.list("actions").mapNotNull(::actionOf),
                message.flag("default"),
                message.long("urgency")?.toInt() ?: 1,
                message.string("category").orEmpty(),
                message.flag("silent") || message.flag("replay"),
                message.flag("replay"),
                message.long("progress")?.toInt() ?: -1,
                pictureOf(message.map("icon"), message.fdCount),
                pictureOf(message.map("image"), message.fdCount),
            )
        }

        private fun actionOf(entry: Any?): NotificationAction? {
            val map = entry as? Map<*, *> ?: return null
            val key = map["key"] as? String ?: return null
            val label = map["label"] as? String ?: return null
            return NotificationAction(key, label).takeIf { key != DEFAULT_ACTION && label.isNotBlank() }
        }

        private fun pictureOf(map: Map<*, *>?, fdCount: Int): BridgePicture? {
            map ?: return null
            val format = FORMATS[map["format"] as? String] ?: return null
            val fd = (map["fd"] as? Long)?.toInt()?.takeIf { it in 0 until fdCount } ?: return null
            val width = (map["width"] as? Long)?.toInt() ?: 0
            val height = (map["height"] as? Long)?.toInt() ?: 0
            return BridgePicture(format, fd, width, height)
        }
    }
}

/** What goes back to pc-notifications ("notifications.action", "notifications.closed"). */
object NotificationReplies {
    fun action(id: Int, key: String, token: String) = BridgeMessage(
        "${LinuxNotification.SERVICE}.action",
        mapOf("id" to id.toLong().and(0xffff_ffffL), "key" to key, "token" to token),
    )

    fun closed(id: Int) = BridgeMessage("${LinuxNotification.SERVICE}.closed", mapOf("id" to id.toLong().and(0xffff_ffffL)))
}
