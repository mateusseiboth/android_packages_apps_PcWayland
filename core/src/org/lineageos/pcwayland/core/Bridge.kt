package org.lineageos.pcwayland.core

/**
 * The bridge between the containers and Android (BRIDGE.md): a Unix stream socket next to the Wayland one
 * (/run/pc-wayland/bridge inside every container), one JSON object per line, files as SCM_RIGHTS on the
 * line that names them.
 */
object Bridge {
    const val SOCKET_NAME = "bridge"
    const val VERSION = 1L
    const val MAX_LINE_BYTES = 65_536
    const val MAX_FDS_PER_LINE = 4

    /** Received and not yet claimed by a line: past this the peer is not following the protocol. */
    const val MAX_QUEUED_FDS = 16

    /** Connectable by every container user (mapped uids, not Android's), as wayland-0. */
    const val SOCKET_MODE = 0b110_110_110

    const val HELLO = "hello"

    fun socketPath(socketRoot: String, user: Int) = "$socketRoot/$user/$SOCKET_NAME"
}

/** One line: [type] is "hello" or "<service>.<verb>"; the other members are the message's fields. */
class BridgeMessage(val type: String, val fields: Map<String, Any?> = emptyMap()) {
    val service get() = type.substringBefore('.', "")
    val verb get() = type.substringAfter('.', "")

    /** How many fds came with the line ("fds"), within [Bridge.MAX_FDS_PER_LINE]. */
    val fdCount get() = long(FDS)?.coerceIn(0L, Bridge.MAX_FDS_PER_LINE.toLong())?.toInt() ?: 0

    fun string(key: String): String? = fields[key] as? String

    fun long(key: String): Long? = fields[key] as? Long

    fun flag(key: String): Boolean = fields[key] as? Boolean ?: false

    fun map(key: String): Map<*, *>? = fields[key] as? Map<*, *>

    fun list(key: String): List<*> = fields[key] as? List<*> ?: emptyList<Any?>()

    fun encode(): String = Json.write(mapOf<String, Any?>("type" to type) + fields.filterKeys { it != "type" }) + "\n"

    /** The same line, saying it carries [count] files ("fds"). */
    fun withFds(count: Int) = BridgeMessage(type, fields + (FDS to count.toLong()))

    companion object {
        private const val FDS = "fds"

        /** Null for a line that is not an object with a string "type". */
        fun parse(line: String): BridgeMessage? {
            @Suppress("UNCHECKED_CAST")
            val fields = Json.parseOrNull(line) as? Map<String, Any?> ?: return null
            val type = fields["type"] as? String ?: return null
            return BridgeMessage(type, fields)
        }
    }
}

/**
 * Who is on the other end of a connection: a process of one of this Android user's containers. The uid
 * (SO_PEERCRED) tells the user, the cgroup tells the container. pc-containerd's ids (ids.h) and cgroups
 * (cgroup.c): change them together.
 */
object BridgePeers {
    private const val HOST_ID_START = 2_000_000_000L
    private const val USER_OFFSET = 100_000L
    private const val CONTAINER_ID_COUNT = 65_536L
    const val CGROUP_PARENT = "pc-containers"
    private val NAME = Regex("[a-z0-9][a-z0-9-]{0,30}")

    /** A uid of one of [user]'s containers. */
    fun isContainerUid(uid: Long, user: Int): Boolean {
        val base = HOST_ID_START + user * USER_OFFSET
        return uid in base until base + CONTAINER_ID_COUNT
    }

    /** The cgroup folder of [user]'s containers: u<user>-<name>, in [CGROUP_PARENT]. */
    fun groupPrefix(user: Int) = "u$user-"

    /** The container of a cgroup path ("/pc-containers/u10-fedora/..." or "pc-containers/u10-fedora"). */
    fun containerOfGroup(path: String, user: Int): String? {
        val parts = path.split('/').filter { it.isNotEmpty() }
        if (parts.size < 2 || parts[0] != CGROUP_PARENT) return null
        val name = parts[1].removePrefix(groupPrefix(user)).takeIf { it != parts[1] } ?: return null
        return name.takeIf { NAME.matches(it) }
    }

    /** The container of a /proc/<pid>/cgroup text, by its cgroup v2 line ("0::/pc-containers/u10-fedora"). */
    fun containerOfProcCgroup(text: String, user: Int): String? =
        text.lineSequence().firstOrNull { it.startsWith("0::") }?.let { containerOfGroup(it.removePrefix("0::"), user) }

    /** True when a cgroup.procs text lists [pid]. */
    fun hasPid(procs: String, pid: Int): Boolean = procs.lineSequence().any { it.trim() == pid.toString() }
}
