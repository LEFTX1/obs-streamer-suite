package com.miband.pulse.model

/**
 * Parsed measurement payload from standard BLE Heart Rate Measurement characteristic (0x2A37).
 */
data class HeartRateSample(
    val bpm: Int,
    val sensorContactSupported: Boolean,
    val sensorContactDetected: Boolean?,
    val energyExpendedKj: Int?,
    val rrIntervalsMs: List<Int>,
    val timestampMs: Long
)

enum class BleConnectionState {
    IDLE,
    BLUETOOTH_OFF,
    SCANNING,
    CONNECTING,
    CONNECTED,
    RECONNECTING
}

data class ScannedBleDevice(
    val address: String,
    val name: String,
    val rssi: Int,
    val hasHeartRateService: Boolean,
    val lastSeenMs: Long
) {
    val isXiaomiLike: Boolean
        get() = name.contains("xiaomi", ignoreCase = true) ||
            name.contains("band", ignoreCase = true) ||
            name.contains("miband", ignoreCase = true) ||
            name.contains("watch", ignoreCase = true)
}

data class PulseStats(
    val minBpm: Int = 0,
    val maxBpm: Int = 0,
    val avgBpm: Int = 0,
    val sampleCount: Int = 0
)

/**
 * Overlay visual configuration synchronized bidirectionally between Phone App, PC Receiver, and OBS Browser Source.
 */
data class OverlayStyle(
    val theme: String = "neon",
    val scale: Int = 100,
    val fontSize: Int = 68,
    val bgAlpha: Int = -1,
    val zoneColor: Boolean = true,
    val customColor: String = "#ff3b6b",
    val showHeart: Boolean = true,
    val showEcg: Boolean = true,
    val showUnit: Boolean = true,
    val showMeta: Boolean = true
) {
    fun toJson(): String = buildString(192) {
        append('{')
        append("\"theme\":\"").append(PulseSnapshot.escapeJson(theme)).append('"')
        append(",\"scale\":").append(scale.coerceIn(50, 200))
        append(",\"fontSize\":").append(fontSize.coerceIn(36, 140))
        append(",\"bgAlpha\":").append(bgAlpha.coerceIn(-1, 95))
        append(",\"zoneColor\":").append(zoneColor)
        append(",\"customColor\":\"").append(PulseSnapshot.escapeJson(customColor)).append('"')
        append(",\"showHeart\":").append(showHeart)
        append(",\"showEcg\":").append(showEcg)
        append(",\"showUnit\":").append(showUnit)
        append(",\"showMeta\":").append(showMeta)
        append('}')
    }

    fun toEnvelopeJson(): String = "{\"type\":\"style\",\"style\":${toJson()}}"

    companion object {
        private val VALID_THEMES = setOf("neon", "ecg", "cyber", "glass", "ring", "pixel")

        fun fromMap(map: Map<String, Any?>, fallback: OverlayStyle = OverlayStyle()): OverlayStyle {
            val rawTheme = map.str("theme", fallback.theme).trim()
            val theme = if (rawTheme in VALID_THEMES) rawTheme else fallback.theme
            val rawColor = map.str("customColor", fallback.customColor).trim()
            val color = if (Regex("^#[0-9a-fA-F]{6}$").matches(rawColor)) rawColor else fallback.customColor
            return OverlayStyle(
                theme = theme,
                scale = map.intVal("scale", fallback.scale).coerceIn(50, 200),
                fontSize = map.intVal("fontSize", fallback.fontSize).coerceIn(36, 140),
                bgAlpha = map.intVal("bgAlpha", fallback.bgAlpha).coerceIn(-1, 95),
                zoneColor = map.bool("zoneColor", fallback.zoneColor),
                customColor = color,
                showHeart = map.bool("showHeart", fallback.showHeart),
                showEcg = map.bool("showEcg", fallback.showEcg),
                showUnit = map.bool("showUnit", fallback.showUnit),
                showMeta = map.bool("showMeta", fallback.showMeta)
            )
        }

        fun fromEnvelopeOrRaw(jsonText: String, fallback: OverlayStyle = OverlayStyle()): OverlayStyle? {
            val root = runCatching { PulseJson.parseObject(jsonText) }.getOrNull() ?: return null
            val styleMap = if (root["type"] == "style") root.obj("style") ?: return null else root
            return fromMap(styleMap, fallback)
        }
    }
}

enum class PcRelayStatus {
    OFF,
    CONNECTING,
    CONNECTED_WS,
    CONNECTED_HTTP,
    ERROR
}

/**
 * Unified snapshot broadcast to Compose UI, Foreground Notification, WebSocket, SSE, PC Push, and HTTP endpoints.
 */
data class PulseSnapshot(
    val bpm: Int = 0,
    val sensorContact: Boolean? = null,
    val connected: Boolean = false,
    val stale: Boolean = true,
    val mockMode: Boolean = false,
    val bleState: BleConnectionState = BleConnectionState.IDLE,
    val deviceName: String? = null,
    val deviceAddress: String? = null,
    val rrIntervalsMs: List<Int> = emptyList(),
    val seq: Long = 0L,
    val timestampMs: Long = System.currentTimeMillis()
) {
    /**
     * Serializes the snapshot to a compact JSON object using pure Kotlin string formatting
     * so unit tests on JVM run identically to Android devices without stub dependencies.
     */
    fun toJson(): String {
        val contactJson = when (sensorContact) {
            true -> "true"
            false -> "false"
            null -> "null"
        }
        val devNameJson = deviceName?.let { "\"${escapeJson(it)}\"" } ?: "null"
        val devAddrJson = deviceAddress?.let { "\"${escapeJson(it)}\"" } ?: "null"
        val rrJson = rrIntervalsMs.joinToString(prefix = "[", postfix = "]", separator = ",")
        return buildString(192) {
            append('{')
            append("\"bpm\":").append(bpm)
            append(",\"heart_rate\":").append(bpm)
            append(",\"sensor_contact\":").append(contactJson)
            append(",\"connected\":").append(connected)
            append(",\"stale\":").append(stale)
            append(",\"mock\":").append(mockMode)
            append(",\"ble_state\":\"").append(bleState.name).append('"')
            append(",\"device\":").append(devNameJson)
            append(",\"address\":").append(devAddrJson)
            append(",\"rr_ms\":").append(rrJson)
            append(",\"seq\":").append(seq)
            append(",\"ts\":").append(timestampMs)
            append('}')
        }
    }

    companion object {
        internal fun escapeJson(value: String): String = buildString(value.length) {
            for (ch in value) {
                when (ch) {
                    '\\' -> append("\\\\")
                    '"' -> append("\\\"")
                    '\n' -> append("\\n")
                    '\r' -> append("\\r")
                    '\t' -> append("\\t")
                    else -> if (ch.code < 0x20) append("\\u%04x".format(ch.code)) else append(ch)
                }
            }
        }
    }
}

data class PulseLogEntry(
    val timestampMs: Long,
    val tag: String,
    val message: String,
    val isError: Boolean = false
)

enum class HeartRateTier {
    LOW,
    MID,
    HIGH;

    companion object {
        const val MID_THRESHOLD_BPM = 92
        const val HIGH_THRESHOLD_BPM = 105

        fun fromBpm(bpm: Int): HeartRateTier = when {
            bpm >= HIGH_THRESHOLD_BPM -> HIGH
            bpm >= MID_THRESHOLD_BPM -> MID
            else -> LOW
        }
    }
}

data class HeartRateHistoryPoint(
    val ts: Long,
    val bpm: Int
)

data class HeartRateTimelineEvent(
    val ts: Long,
    val bpm: Int,
    val tier: HeartRateTier,
    val kind: String,
    val title: String
)

data class HeartRateHistorySummary(
    val count: Int = 0,
    val minBpm: Int = 0,
    val minTs: Long = 0L,
    val maxBpm: Int = 0,
    val maxTs: Long = 0L,
    val avgBpm: Int = 0,
    val firstTs: Long = 0L,
    val lastTs: Long = 0L,
    val lowPct: Int = 0,
    val midPct: Int = 0,
    val highPct: Int = 0
)
