package com.miband.pulse.model

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class PulseHistoryStoreTest {

    @Test
    fun `persists samples across restart downsamples preserving peaks and extracts timeline events`() {
        val tempFile = File.createTempFile("pulse_history_test_", ".csv")
        tempFile.delete()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val t0 = 1_796_160_000_000L

        val store1 = PulseHistoryStore(storageFile = tempFile, maxRetainedPoints = 500, scope = scope)
        // Calm phase -> Mid -> Overdrive spike 162 -> Calm return -> Latest calm sample
        store1.append(t0 + 0L, 74)
        store1.append(t0 + 5_000L, 78)
        store1.append(t0 + 12_000L, 116)
        store1.append(t0 + 22_000L, 154)
        store1.append(t0 + 24_000L, 162)
        store1.append(t0 + 36_000L, 84)
        store1.append(t0 + 38_000L, 86)
        store1.flush()

        // Reload fresh instance from same file
        val store2 = PulseHistoryStore(storageFile = tempFile, maxRetainedPoints = 500, scope = scope)
        val reloaded = store2.snapshotPoints()
        assertEquals(7, reloaded.size)
        assertEquals(74, reloaded.first().bpm)
        assertEquals(162, reloaded[4].bpm)
        assertEquals(86, reloaded.last().bpm)

        val summary = PulseHistoryStore.summarize(reloaded)
        assertEquals(74, summary.minBpm)
        assertEquals(162, summary.maxBpm)
        assertEquals(t0 + 24_000L, summary.maxTs)
        assertEquals(7, summary.count)

        val events = PulseHistoryStore.extractTimelineEvents(reloaded)
        assertTrue(events.any { it.kind == "START" && it.bpm == 74 })
        assertTrue(events.any { it.kind == "PEAK" && it.bpm == 162 })
        assertTrue(events.any { it.kind == "TIER_MID" && it.bpm == 116 })
        assertTrue(events.any { it.kind == "TIER_HIGH" && it.bpm == 154 })
        assertTrue(events.any { it.kind == "TIER_LOW" && it.bpm == 84 })
        assertTrue(events.any { it.kind == "LATEST" && it.bpm == 86 })

        val json = store2.toApiJson(rangeKey = "all", nowMs = t0 + 40_000L)
        val parsed = PulseJson.parseObject(json)!!
        assertTrue(parsed.bool("ok", false))
        assertEquals(7L, parsed.num("totalCount", -1L))
        assertEquals(7L, parsed.obj("summary")?.num("count", -1L))
        assertEquals(162L, parsed.obj("summary")?.num("maxBpm", -1L))

        // Hysteresis prevents 98 <-> 101 boundary oscillation spam & detects >30s RESUME gap
        val noisy = listOf(
            HeartRateHistoryPoint(t0, 96),
            HeartRateHistoryPoint(t0 + 10_000L, 101),
            HeartRateHistoryPoint(t0 + 20_000L, 98),
            HeartRateHistoryPoint(t0 + 30_000L, 101),
            HeartRateHistoryPoint(t0 + 75_000L, 118)
        )
        val noisyEvents = PulseHistoryStore.extractTimelineEvents(noisy)
        assertTrue("Single-frame 98..101 wobble should not spam transitions", noisyEvents.none { it.kind == "TIER_MID" })
        assertTrue("Gap > 30s should emit RESUME", noisyEvents.any { it.kind == "RESUME" })

        // Peak-preserving downsampling
        val many = (0 until 1000).map { idx ->
            val bpm = if (idx == 543) 188 else 75 + (idx % 12)
            HeartRateHistoryPoint(t0 + idx * 1000L, bpm)
        }
        val compact = PulseHistoryStore.downsampleMinMax(many, maxOutputPoints = 120)
        assertTrue(compact.size <= 122)
        assertTrue("Downsampling must retain global spike 188", compact.any { it.bpm == 188 })

        store2.clear()
        assertEquals(0, store2.snapshotPoints().size)
        assertTrue(!tempFile.exists())
    }
}
