package org.lineageos.pcwayland

import android.content.Context
import org.lineageos.pcwayland.core.AudioOutFormat
import org.lineageos.pcwayland.core.MicInFormat
import java.io.File

/**
 * The containers' sound pipes in [dir] (/data/misc/pc-wayland/<user>/audio): pc-containerd makes a
 * `<container>.out` and a `<container>.in` for each container before its PipeWire starts. Each `.out` gets
 * its own [AudioOut], so each container plays on its own AudioTrack and Android mixes them; each `.in` gets
 * a [MicIn]. The folder is looked at every [SCAN_MS]: a pipe that goes away (the container was deleted or
 * renamed) stops.
 */
class AudioHub(private val context: Context, private val dir: String) {
    @Volatile
    private var isRunning = false
    private var thread: Thread? = null
    private val running = mutableMapOf<String, () -> Unit>()

    private val starters: Map<String, (String) -> () -> Unit> = mapOf(
        AudioOutFormat.OUT_SUFFIX to { path -> AudioOut(path).also { it.start() }::stop },
        MicInFormat.IN_SUFFIX to { path -> MicIn(context, path).also { it.start() }::stop },
    )

    @Synchronized
    fun start() {
        if (thread != null) return
        isRunning = true
        thread = Thread(::run, "audio-hub").apply { start() }
    }

    /** The pipes stop within a scan. */
    @Synchronized
    fun stop() {
        isRunning = false
        thread = null
    }

    private fun run() {
        while (isRunning) {
            sync()
            Thread.sleep(SCAN_MS)
        }
        running.values.forEach { it() }
        running.clear()
    }

    private fun sync() {
        val present = File(dir).list().orEmpty().filter(::isPipeName).map { "$dir/$it" }.toSet()
        (running.keys - present).forEach { running.remove(it)?.invoke() }
        (present - running.keys).forEach { running[it] = starterOf(it)(it) }
    }

    private fun isPipeName(name: String) = starters.keys.any(name::endsWith)

    private fun starterOf(path: String) = starters.entries.first { path.endsWith(it.key) }.value

    companion object {
        private const val SCAN_MS = 1_000L
    }
}
