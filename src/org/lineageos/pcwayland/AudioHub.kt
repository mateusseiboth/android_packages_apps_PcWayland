package org.lineageos.pcwayland

import android.content.Context
import android.os.FileObserver
import org.lineageos.pcwayland.core.AudioOutFormat
import org.lineageos.pcwayland.core.MicInFormat
import java.io.File

/**
 * The containers' sound pipes in [dir] (/data/misc/pc-wayland/<user>/audio): pc-containerd makes a
 * `<container>.out` and a `<container>.in` for each container before its PipeWire starts. Each `.out` gets
 * its own [AudioOut], so each container plays on its own AudioTrack and Android mixes them; each `.in` gets
 * a [MicIn]. The folder is watched with inotify for names that come and go (pc-containerd makes it at the
 * first container's start, so its parent is watched for it too): a pipe that goes away (the container was
 * deleted or renamed) stops. Nothing runs while no pipe changes, so a sleeping PC is not woken to look.
 */
class AudioHub(private val context: Context, private val dir: String) {
    private var isRunning = false
    private var observers: List<FileObserver> = emptyList()
    private val running = mutableMapOf<String, () -> Unit>()

    private val starters: Map<String, (String) -> () -> Unit> = mapOf(
        AudioOutFormat.OUT_SUFFIX to { path -> AudioOut(path).also { it.start() }::stop },
        MicInFormat.IN_SUFFIX to { path -> MicIn(context, path).also { it.start() }::stop },
    )

    @Synchronized
    fun start() {
        if (isRunning) return
        isRunning = true
        watch()
    }

    /** The watches end and the pipes stop at once. */
    @Synchronized
    fun stop() {
        isRunning = false
        observers.forEach(FileObserver::stopWatching)
        observers = emptyList()
        running.values.forEach { it() }
        running.clear()
    }

    // Arms the watches again: the parent for the folder coming or going (a folder made again is a new inode),
    // the folder for its pipes. A folder that does not exist yet is not watched until the parent reports it.
    @Synchronized
    private fun watch() {
        if (!isRunning) return
        observers.forEach(FileObserver::stopWatching)
        val folder = File(dir)
        observers = listOfNotNull(
            folder.parentFile?.let { parent -> observerOf(parent) { name -> if (name == folder.name) watch() } },
            observerOf(folder) { sync() },
        ).onEach(FileObserver::startWatching)
        sync()
    }

    @Synchronized
    private fun sync() {
        if (!isRunning) return
        val present = File(dir).list().orEmpty().filter(::isPipeName).map { "$dir/$it" }.toSet()
        (running.keys - present).forEach { running.remove(it)?.invoke() }
        (present - running.keys).forEach { running[it] = starterOf(it)(it) }
    }

    private fun isPipeName(name: String) = starters.keys.any(name::endsWith)

    private fun starterOf(path: String) = starters.entries.first { path.endsWith(it.key) }.value

    // Only names coming and going: reads and writes on the pipes raise no event.
    private fun observerOf(folder: File, onName: (String?) -> Unit) = object : FileObserver(folder, NAME_EVENTS) {
        override fun onEvent(event: Int, path: String?) = onName(path)
    }

    companion object {
        private const val NAME_EVENTS =
            FileObserver.CREATE or FileObserver.DELETE or FileObserver.MOVED_FROM or FileObserver.MOVED_TO
    }
}
