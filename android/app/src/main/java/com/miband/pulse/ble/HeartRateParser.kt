package com.miband.pulse.ble

import com.miband.pulse.model.HeartRateSample
import java.util.UUID
import kotlin.math.roundToInt

/**
 * Standard Bluetooth SIG GATT Heart Rate Service & Characteristic UUIDs.
 */
object BleHeartRateUuids {
    val HEART_RATE_SERVICE: UUID = UUID.fromString("0000180d-0000-1000-8000-00805f9b34fb")
    val HEART_RATE_MEASUREMENT: UUID = UUID.fromString("00002a37-0000-1000-8000-00805f9b34fb")
    val CLIENT_CHARACTERISTIC_CONFIG: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
}

/**
 * Decodes Bluetooth SIG Heart Rate Measurement (0x2A37) notification payloads.
 */
object HeartRateParser {
    fun parse(data: ByteArray, timestampMs: Long = System.currentTimeMillis()): HeartRateSample? {
        if (data.size < 2) return null

        val flags = data[0].toInt() and 0xFF
        val isUint16 = (flags and 0x01) != 0
        val contactBits = (flags shr 1) and 0x03
        val sensorContactSupported = contactBits == 0b10 || contactBits == 0b11
        val sensorContactDetected = if (sensorContactSupported) contactBits == 0b11 else null
        val hasEnergyExpended = (flags and 0x08) != 0
        val hasRrInterval = (flags and 0x10) != 0

        var index = 1
        val bpm = if (isUint16) {
            if (data.size < 3) return null
            val lo = data[1].toInt() and 0xFF
            val hi = data[2].toInt() and 0xFF
            index = 3
            (hi shl 8) or lo
        } else {
            index = 2
            data[1].toInt() and 0xFF
        }

        var energyExpended: Int? = null
        if (hasEnergyExpended && data.size >= index + 2) {
            val lo = data[index].toInt() and 0xFF
            val hi = data[index + 1].toInt() and 0xFF
            energyExpended = (hi shl 8) or lo
            index += 2
        }

        val rrIntervalsMs = mutableListOf<Int>()
        if (hasRrInterval) {
            while (data.size >= index + 2) {
                val lo = data[index].toInt() and 0xFF
                val hi = data[index + 1].toInt() and 0xFF
                val raw = (hi shl 8) or lo
                if (raw > 0) {
                    // Bluetooth spec defines RR-interval resolution in 1/1024 seconds.
                    rrIntervalsMs.add(((raw * 1000.0) / 1024.0).roundToInt())
                }
                index += 2
            }
        }

        return HeartRateSample(
            bpm = bpm,
            sensorContactSupported = sensorContactSupported,
            sensorContactDetected = sensorContactDetected,
            energyExpendedKj = energyExpended,
            rrIntervalsMs = rrIntervalsMs,
            timestampMs = timestampMs
        )
    }
}
