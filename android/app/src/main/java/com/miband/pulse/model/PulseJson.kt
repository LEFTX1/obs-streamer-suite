package com.miband.pulse.model

/**
 * Tiny zero-dependency RFC 8259 JSON parser so both Android devices and JVM unit tests
 * parse JSON identically without Android SDK stub issues.
 */
internal object PulseJson {

    fun parseObject(input: String): Map<String, Any?>? {
        val parser = Parser(input)
        parser.skipWs()
        val value = parser.readValue()
        return value as? Map<String, Any?>
    }

    private class Parser(private val s: String) {
        private var pos = 0

        fun skipWs() {
            while (pos < s.length && s[pos].isWhitespace()) pos++
        }

        fun readValue(): Any? {
            skipWs()
            if (pos >= s.length) return null
            return when (val ch = s[pos]) {
                '{' -> readObject()
                '[' -> readArray()
                '"' -> readString()
                't' -> readLiteral("true", true)
                'f' -> readLiteral("false", false)
                'n' -> readLiteral("null", null)
                '-', in '0'..'9' -> readNumber()
                else -> error("Unexpected char '$ch' at $pos")
            }
        }

        private fun readObject(): Map<String, Any?> {
            pos++ // '{'
            skipWs()
            val map = LinkedHashMap<String, Any?>()
            if (pos < s.length && s[pos] == '}') {
                pos++
                return map
            }
            while (pos < s.length) {
                skipWs()
                val key = readString()
                skipWs()
                if (pos >= s.length || s[pos] != ':') error("Expected ':' at $pos")
                pos++
                val value = readValue()
                map[key] = value
                skipWs()
                if (pos < s.length && s[pos] == ',') {
                    pos++
                    continue
                }
                if (pos < s.length && s[pos] == '}') {
                    pos++
                    return map
                }
                error("Expected ',' or '}' at $pos")
            }
            error("Unterminated JSON object")
        }

        private fun readArray(): List<Any?> {
            pos++ // '['
            skipWs()
            val list = ArrayList<Any?>()
            if (pos < s.length && s[pos] == ']') {
                pos++
                return list
            }
            while (pos < s.length) {
                list.add(readValue())
                skipWs()
                if (pos < s.length && s[pos] == ',') {
                    pos++
                    continue
                }
                if (pos < s.length && s[pos] == ']') {
                    pos++
                    return list
                }
                error("Expected ',' or ']' at $pos")
            }
            error("Unterminated JSON array")
        }

        private fun readString(): String {
            if (pos >= s.length || s[pos] != '"') error("Expected '\"' at $pos")
            pos++
            val sb = StringBuilder()
            while (pos < s.length) {
                val ch = s[pos++]
                when (ch) {
                    '"' -> return sb.toString()
                    '\\' -> {
                        if (pos >= s.length) error("Unterminated escape")
                        when (val esc = s[pos++]) {
                            '"' -> sb.append('"')
                            '\\' -> sb.append('\\')
                            '/' -> sb.append('/')
                            'b' -> sb.append('\b')
                            'f' -> sb.append('\u000C')
                            'n' -> sb.append('\n')
                            'r' -> sb.append('\r')
                            't' -> sb.append('\t')
                            'u' -> {
                                if (pos + 4 > s.length) error("Invalid unicode escape")
                                val code = s.substring(pos, pos + 4).toInt(16)
                                sb.append(code.toChar())
                                pos += 4
                            }
                            else -> sb.append(esc)
                        }
                    }
                    else -> sb.append(ch)
                }
            }
            error("Unterminated JSON string")
        }

        private fun readLiteral(expected: String, value: Any?): Any? {
            if (!s.startsWith(expected, pos)) error("Invalid literal at $pos")
            pos += expected.length
            return value
        }

        private fun readNumber(): Number {
            val start = pos
            if (s[pos] == '-') pos++
            while (pos < s.length && s[pos].isDigit()) pos++
            var isFloat = false
            if (pos < s.length && s[pos] == '.') {
                isFloat = true
                pos++
                while (pos < s.length && s[pos].isDigit()) pos++
            }
            if (pos < s.length && (s[pos] == 'e' || s[pos] == 'E')) {
                isFloat = true
                pos++
                if (pos < s.length && (s[pos] == '+' || s[pos] == '-')) pos++
                while (pos < s.length && s[pos].isDigit()) pos++
            }
            val raw = s.substring(start, pos)
            return if (isFloat) raw.toDouble() else raw.toLong()
        }
    }
}

internal fun Map<String, Any?>.str(key: String, default: String = ""): String =
    (this[key] as? String) ?: default

internal fun Map<String, Any?>.bool(key: String, default: Boolean = false): Boolean =
    (this[key] as? Boolean) ?: default

internal fun Map<String, Any?>.num(key: String, default: Long = 0L): Long =
    (this[key] as? Number)?.toLong() ?: default

internal fun Map<String, Any?>.intVal(key: String, default: Int = 0): Int =
    (this[key] as? Number)?.toInt() ?: default

internal fun Map<String, Any?>.obj(key: String): Map<String, Any?>? =
    @Suppress("UNCHECKED_CAST") (this[key] as? Map<String, Any?>)

internal fun Map<String, Any?>.arr(key: String): List<Any?>? =
    @Suppress("UNCHECKED_CAST") (this[key] as? List<Any?>)
