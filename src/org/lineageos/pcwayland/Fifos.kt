package org.lineageos.pcwayland

import android.system.Os
import android.system.OsConstants
import java.io.FileDescriptor

/** The FIFOs the containers write into, next to the Wayland socket (open, and audio/ with each container's sound). */
object Fifos {
    /**
     * Makes the FIFO at [path] (again, when something else is there) with [mode], and opens it for reading
     * and writing: writers can come and go without an end of file, and a writer never waits for a reader.
     * Throws ErrnoException.
     */
    fun open(path: String, mode: Int): FileDescriptor {
        make(path, mode)
        return Os.open(path, OsConstants.O_RDWR or OsConstants.O_CLOEXEC, 0)
    }

    // Android services run with umask 077: the mode is set again after mkfifo.
    private fun make(path: String, mode: Int) {
        val stat = runCatching { Os.lstat(path) }.getOrNull()
        if (stat != null && !OsConstants.S_ISFIFO(stat.st_mode)) Os.remove(path)
        if (stat == null || !OsConstants.S_ISFIFO(stat.st_mode)) Os.mkfifo(path, mode)
        Os.chmod(path, mode)
    }
}
