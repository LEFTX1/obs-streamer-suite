package com.miband.pulse.server

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.EOFException
import java.nio.charset.StandardCharsets

class WebSocketFrameCodecTest {

    @Test
    fun `computeAcceptKey matches RFC 6455 test vector`() {
        // RFC 6455 Section 1.3 & 4.2.2 canonical example
        val accept = WebSocketFrameCodec.computeAcceptKey("dGhlIHNhbXBsZSBub25jZQ==")
        assertEquals("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", accept)

        // Trims surrounding whitespace
        val trimmed = WebSocketFrameCodec.computeAcceptKey("  dGhlIHNhbXBsZSBub25jZQ==  ")
        assertEquals("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", trimmed)
    }

    @Test
    fun `encodeServerFrame encodes small medium and large unmasked frames`() {
        // Small (<= 125)
        val smallText = "{\"bpm\":78}"
        val smallFrame = WebSocketFrameCodec.encodeText(smallText)
        assertEquals(0x81, smallFrame[0].toInt() and 0xFF)
        assertEquals(smallText.toByteArray(StandardCharsets.UTF_8).size, smallFrame[1].toInt() and 0xFF)
        val decodedSmall = WebSocketFrameCodec.readFrame(ByteArrayInputStream(smallFrame))
        assertTrue(decodedSmall.fin)
        assertEquals(WebSocketFrameCodec.OPCODE_TEXT, decodedSmall.opcode)
        assertEquals(smallText, decodedSmall.text())

        // Medium (126..65535)
        val mediumBytes = ByteArray(300) { (it % 97).toByte() }
        val mediumFrame = WebSocketFrameCodec.encodeServerFrame(WebSocketFrameCodec.OPCODE_BINARY, mediumBytes)
        assertEquals(0x82, mediumFrame[0].toInt() and 0xFF)
        assertEquals(126, mediumFrame[1].toInt() and 0xFF)
        assertEquals(0x01, mediumFrame[2].toInt() and 0xFF)
        assertEquals(0x2C, mediumFrame[3].toInt() and 0xFF)
        assertEquals(4 + 300, mediumFrame.size)
        val decodedMedium = WebSocketFrameCodec.readFrame(ByteArrayInputStream(mediumFrame))
        assertEquals(WebSocketFrameCodec.OPCODE_BINARY, decodedMedium.opcode)
        assertArrayEquals(mediumBytes, decodedMedium.payload)

        // Large (> 65535)
        val largeBytes = ByteArray(70_000) { (it % 127).toByte() }
        val largeFrame = WebSocketFrameCodec.encodeServerFrame(WebSocketFrameCodec.OPCODE_BINARY, largeBytes)
        assertEquals(0x82, largeFrame[0].toInt() and 0xFF)
        assertEquals(127, largeFrame[1].toInt() and 0xFF)
        assertEquals(10 + 70_000, largeFrame.size)
        val decodedLarge = WebSocketFrameCodec.readFrame(ByteArrayInputStream(largeFrame))
        assertArrayEquals(largeBytes, decodedLarge.payload)
    }

    @Test
    fun `readFrame decodes masked client frames across length encodings`() {
        val mask = byteArrayOf(0x37, 0xFA.toByte(), 0x21, 0x3D)

        // Short masked text frame
        val shortPayload = "Hello OBS!".toByteArray(StandardCharsets.UTF_8)
        val shortMasked = buildMaskedClientFrame(WebSocketFrameCodec.OPCODE_TEXT, shortPayload, mask)
        val shortFrame = WebSocketFrameCodec.readFrame(ByteArrayInputStream(shortMasked))
        assertTrue(shortFrame.fin)
        assertEquals(WebSocketFrameCodec.OPCODE_TEXT, shortFrame.opcode)
        assertEquals("Hello OBS!", shortFrame.text())

        // 16-bit extended masked frame (300 bytes)
        val medPayload = "A".repeat(300).toByteArray(StandardCharsets.UTF_8)
        val medMasked = buildMaskedClientFrame(WebSocketFrameCodec.OPCODE_TEXT, medPayload, mask)
        val medFrame = WebSocketFrameCodec.readFrame(ByteArrayInputStream(medMasked))
        assertEquals(300, medFrame.payload.size)
        assertEquals("A".repeat(300), medFrame.text())

        // 64-bit extended masked frame (66_000 bytes)
        val largePayload = ByteArray(66_000) { (it and 0x7F).toByte() }
        val largeMasked = buildMaskedClientFrame(WebSocketFrameCodec.OPCODE_BINARY, largePayload, mask)
        val largeFrame = WebSocketFrameCodec.readFrame(ByteArrayInputStream(largeMasked))
        assertArrayEquals(largePayload, largeFrame.payload)
    }

    @Test
    fun `control frames encode and decode properly`() {
        val pingBytes = WebSocketFrameCodec.encodePing("hb".toByteArray(StandardCharsets.UTF_8))
        val pingFrame = WebSocketFrameCodec.readFrame(ByteArrayInputStream(pingBytes))
        assertEquals(WebSocketFrameCodec.OPCODE_PING, pingFrame.opcode)
        assertEquals("hb", pingFrame.text())

        val pongBytes = WebSocketFrameCodec.encodePong("hb".toByteArray(StandardCharsets.UTF_8))
        val pongFrame = WebSocketFrameCodec.readFrame(ByteArrayInputStream(pongBytes))
        assertEquals(WebSocketFrameCodec.OPCODE_PONG, pongFrame.opcode)
        assertEquals("hb", pongFrame.text())

        val closeBytes = WebSocketFrameCodec.encodeClose()
        val closeFrame = WebSocketFrameCodec.readFrame(ByteArrayInputStream(closeBytes))
        assertEquals(WebSocketFrameCodec.OPCODE_CLOSE, closeFrame.opcode)
        assertEquals(0, closeFrame.payload.size)
    }

    @Test
    fun `encodeClientFrame produces masked frame decoded accurately by readFrame`() {
        val text = "{\"type\":\"snapshot\",\"bpm\":96}"
        val encoded = WebSocketFrameCodec.encodeClientText(text)
        // Client frame must have MASK bit set on byte[1]
        assertTrue((encoded[1].toInt() and 0x80) != 0)
        val decoded = WebSocketFrameCodec.readFrame(ByteArrayInputStream(encoded))
        assertTrue(decoded.fin)
        assertEquals(WebSocketFrameCodec.OPCODE_TEXT, decoded.opcode)
        assertEquals(text, decoded.text())

        val med = ByteArray(260) { (it % 41).toByte() }
        val encodedMed = WebSocketFrameCodec.encodeClientFrame(WebSocketFrameCodec.OPCODE_BINARY, med)
        assertTrue((encodedMed[1].toInt() and 0x80) != 0)
        assertEquals(126, encodedMed[1].toInt() and 0x7F)
        val decodedMed = WebSocketFrameCodec.readFrame(ByteArrayInputStream(encodedMed))
        assertArrayEquals(med, decodedMed.payload)
    }

    @Test(expected = EOFException::class)
    fun `readFrame throws EOFException on truncated stream`() {
        WebSocketFrameCodec.readFrame(ByteArrayInputStream(byteArrayOf(0x81.toByte())))
    }

    @Test(expected = IllegalArgumentException::class)
    fun `readFrame rejects payload exceeding maxPayloadBytes`() {
        val frame = WebSocketFrameCodec.encodeText("0123456789")
        WebSocketFrameCodec.readFrame(ByteArrayInputStream(frame), maxPayloadBytes = 4)
    }

    private fun buildMaskedClientFrame(opcode: Int, payload: ByteArray, mask: ByteArray): ByteArray {
        val out = ByteArrayOutputStream()
        out.write(0x80 or (opcode and 0x0F))
        val len = payload.size
        when {
            len <= 125 -> out.write(0x80 or len)
            len <= 65535 -> {
                out.write(0x80 or 126)
                out.write((len ushr 8) and 0xFF)
                out.write(len and 0xFF)
            }
            else -> {
                out.write(0x80 or 127)
                val longLen = len.toLong()
                for (i in 0 until 8) {
                    out.write(((longLen ushr ((7 - i) * 8)) and 0xFF).toInt())
                }
            }
        }
        out.write(mask)
        for (i in payload.indices) {
            out.write((payload[i].toInt() xor mask[i % 4].toInt()) and 0xFF)
        }
        return out.toByteArray()
    }
}
