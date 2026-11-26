package org.lineageos.pcwayland.core

/**
 * Keeps the launcher's Linux apps in step with the containers. pc-containerd has no change signal, so
 * the app looks again every few seconds while a container runs (apps are installed or removed only
 * then) and rarely otherwise. A stopped container is read once more after it stops, then remembered.
 */
class AppWatch(private val runningPollMs: Long = 5_000, private val idlePollMs: Long = 30_000) {
    private class Snapshot(val apps: List<LinuxApp>, val wasRunning: Boolean)

    private val snapshots = mutableMapOf<String, Snapshot>()
    private var lastApps: List<LinuxApp>? = null
    private var locale: String? = null

    /** The containers to ask for `apps` now, in the order of [containers]. */
    fun containersToRead(containers: List<LinuxContainer>, locale: String): List<String> {
        if (this.locale != null && locale != this.locale) snapshots.clear()
        this.locale = locale
        return containers.filter(::needsRead).map { it.name }
    }

    /**
     * Takes the `apps` answers ([read], by container) and returns every app when the list changed since
     * the last call, else null. Null too while a container never read could not be read: publishing
     * then would take its apps off the launcher.
     */
    fun update(containers: List<LinuxContainer>, read: Map<String, List<LinuxApp>>): List<LinuxApp>? {
        snapshots.keys.retainAll(containers.map { it.name }.toSet())
        for (container in containers) {
            val apps = read[container.name] ?: continue
            snapshots[container.name] = Snapshot(apps, container.isRunning)
        }
        if (containers.any { it.name !in snapshots }) return null
        val apps = containers.flatMap { snapshots.getValue(it.name).apps }
        if (apps == lastApps) return null
        lastApps = apps
        return apps
    }

    /** [containers] is null when pc-containerd could not be reached. */
    fun nextDelayMs(containers: List<LinuxContainer>?): Long =
        if (containers.orEmpty().any { it.isRunning }) runningPollMs else idlePollMs

    private fun needsRead(container: LinuxContainer): Boolean {
        val snapshot = snapshots[container.name] ?: return true
        return container.isRunning || snapshot.wasRunning
    }
}
