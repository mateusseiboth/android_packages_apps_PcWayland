package org.lineageos.pcwayland.core

/**
 * A desktop entry's Exec line as an argv (Desktop Entry Specification, "The Exec key"): words split on
 * spaces, double quotes with \" \` \$ \\ escapes, field codes (%f %F %u %U %i %c %k and the deprecated
 * ones) removed because Linux apps are opened without files, %% kept as %. Broken lines give no argv.
 */
object DesktopExec {
    fun argvOf(exec: String): List<String> {
        val words = splitWords(exec) ?: return emptyList()
        return words.map(::withoutFieldCodes).filter { it.isNotEmpty() }
    }

    private class Word(val text: StringBuilder = StringBuilder(), var wasQuoted: Boolean = false)

    private fun splitWords(exec: String): List<String>? {
        val words = mutableListOf<String>()
        var current: Word? = null
        var i = 0
        while (i < exec.length) {
            val c = exec[i]
            when {
                c == '"' -> {
                    val end = readQuoted(exec, i + 1, (current ?: Word().also { current = it }).text) ?: return null
                    current!!.wasQuoted = true
                    i = end
                }
                c == ' ' || c == '\t' -> {
                    current?.let { words.add(it.text.toString()) }
                    current = null
                }
                else -> (current ?: Word().also { current = it }).text.append(c)
            }
            i++
        }
        current?.let { words.add(it.text.toString()) }
        return words
    }

    // Reads up to the closing quote; returns its index, or null when there is none.
    private fun readQuoted(exec: String, start: Int, out: StringBuilder): Int? {
        var i = start
        while (i < exec.length) {
            val c = exec[i]
            if (c == '"') return i
            if (c == '\\' && i + 1 < exec.length && exec[i + 1] in "\"`$\\") {
                out.append(exec[i + 1])
                i += 2
                continue
            }
            out.append(c)
            i++
        }
        return null
    }

    private fun withoutFieldCodes(word: String): String {
        val out = StringBuilder()
        var i = 0
        while (i < word.length) {
            val c = word[i]
            if (c == '%' && i + 1 < word.length) {
                if (word[i + 1] == '%') out.append('%')
                i += 2
                continue
            }
            out.append(c)
            i++
        }
        return out.toString()
    }
}
