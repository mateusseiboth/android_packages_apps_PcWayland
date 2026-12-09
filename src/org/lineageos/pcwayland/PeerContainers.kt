package org.lineageos.pcwayland

import org.lineageos.pcwayland.core.BridgePeers
import java.io.File

/**
 * The container a host process runs in, by its cgroup: pc-containerd puts each container in
 * /sys/fs/cgroup/pc-containers/u<user>-<name> (its children too, when the container makes some).
 */
object PeerContainers {
    private const val CGROUP_ROOT = "/sys/fs/cgroup"
    private const val MAX_DEPTH = 8

    // /proc/<pid> of a container process is hidden from the system uid (proc's hidepid=2, group readproc),
    // so the cgroups' process lists, which everyone may read, come next.
    private val RESOLVERS: List<(Int, Int) -> String?> = listOf(::fromProc, ::fromGroupProcs)

    fun containerOf(pid: Int, user: Int): String? = RESOLVERS.firstNotNullOfOrNull { it(pid, user) }

    private fun fromProc(pid: Int, user: Int): String? =
        readOrNull(File("/proc/$pid/cgroup"))?.let { BridgePeers.containerOfProcCgroup(it, user) }

    private fun fromGroupProcs(pid: Int, user: Int): String? {
        val parent = File(CGROUP_ROOT, BridgePeers.CGROUP_PARENT)
        val groups = parent.listFiles().orEmpty().filter { it.isDirectory && it.name.startsWith(BridgePeers.groupPrefix(user)) }
        val group = groups.firstOrNull { holds(it, pid, MAX_DEPTH) } ?: return null
        return BridgePeers.containerOfGroup("${BridgePeers.CGROUP_PARENT}/${group.name}", user)
    }

    private fun holds(dir: File, pid: Int, depth: Int): Boolean {
        if (BridgePeers.hasPid(readOrNull(File(dir, "cgroup.procs")).orEmpty(), pid)) return true
        if (depth == 0) return false
        return dir.listFiles().orEmpty().filter { it.isDirectory }.any { holds(it, pid, depth - 1) }
    }

    private fun readOrNull(file: File): String? = runCatching { file.readText() }.getOrNull()
}
