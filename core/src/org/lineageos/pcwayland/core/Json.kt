package org.lineageos.pcwayland.core

/**
 * The JSON of pc-containerd's protocol: objects become Map<String, Any?>, arrays List<Any?>, integers
 * Long, other numbers Double.
 */
object Json {
    fun parse(text: String): Any? {
        val reader = Reader(text)
        val value = reader.value()
        reader.skipSpaces()
        require(reader.isAtEnd()) { "text after the value" }
        return value
    }

    fun parseOrNull(text: String): Any? = runCatching { parse(text) }.getOrNull()

    fun write(value: Any?): String = StringBuilder().also { append(it, value) }.toString()

    private fun append(out: StringBuilder, value: Any?) {
        when (value) {
            null -> out.append("null")
            is String -> appendString(out, value)
            is Boolean, is Int, is Long -> out.append(value.toString())
            is Number -> out.append(value.toDouble().toString())
            is Map<*, *> -> appendEntries(out, value.entries, '{', '}') { e ->
                appendString(out, e.key.toString())
                out.append(':')
                append(out, e.value)
            }
            is Iterable<*> -> appendEntries(out, value, '[', ']') { append(out, it) }
            else -> appendString(out, value.toString())
        }
    }

    private fun <T> appendEntries(out: StringBuilder, items: Iterable<T>, open: Char, close: Char, item: (T) -> Unit) {
        out.append(open)
        items.forEachIndexed { i, it ->
            if (i > 0) out.append(',')
            item(it)
        }
        out.append(close)
    }

    private val ESCAPES = mapOf('"' to "\\\"", '\\' to "\\\\", '\n' to "\\n", '\r' to "\\r", '\t' to "\\t")

    private fun appendString(out: StringBuilder, text: String) {
        out.append('"')
        for (c in text) {
            val escape = ESCAPES[c]
            when {
                escape != null -> out.append(escape)
                c < ' ' -> out.append("\\u%04x".format(c.code))
                else -> out.append(c)
            }
        }
        out.append('"')
    }

    private class Reader(private val text: String) {
        private var at = 0

        fun isAtEnd() = at >= text.length

        fun skipSpaces() {
            while (at < text.length && text[at].isWhitespace()) at++
        }

        fun value(): Any? {
            skipSpaces()
            require(at < text.length) { "missing value" }
            return when (text[at]) {
                '{' -> obj()
                '[' -> array()
                '"' -> string()
                't' -> word("true", true)
                'f' -> word("false", false)
                'n' -> word("null", null)
                else -> number()
            }
        }

        private fun word(word: String, value: Any?): Any? {
            require(text.startsWith(word, at)) { "bad literal" }
            at += word.length
            return value
        }

        private fun expect(c: Char) {
            skipSpaces()
            require(at < text.length && text[at] == c) { "expected $c" }
            at++
        }

        private fun peekIs(c: Char): Boolean {
            skipSpaces()
            return at < text.length && text[at] == c
        }

        private fun obj(): Map<String, Any?> {
            expect('{')
            val out = LinkedHashMap<String, Any?>()
            if (peekIs('}')) return out.also { at++ }
            do {
                skipSpaces()
                val key = string()
                expect(':')
                out[key] = value()
            } while (peekIs(',').also { if (it) at++ })
            expect('}')
            return out
        }

        private fun array(): List<Any?> {
            expect('[')
            val out = ArrayList<Any?>()
            if (peekIs(']')) return out.also { at++ }
            do {
                out.add(value())
            } while (peekIs(',').also { if (it) at++ })
            expect(']')
            return out
        }

        private fun string(): String {
            expect('"')
            val out = StringBuilder()
            while (true) {
                require(at < text.length) { "unterminated string" }
                val c = text[at++]
                if (c == '"') return out.toString()
                if (c != '\\') {
                    out.append(c)
                    continue
                }
                require(at < text.length) { "unterminated escape" }
                val e = text[at++]
                if (e == 'u') {
                    out.append(text.substring(at, at + 4).toInt(16).toChar())
                    at += 4
                    continue
                }
                out.append(UNESCAPES[e] ?: throw IllegalArgumentException("bad escape"))
            }
        }

        private fun number(): Any {
            val start = at
            while (at < text.length && text[at] in "+-0123456789.eE") at++
            val literal = text.substring(start, at)
            require(literal.isNotEmpty()) { "unexpected character" }
            return literal.toLongOrNull() ?: literal.toDouble()
        }

        companion object {
            val UNESCAPES = mapOf('"' to '"', '\\' to '\\', '/' to '/', 'b' to '\b', 'f' to '\u000c', 'n' to '\n', 'r' to '\r', 't' to '\t')
        }
    }
}
