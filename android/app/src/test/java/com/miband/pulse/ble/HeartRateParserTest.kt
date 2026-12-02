package com.miband.pulse.ble

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class HeartRateParserTest {

    @Test
    fun `returns null for empty or truncated payloads`() {
        assertNull(HeartRateParser.parse(byteArrayOf()))
        assertNull(HeartRateParser.parse(byteArrayOf(0x00)))
        // uint16 flag set (bit 0 = 1), requires at least 3 bytes
        assertNull(HeartRateParser.parse(byteArrayOf(0x01, 0x50)))
    }

    @Test
    fun `parses uint8 heart rate including values above 127`() {
        val sample = HeartRateParser.parse(
            data = byteArrayOf(0x00, 72.toByte()),
            timestampMs = 1_700_000_000_000L
        )
        assertNotNull(sample)
        assertEquals(72, sample!!.bpm)
        assertFalse(sample.sensorContactSupported)
        assertNull(sample.sensorContactDetected)
        assertNull(sample.energyExpendedKj)
        assertTrue(sample.rrIntervalsMs.isEmpty())
        assertEquals(1_700_000_000_000L, sample.timestampMs)

        // Signed byte wrap check (200 = 0xC8 = -56 as signed Byte)
        val highSample = HeartRateParser.parse(byteArrayOf(0x00, 0xC8.toByte()))
        assertNotNull(highSample)
        assertEquals(200, highSample!!.bpm)
    }

    @Test
    fun `parses uint16 little-endian heart rate`() {
        // flags = 0x01 (uint16), bpm = 0x012C = 300 LE -> [0x2C, 0x01]
        val sample = HeartRateParser.parse(byteArrayOf(0x01, 0x2C, 0x01))
        assertNotNull(sample)
        assertEquals(300, sample!!.bpm)
    }

    @Test
    fun `decodes sensor contact bits accurately`() {
        // bits 1..2 = 0b00 -> not supported
        val s0 = HeartRateParser.parse(byteArrayOf(0x00, 68))!!
        assertFalse(s0.sensorContactSupported)
        assertNull(s0.sensorContactDetected)

        // bits 1..2 = 0b01 (0x02) -> not supported per Bluetooth SIG spec
        val s1 = HeartRateParser.parse(byteArrayOf(0x02, 68))!!
        assertFalse(s1.sensorContactSupported)
        assertNull(s1.sensorContactDetected)

        // bits 1..2 = 0b10 (0x04) -> supported, no skin contact
        val s2 = HeartRateParser.parse(byteArrayOf(0x04, 0))!!
        assertTrue(s2.sensorContactSupported)
        assertEquals(false, s2.sensorContactDetected)

        // bits 1..2 = 0b11 (0x06) -> supported, skin contact detected
        val s3 = HeartRateParser.parse(byteArrayOf(0x06, 75))!!
        assertTrue(s3.sensorContactSupported)
        assertEquals(true, s3.sensorContactDetected)
    }

    @Test
    fun `parses energy expended and ignores truncated energy bytes`() {
        // flags = 0x08 (uint8 + energy), bpm = 85, energy = 1000 kJ (0x03E8 LE -> [0xE8, 0x03])
        val sample = HeartRateParser.parse(byteArrayOf(0x08, 85, 0xE8.toByte(), 0x03))!!
        assertEquals(85, sample.bpm)
        assertEquals(1000, sample.energyExpendedKj)
        assertTrue(sample.rrIntervalsMs.isEmpty())

        // Truncated energy field (only 1 byte available instead of 2) -> energyExpendedKj is null
        val truncated = HeartRateParser.parse(byteArrayOf(0x08, 85, 0xE8.toByte()))!!
        assertEquals(85, truncated.bpm)
        assertNull(truncated.energyExpendedKj)
    }

    @Test
    fun `parses rr intervals in 1_1024s units with energy and uint16 combinations`() {
        // flags = 0x1E = uint8 (0) | contact supported+detected (0x06) | energy (0x08) | rr (0x10)
        // bpm = 75 (0x4B)
        // energy = 250 kJ (0x00FA -> [0xFA, 0x00])
        // rr1 = 1024 (1000 ms, [0x00, 0x04]), rr2 = 512 (500 ms, [0x00, 0x02]), rr3 = 0 (skipped)
        val payload = byteArrayOf(
            0x1E,
            0x4B,
            0xFA.toByte(), 0x00,
            0x00, 0x04,
            0x00, 0x02,
            0x00, 0x00
        )
        val sample = HeartRateParser.parse(payload)!!
        assertEquals(75, sample.bpm)
        assertTrue(sample.sensorContactSupported)
        assertEquals(true, sample.sensorContactDetected)
        assertEquals(250, sample.energyExpendedKj)
        assertEquals(listOf(1000, 500), sample.rrIntervalsMs)

        // flags = 0x19 = uint16 (0x01) | energy (0x08) | rr (0x10)
        // bpm = 260 ([0x04, 0x01]), energy = 16 ([0x10, 0x00]), rr = 768 (750 ms, [0x00, 0x03])
        val u16Payload = byteArrayOf(
            0x19,
            0x04, 0x01,
            0x10, 0x00,
            0x00, 0x03
        )
        val u16Sample = HeartRateParser.parse(u16Payload)!!
        assertEquals(260, u16Sample.bpm)
        assertEquals(16, u16Sample.energyExpendedKj)
        assertEquals(listOf(750), u16Sample.rrIntervalsMs)
    }
}
