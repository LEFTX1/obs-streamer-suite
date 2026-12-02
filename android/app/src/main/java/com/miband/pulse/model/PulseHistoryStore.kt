package com.miband.pulse.model

import android.content.Context
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import java.io.File
import java.nio.charset.StandardCharsets

/**
 * Local file-backed persistent store for timestamped heart-rate samples (`ts,bpm` JSONL/CSV lines).
 * Survives disconnects and App restarts, with batched asynchronous flushing and min-max peak
 * preserving downsampling for curve rendering and `/api/history` queries.
 */
class PulseHistoryStore(
    private val storageFile: File,
    private val maxRetainedPoints: Int = DEFAULT_MAX_RETAINED_POINTS,
    private val scope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
) {
    companion object {
        const val DEFAULT_MAX_RETAINED_POINTS = 25_000
        private const val FLUSH_BATCH_SIZE = 12
        private const val FLUSH_INTERVAL_MS = 3_000L
        private const val COMPACTION_HYSTERESIS = 2_000

        fun defaultFile(context: Context): File = File(context.filesDir, "pulse_history_v1.csv")

        fun parseRangeMs(rangeKey: String): Long? = when (rangeKey.trim().lowercase()) {
            "10m" -> 10 * 60_000L
            "30m" -> 30 * 60_000L
            "1h" -> 60 * 60_000L
            "6h" -> 6 * 60 * 60_000L
            else -> null
        }

        private fun lowerBoundTs(all: List<HeartRateHistoryPoint>, targetTs: Long): Int {
            var lo = 0
            var hi = all.size
            while (lo < hi) {
                val mid = (lo + hi) ushr 1
                if (all[mid].ts < targetTs) lo = mid + 1 else hi = mid
            }
            return lo
        }

        private fun upperBoundTs(all: List<HeartRateHistoryPoint>, targetTs: Long): Int {
            var lo = 0
            var hi = all.size
            while (lo < hi) {
                val mid = (lo + hi) ushr 1
                if (all[mid].ts <= targetTs) lo = mid + 1 else hi = mid
            }
            return lo
        }

        fun filterByRange(
            all: List<HeartRateHistoryPoint>,
            rangeKey: String,
            nowMs: Long = System.currentTimeMillis()
        ): List<HeartRateHistoryPoint> {
            val windowMs = parseRangeMs(rangeKey) ?: return all
            if (all.isEmpty()) return all
            val cutoff = nowMs - windowMs
            val start = lowerBoundTs(all, cutoff)
            val end = upperBoundTs(all, nowMs)
            return if (start >= end) emptyList() else all.subList(start, end)
        }

        private fun crossesWithHysteresis(bpm: Int, curTier: HeartRateTier, targetTier: HeartRateTier): Boolean = when {
            curTier == targetTier -> false
            curTier == HeartRateTier.LOW && targetTier == HeartRateTier.MID -> bpm >= HeartRateTier.MID_THRESHOLD_BPM + 2
            curTier == HeartRateTier.MID && targetTier == HeartRateTier.LOW -> bpm <= HeartRateTier.MID_THRESHOLD_BPM - 3
            targetTier == HeartRateTier.HIGH -> bpm >= HeartRateTier.HIGH_THRESHOLD_BPM + 1
            curTier == HeartRateTier.HIGH -> bpm <= HeartRateTier.HIGH_THRESHOLD_BPM - 3
            else -> true
        }

        /**
         * Downsamples dense telemetry to at most [maxOutputPoints] while retaining each bucket's
         * local minimum and maximum in chronological order so spikes are never flattened away.
         */
        fun downsampleMinMax(
            points: List<HeartRateHistoryPoint>,
            maxOutputPoints: Int = 360
        ): List<HeartRateHistoryPoint> {
            if (points.size <= maxOutputPoints || maxOutputPoints < 4) return points
            val bucketCount = (maxOutputPoints / 2).coerceAtLeast(1)
            val result = ArrayList<HeartRateHistoryPoint>(bucketCount * 2 + 2)
            val n = points.size
            for (b in 0 until bucketCount) {
                val start = (b.toLong() * n / bucketCount).toInt()
                val end = ((b.toLong() + 1L) * n / bucketCount).toInt().coerceAtMost(n)
                if (start >= end) continue
                var minPt = points[start]
                var maxPt = points[start]
                for (i in start + 1 until end) {
                    val p = points[i]
                    if (p.bpm < minPt.bpm) minPt = p
                    if (p.bpm > maxPt.bpm) maxPt = p
                }
                if (minPt === maxPt || minPt.ts == maxPt.ts) {
                    result.add(minPt)
                } else if (minPt.ts < maxPt.ts) {
                    result.add(minPt)
                    result.add(maxPt)
                } else {
                    result.add(maxPt)
                    result.add(minPt)
                }
            }
            val last = points.last()
            if (result.lastOrNull()?.ts != last.ts) {
                result.add(last)
            }
            return result
        }

        fun summarize(points: List<HeartRateHistoryPoint>): HeartRateHistorySummary {
            if (points.isEmpty()) return HeartRateHistorySummary()
            var minBpm = Int.MAX_VALUE
            var minTs = 0L
            var maxBpm = Int.MIN_VALUE
            var maxTs = 0L
            var sum = 0L
            var low = 0
            var mid = 0
            var high = 0
            for (p in points) {
                sum += p.bpm
                if (p.bpm < minBpm) {
                    minBpm = p.bpm
                    minTs = p.ts
                }
                if (p.bpm > maxBpm) {
                    maxBpm = p.bpm
                    maxTs = p.ts
                }
                when (HeartRateTier.fromBpm(p.bpm)) {
                    HeartRateTier.LOW -> low++
                    HeartRateTier.MID -> mid++
                    HeartRateTier.HIGH -> high++
                }
            }
            val total = points.size
            val lowPct = ((low * 100.0) / total).toInt()
            val midPct = ((mid * 100.0) / total).toInt()
            val highPct = (100 - lowPct - midPct).coerceAtLeast(0)
            return HeartRateHistorySummary(
                count = total,
                minBpm = minBpm,
                minTs = minTs,
                maxBpm = maxBpm,
                maxTs = maxTs,
                avgBpm = (sum / total).toInt(),
                firstTs = points.first().ts,
                lastTs = points.last().ts,
                lowPct = lowPct,
                midPct = midPct,
                highPct = highPct
            )
        }

        /**
         * Extracts key chronological events (start, tier transitions, session peak, lowest calm,
         * and latest point) so the timeline reads cleanly without flooding every 1s frame.
         */
        fun extractTimelineEvents(
            points: List<HeartRateHistoryPoint>,
            maxEvents: Int = 80
        ): List<HeartRateTimelineEvent> {
            if (points.isEmpty()) return emptyList()
            val summary = summarize(points)
            val raw = ArrayList<HeartRateTimelineEvent>()
            val first = points.first()
            raw.add(
                HeartRateTimelineEvent(
                    ts = first.ts,
                    bpm = first.bpm,
                    tier = HeartRateTier.fromBpm(first.bpm),
                    kind = "START",
                    title = "开始采集"
                )
            )

            var prevTier = HeartRateTier.fromBpm(first.bpm)
            var pendingTier: HeartRateTier? = null
            var pendingCount = 0
            var lastTransitionTs = first.ts
            var lastCheckpointTs = first.ts
            var addedPeak = first.ts == summary.maxTs
            var addedMin = first.ts == summary.minTs

            for (i in 1 until points.size) {
                val prevPt = points[i - 1]
                val p = points[i]
                val tier = HeartRateTier.fromBpm(p.bpm)
                val gapMs = p.ts - prevPt.ts
                if (gapMs > 30_000L) {
                    raw.add(
                        HeartRateTimelineEvent(
                            ts = p.ts,
                            bpm = p.bpm,
                            tier = tier,
                            kind = "RESUME",
                            title = "中断 ${gapMs / 1000L}s 后恢复采集"
                        )
                    )
                    prevTier = tier
                    pendingTier = null
                    pendingCount = 0
                    lastCheckpointTs = p.ts
                }
                if (!addedPeak && p.ts == summary.maxTs && summary.maxBpm > summary.minBpm) {
                    addedPeak = true
                    raw.add(
                        HeartRateTimelineEvent(
                            ts = p.ts,
                            bpm = p.bpm,
                            tier = tier,
                            kind = "PEAK",
                            title = if (tier == HeartRateTier.HIGH) "残局最高峰值" else "时段最高心率"
                        )
                    )
                }
                if (!addedMin && p.ts == summary.minTs && summary.maxBpm > summary.minBpm) {
                    addedMin = true
                    raw.add(
                        HeartRateTimelineEvent(
                            ts = p.ts,
                            bpm = p.bpm,
                            tier = tier,
                            kind = "LOW",
                            title = "最低平静点"
                        )
                    )
                }
                if (tier != prevTier) {
                    if (tier == pendingTier) pendingCount++ else {
                        pendingTier = tier
                        pendingCount = 1
                    }
                    val confirmed = crossesWithHysteresis(p.bpm, prevTier, tier) || pendingCount >= 2
                    if (confirmed && p.ts - lastTransitionTs >= 8_000L) {
                        lastTransitionTs = p.ts
                        lastCheckpointTs = p.ts
                        val label = when (tier) {
                            HeartRateTier.HIGH -> "进入高能爆表"
                            HeartRateTier.MID -> if (prevTier == HeartRateTier.LOW) "进入对枪升温" else "回落至对枪区"
                            HeartRateTier.LOW -> "回落冷静区间"
                        }
                        raw.add(
                            HeartRateTimelineEvent(
                                ts = p.ts,
                                bpm = p.bpm,
                                tier = tier,
                                kind = "TIER_${tier.name}",
                                title = label
                            )
                        )
                        prevTier = tier
                        pendingTier = null
                        pendingCount = 0
                    }
                } else {
                    pendingTier = null
                    pendingCount = 0
                    if (p.ts - lastCheckpointTs >= 5 * 60_000L) {
                        lastCheckpointTs = p.ts
                        raw.add(
                            HeartRateTimelineEvent(
                                ts = p.ts,
                                bpm = p.bpm,
                                tier = tier,
                                kind = "TICK",
                                title = "持续记录中"
                            )
                        )
                    }
                }
            }

            val last = points.last()
            if (raw.lastOrNull()?.ts != last.ts) {
                raw.add(
                    HeartRateTimelineEvent(
                        ts = last.ts,
                        bpm = last.bpm,
                        tier = HeartRateTier.fromBpm(last.bpm),
                        kind = "LATEST",
                        title = "最新心率"
                    )
                )
            }

            return raw
                .sortedByDescending { it.ts }
                .take(maxEvents)
        }
    }

    private val lock = Any()
    private val fileWriteLock = Any()
    private val inMemory = ArrayList<HeartRateHistoryPoint>(2048)
    private val pendingWrite = ArrayList<HeartRateHistoryPoint>(64)
    private var diskRowCount = 0
    private var lastUiPublishMs = 0L

    private val _points = MutableStateFlow<List<HeartRateHistoryPoint>>(emptyList())
    val points: StateFlow<List<HeartRateHistoryPoint>> = _points.asStateFlow()

    init {
        loadFromDisk()
        scope.launch {
            while (true) {
                delay(FLUSH_INTERVAL_MS)
                flush()
            }
        }
    }

    fun append(ts: Long, bpm: Int) {
        if (bpm <= 0 || ts <= 0L) return
        val point = HeartRateHistoryPoint(ts, bpm)
        var shouldFlushNow = false
        synchronized(lock) {
            inMemory.add(point)
            pendingWrite.add(point)
            if (inMemory.size > maxRetainedPoints) {
                val drop = inMemory.size - maxRetainedPoints
                inMemory.subList(0, drop).clear()
            }
            val now = System.currentTimeMillis()
            if (inMemory.size <= 128 || now - lastUiPublishMs >= 1_500L) {
                lastUiPublishMs = now
                _points.value = inMemory.toList()
            }
            shouldFlushNow = pendingWrite.size >= FLUSH_BATCH_SIZE
        }
        if (shouldFlushNow) {
            scope.launch { flush() }
        }
    }

    fun snapshotPoints(): List<HeartRateHistoryPoint> = synchronized(lock) { inMemory.toList() }

    fun flush() {
        synchronized(fileWriteLock) {
            val batch: List<HeartRateHistoryPoint>
            val needRewrite: Boolean
            val fullCopy: List<HeartRateHistoryPoint>
            synchronized(lock) {
                if (pendingWrite.isEmpty()) return
                batch = pendingWrite.toList()
                pendingWrite.clear()
                _points.value = inMemory.toList()
                lastUiPublishMs = System.currentTimeMillis()
                needRewrite = (diskRowCount + batch.size) >= (maxRetainedPoints + COMPACTION_HYSTERESIS)
                fullCopy = if (needRewrite) inMemory.toList() else emptyList()
            }

            runCatching {
                storageFile.parentFile?.mkdirs()
                if (needRewrite) {
                    val content = buildString(fullCopy.size * 18) {
                        for (p in fullCopy) {
                            append(p.ts).append(',').append(p.bpm).append('\n')
                        }
                    }
                    storageFile.writeText(content, StandardCharsets.UTF_8)
                    synchronized(lock) { diskRowCount = fullCopy.size }
                } else {
                    val chunk = buildString(batch.size * 18) {
                        for (p in batch) {
                            append(p.ts).append(',').append(p.bpm).append('\n')
                        }
                    }
                    storageFile.appendText(chunk, StandardCharsets.UTF_8)
                    synchronized(lock) { diskRowCount += batch.size }
                }
            }
        }
    }

    fun clear() {
        synchronized(lock) {
            inMemory.clear()
            pendingWrite.clear()
            diskRowCount = 0
            lastUiPublishMs = 0L
            _points.value = emptyList()
        }
        runCatching {
            if (storageFile.exists()) storageFile.delete()
        }
    }

    fun toApiJson(
        rangeKey: String = "all",
        maxCurvePoints: Int = 360,
        nowMs: Long = System.currentTimeMillis(),
        endMs: Long? = null
    ): String {
        val all = snapshotPoints()
        val windowMs = parseRangeMs(rangeKey)
        val normalizedRange = rangeKey.trim().lowercase().ifEmpty { "all" }
        val effectiveEnd = if (windowMs != null) (endMs?.coerceIn(1L, nowMs) ?: nowMs) else (all.lastOrNull()?.ts ?: 0L)
        val windowStart = if (windowMs != null) (effectiveEnd - windowMs) else (all.firstOrNull()?.ts ?: 0L)
        val filtered = filterByRange(all, normalizedRange, effectiveEnd)
        val summary = summarize(filtered)
        val curve = downsampleMinMax(filtered, maxCurvePoints)
        val events = extractTimelineEvents(filtered, maxEvents = 60)

        return buildString(4096) {
            append('{')
            append("\"ok\":true")
            append(",\"range\":\"").append(PulseSnapshot.escapeJson(normalizedRange)).append('"')
            append(",\"totalCount\":").append(all.size)
            append(",\"earliestTs\":").append(all.firstOrNull()?.ts ?: 0L)
            append(",\"latestTs\":").append(all.lastOrNull()?.ts ?: 0L)
            append(",\"windowStart\":").append(windowStart)
            append(",\"windowEnd\":").append(effectiveEnd)
            append(",\"summary\":{")
            append("\"count\":").append(summary.count)
            append(",\"minBpm\":").append(summary.minBpm)
            append(",\"minTs\":").append(summary.minTs)
            append(",\"maxBpm\":").append(summary.maxBpm)
            append(",\"maxTs\":").append(summary.maxTs)
            append(",\"avgBpm\":").append(summary.avgBpm)
            append(",\"firstTs\":").append(summary.firstTs)
            append(",\"lastTs\":").append(summary.lastTs)
            append(",\"lowPct\":").append(summary.lowPct)
            append(",\"midPct\":").append(summary.midPct)
            append(",\"highPct\":").append(summary.highPct)
            append('}')

            append(",\"points\":[")
            curve.forEachIndexed { idx, pt ->
                if (idx > 0) append(',')
                append("{\"ts\":").append(pt.ts).append(",\"bpm\":").append(pt.bpm).append('}')
            }
            append(']')

            append(",\"events\":[")
            events.forEachIndexed { idx, ev ->
                if (idx > 0) append(',')
                append("{\"ts\":").append(ev.ts)
                append(",\"bpm\":").append(ev.bpm)
                append(",\"tier\":\"").append(ev.tier.name.lowercase()).append('"')
                append(",\"kind\":\"").append(PulseSnapshot.escapeJson(ev.kind)).append('"')
                append(",\"title\":\"").append(PulseSnapshot.escapeJson(ev.title)).append('"')
                append('}')
            }
            append("]}")
        }
    }

    private fun loadFromDisk() {
        if (!storageFile.isFile) return
        val loaded = ArrayList<HeartRateHistoryPoint>(2048)
        runCatching {
            storageFile.forEachLine(StandardCharsets.UTF_8) { raw ->
                val line = raw.trim()
                if (line.isEmpty()) return@forEachLine
                val comma = line.indexOf(',')
                if (comma <= 0) return@forEachLine
                val ts = line.substring(0, comma).toLongOrNull() ?: return@forEachLine
                val bpm = line.substring(comma + 1).toIntOrNull() ?: return@forEachLine
                if (ts > 0L && bpm in 20..260) {
                    loaded.add(HeartRateHistoryPoint(ts, bpm))
                }
            }
        }
        synchronized(lock) {
            inMemory.clear()
            diskRowCount = loaded.size
            if (loaded.size > maxRetainedPoints) {
                inMemory.addAll(loaded.subList(loaded.size - maxRetainedPoints, loaded.size))
            } else {
                inMemory.addAll(loaded)
            }
            _points.value = inMemory.toList()
        }
    }
}
