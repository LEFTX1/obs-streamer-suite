package com.miband.pulse.server

import java.io.EOFException
import java.io.InputStream
import java.nio.charset.StandardCharsets
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.Base64

/**
 * Minimal RFC 6455 WebSocket handshake and framing codec with zero third-party dependencies.
 */
object WebSocketFrameCodec {
    private const val WS_MAGIC_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
    private val maskRng = SecureRandom()

    const val OPCODE_CONTINUATION = 0x0
    const val OPCODE_TEXT = 0x1
    const val OPCODE_BINARY = 0x2
    const val OPCODE_CLOSE = 0x8
    const val OPCODE_PING = 0x9
    const val OPCODE_PONG = 0xA

    data class Frame(
        val fin: Boolean,
        val opcode: Int,
        val payload: ByteArray
    ) {
        fun text(): String = String(payload, StandardCharsets.UTF_8)
    }

    fun computeAcceptKey(secWebSocketKey: String): String {
        val digest = MessageDigest.getInstance("SHA-1")
            .digest((secWebSocketKey.trim() + WS_MAGIC_GUID).toByteArray(StandardCharsets.US_ASCII))
        return Base64.getEncoder().encodeToString(digest)
    }

    fun encodeServerFrame(opcode: Int, payload: ByteArray): ByteArray {
        val len = payload.size
        val headerSize = when {
            len <= 125 -> 2
            len <= 65535 -> 4
            else -> 10
        }
        val out = ByteArray(headerSize + len)
        out[0] = (0x80 or (opcode and 0x0F)).toByte()
        when {
            len <= 125 -> {
                out[1] = len.toByte()
            }
            len <= 65535 -> {
                out[1] = 126.toByte()
                out[2] = ((len ushr 8) and 0xFF).toByte()
                out[3] = (len and 0xFF).toByte()
            }
            else -> {
                out[1] = 127.toByte()
                val longLen = len.toLong()
                for (i in 0 until 8) {
                    out[2 + i] = ((longLen ushr ((7 - i) * 8)) and 0xFF).toByte()
                }
            }
        }
        System.arraycopy(payload, 0, out, headerSize, len)
        return out
    }

    fun encodeText(text: String): ByteArray =
        encodeServerFrame(OPCODE_TEXT, text.toByteArray(StandardCharsets.UTF_8))

    fun encodePing(payload: ByteArray = ByteArray(0)): ByteArray =
        encodeServerFrame(OPCODE_PING, payload)

    fun encodePong(payload: ByteArray = ByteArray(0)): ByteArray =
        encodeServerFrame(OPCODE_PONG, payload)

    fun encodeClose(): ByteArray =
        encodeServerFrame(OPCODE_CLOSE, ByteArray(0))

    /**
     * Encodes a masked RFC 6455 client frame for outbound WebSocket connections (e.g. Phone -> PC relay).
     */
    fun encodeClientFrame(opcode: Int, payload: ByteArray, maskKey: ByteArray? = null): ByteArray {
        val len = payload.size
        val headerSize = when {
            len <= 125 -> 2
            len <= 65535 -> 4
            else -> 10
        }
        val mask = maskKey?.takeIf { it.size == 4 } ?: ByteArray(4).also { maskRng.nextBytes(it) }
        val out = ByteArray(headerSize + 4 + len)
        out[0] = (0x80 or (opcode and 0x0F)).toByte()
        when {
            len <= 125 -> {
                out[1] = (0x80 or len).toByte()
            }
            len <= 65535 -> {
                out[1] = (0x80 or 126).toByte()
                out[2] = ((len ushr 8) and 0xFF).toByte()
                out[3] = (len and 0xFF).toByte()
            }
            else -> {
                out[1] = (0x80 or 127).toByte()
                val longLen = len.toLong()
                for (i in 0 until 8) {
                    out[2 + i] = ((longLen ushr ((7 - i) * 8)) and 0xFF).toByte()
                }
            }
        }
        System.arraycopy(mask, 0, out, headerSize, 4)
        val payloadOffset = headerSize + 4
        for (i in payload.indices) {
            out[payloadOffset + i] = (payload[i].toInt() xor mask[i % 4].toInt()).toByte()
        }
        return out
    }

    fun encodeClientText(text: String): ByteArray =
        encodeClientFrame(OPCODE_TEXT, text.toByteArray(StandardCharsets.UTF_8))

    fun encodeClientPong(payload: ByteArray = ByteArray(0)): ByteArray =
        encodeClientFrame(OPCODE_PONG, payload)

    fun encodeClientClose(): ByteArray =
        encodeClientFrame(OPCODE_CLOSE, ByteArray(0))

    fun readFrame(input: InputStream, maxPayloadBytes: Int = 1024 * 1024): Frame {
        val b0 = readUnsignedByte(input)
        val b1 = readUnsignedByte(input)
        val fin = (b0 and 0x80) != 0
        val opcode = b0 and 0x0F
        val masked = (b1 and 0x80) != 0
        var length = (b1 and 0x7F).toLong()

        if (length == 126L) {
            val hi = readUnsignedByte(input)
            val lo = readUnsignedByte(input)
            length = ((hi shl 8) or lo).toLong()
        } else if (length == 127L) {
            var acc = 0L
            repeat(8) {
                acc = (acc shl 8) or readUnsignedByte(input).toLong()
            }
            length = acc
        }

        if (length < 0 || length > maxPayloadBytes) {
            throw IllegalArgumentException("WebSocket payload too large: $length")
        }

        val maskKey = if (masked) readExactly(input, 4) else null
        val payload = readExactly(input, length.toInt())
        if (maskKey != null) {
            for (i in payload.indices) {
                payload[i] = (payload[i].toInt() xor maskKey[i % 4].toInt()).toByte()
            }
        }
        return Frame(fin = fin, opcode = opcode, payload = payload)
    }

    private fun readUnsignedByte(input: InputStream): Int {
        val b = input.read()
        if (b == -1) throw EOFException("Unexpected end of WebSocket stream")
        return b and 0xFF
    }

    private fun readExactly(input: InputStream, len: Int): ByteArray {
        val buf = ByteArray(len)
        var offset = 0
        while (offset < len) {
            val read = input.read(buf, offset, len - offset)
            if (read == -1) throw EOFException("Unexpected EOF reading $len bytes")
            offset += read
        }
        return buf
    }
}
