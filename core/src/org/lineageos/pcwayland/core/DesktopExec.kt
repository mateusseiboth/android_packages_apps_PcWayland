package org.lineageos.pcwayland.core

/**
 * A desktop entry's Exec line as an argv (Desktop Entry Specification, "The Exec key"): words split on
 * spaces, double quotes with \" \` \$ \\ escapes, field codes (%f %F %u %U %i %c %k and the deprecated
 * ones) removed for opening the app without files, %% kept as %. Broken lines give no argv. [expand] fills the
 * daemon's template instead, to open files.
 */
object DesktopExec {
    /** What fills the field codes: files as paths inside the container, and the entry's own values. */
    data class Fill(val files: List<String> = emptyList(), val icon: String = "", val name: String = "", val desktopFile: String = "")

    private val LIST_CODES = setOf("%F", "%U")
    private val FILE_CODES = setOf('f', 'u', 'F', 'U')

    /**
     * The commands to run for [template] (the daemon's exec_args: field codes kept, % written %%): %F and %U
     * take every file, %f and %u one, so a template with only those runs once per file (spec, "The Exec
     * key"); with no file code the files are not passed. URIs are file:// URIs of the paths.
     */
    fun expand(template: List<String>, fill: Fill): List<List<String>> {
        if (template.isEmpty()) return emptyList()
        val takesOne = template.none { it in LIST_CODES } && template.any { word -> FILE_CODES.any { "%$it" in word } }
        if (!takesOne || fill.files.size <= 1) return listOf(expandOnce(template, fill))
        return fill.files.map { expandOnce(template, fill.copy(files = listOf(it))) }
    }

    private fun expandOnce(template: List<String>, fill: Fill): List<String> = template.flatMap { word ->
        WHOLE_WORDS[word]?.invoke(fill) ?: listOf(expandWord(word, fill))
    }

    // Codes that stand for whole words: several files, or --icon and its name.
    private val WHOLE_WORDS: Map<String, (Fill) -> List<String>> = mapOf(
        "%F" to { fill -> fill.files },
        "%U" to { fill -> fill.files.map(::uriOf) },
        "%i" to { fill -> if (fill.icon.isEmpty()) emptyList() else listOf("--icon", fill.icon) },
        "%f" to { fill -> fill.files.take(1) },
        "%u" to { fill -> fill.files.take(1).map(::uriOf) },
    )

    // Inside a word; the deprecated codes (%d %D %n %N %v %m) and unknown ones give nothing.
    private val IN_WORD: Map<Char, (Fill) -> String> = mapOf(
        '%' to { _ -> "%" },
        'f' to { fill -> fill.files.firstOrNull().orEmpty() },
        'F' to { fill -> fill.files.firstOrNull().orEmpty() },
        'u' to { fill -> fill.files.firstOrNull()?.let(::uriOf).orEmpty() },
        'U' to { fill -> fill.files.firstOrNull()?.let(::uriOf).orEmpty() },
        'c' to { fill -> fill.name },
        'k' to { fill -> fill.desktopFile },
        'i' to { fill -> fill.icon },
    )

    private fun expandWord(word: String, fill: Fill): String {
        val out = StringBuilder()
        var i = 0
        while (i < word.length) {
            val c = word[i]
            if (c != '%' || i + 1 >= word.length) {
                out.append(c)
                i++
                continue
            }
            out.append(IN_WORD[word[i + 1]]?.invoke(fill).orEmpty())
            i += 2
        }
        return out.toString()
    }

    /** A file:// URI of an absolute path, with everything but unreserved characters and / percent-encoded. */
    fun uriOf(path: String): String {
        val out = StringBuilder("file://")
        for (byte in path.toByteArray(Charsets.UTF_8)) {
            val c = byte.toInt() and 0xff
            if (c.toChar() in URI_PLAIN) out.append(c.toChar()) else out.append('%').append(HEX[c shr 4]).append(HEX[c and 15])
        }
        return out.toString()
    }

    private const val HEX = "0123456789ABCDEF"
    private val URI_PLAIN = ('a'..'z').toSet() + ('A'..'Z') + ('0'..'9') + setOf('-', '.', '_', '~', '/')

    /**
     * The commands that open [app] (or its action [actionId]) with [files], paths inside the container. A
     * daemon that answers only `apps` version 1 sends no template: the app then opens without the files.
     */
    fun commandsOf(app: LinuxApp, actionId: String?, files: List<String>): List<List<String>> {
        val action = actionId?.let { id -> app.actions.firstOrNull { it.id == id } ?: return emptyList() }
        val template = action?.execArgs ?: app.execArgs
        val argv = action?.argv ?: app.argv
        if (template.isEmpty()) return listOf(argv).filter { it.isNotEmpty() }
        return expand(template, Fill(files, app.icon, app.name, app.file)).filter { it.isNotEmpty() }
    }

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
