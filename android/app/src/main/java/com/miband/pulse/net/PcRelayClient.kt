package com.miband.pulse.net

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import com.miband.pulse.model.OverlayStyle
import com.miband.pulse.model.PcRelayStatus
import com.miband.pulse.model.PulseJson
import com.miband.pulse.model.PulseSnapshot
import com.miband.pulse.model.bool
import com.miband.pulse.model.intVal
import com.miband.pulse.model.str
import com.miband.pulse.server.WebSocketFrameCodec
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.cancel
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.Socket
import java.net.URL
import java.nio.charset.StandardCharsets
import java.security.SecureRandom
import java.util.Base64

/**
 * Outbound lossless bidirectional relay client (Phone -> PC `preview-server.mjs`).
 *
 * Clash / VPN Conflict Mitigations:
 * - Resolves the physical Wi-Fi `Network` (`TRANSPORT_WIFI` & `!TRANSPORT_VPN`) and binds TCP/UDP/HTTP
 *   connections directly to `wlan0`, bypassing Android Clash TUN (`tun0`) when allowed.
 * - Always uses `Proxy.NO_PROXY` for LAN HTTP calls so Clash System HTTP Proxy (`127.0.0.1:7890`) never intercepts LAN.
 * - Buffers up to 128 frames in a ring queue across brief Wi-Fi drops so heart rate samples are not lost.
 */
class PcRelayClient(
    private val context: Context,
    private val snapshotFlow: StateFlow<PulseSnapshot>,
    private val snapshotEvents: Flow<PulseSnapshot>? = null,
    private val styleFlow: StateFlow<OverlayStyle>,
    private val onRemoteStyle: (OverlayStyle) -> Unit,
    private val onMockCommand: (Boolean?, Int?) -> Unit,
    private val onLog: (String, String, Boolean) -> Unit
) {
    companion object {
        private const val PREFS_NAME = "miband_pulse_prefs"
        private const val KEY_PC_TARGET = "pc_relay_target"
        private const val KEY_PC_ENABLED = "pc_relay_enabled"
        private const val MAX_BUFFERED_FRAMES = 128
        private const val DISCOVERY_UDP_PORT = 3031
    }

    private val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val rng = SecureRandom()
    private val connectivityManager =
        context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager

    private val _target = MutableStateFlow(prefs.getString(KEY_PC_TARGET, "") ?: "")
    val target: StateFlow<String> = _target.asStateFlow()

    private val _enabled = MutableStateFlow(prefs.getBoolean(KEY_PC_ENABLED, false))
    val enabled: StateFlow<Boolean> = _enabled.asStateFlow()

    private val _status = MutableStateFlow(PcRelayStatus.OFF)
    val status: StateFlow<PcRelayStatus> = _status.asStateFlow()

    private val _lastError = MutableStateFlow<String?>(null)
    val lastError: StateFlow<String?> = _lastError.asStateFlow()

    private val _isDiscovering = MutableStateFlow(false)
    val isDiscovering: StateFlow<Boolean> = _isDiscovering.asStateFlow()

    private val queueLock = Any()
    private val pendingFrames = ArrayDeque<PulseSnapshot>(MAX_BUFFERED_FRAMES)
    private var lastEnqueuedSeq = -1L
    private val wakeSignal = Channel<Unit>(Channel.CONFLATED)

    private var collectorJob: Job? = null
    private var workerJob: Job? = null
    private var discoverJob: Job? = null

    init {
        startLosslessCollector()
        if (_enabled.value && _target.value.isNotBlank()) {
            start()
        }
    }

    private fun startLosslessCollector() {
        collectorJob?.cancel()
        val stream = snapshotEvents ?: snapshotFlow
        collectorJob = scope.launch {
            stream.collect { snap ->
                if (snap.seq <= 0L) return@collect
                synchronized(queueLock) {
                    if (snap.seq <= lastEnqueuedSeq) return@collect
                    lastEnqueuedSeq = snap.seq
                    if (pendingFrames.size >= MAX_BUFFERED_FRAMES) {
                        pendingFrames.removeFirst()
                    }
                    pendingFrames.addLast(snap)
                }
                wakeSignal.trySend(Unit)
            }
        }
    }

    fun autoDiscoverIfUnconfigured() {
        if (_target.value.isNotBlank() || _isDiscovering.value) return
        discoverAndConnect(autoConnect = true)
    }

    fun discoverAndConnect(autoConnect: Boolean = true) {
        discoverJob?.cancel()
        discoverJob = scope.launch {
            _isDiscovering.value = true
            _lastError.value = null
            try {
                val found = discoverPcServer()
                if (found != null) {
                    onLog("PC", "自动发现电脑中继服务: $found", false)
                    configure(found, enable = autoConnect)
                } else {
                    val hint = "未搜到电脑 3030 服务（请确认电脑已启动中继且与手机同 Wi-Fi；若开 Clash 请开启绕过局域网）"
                    _lastError.value = hint
                    onLog("PC", hint, true)
                }
            } finally {
                _isDiscovering.value = false
            }
        }
    }

    fun configure(rawTarget: String, enable: Boolean) {
        val clean = normalizeTarget(rawTarget)
        prefs.edit()
            .putString(KEY_PC_TARGET, clean)
            .putBoolean(KEY_PC_ENABLED, enable)
            .apply()
        _target.value = clean
        _enabled.value = enable
        if (enable && clean.isNotBlank()) {
            start()
        } else {
            stop()
        }
    }

    fun start() {
        val hostPort = parseHostPort(_target.value)
        if (hostPort == null) {
            _status.value = PcRelayStatus.ERROR
            _lastError.value = "请输入电脑 IP:端口（例 192.168.5.67:3030）或点「自动搜寻」"
            return
        }
        workerJob?.cancel()
        _lastError.value = null
        workerJob = scope.launch {
            while (isActive && _enabled.value) {
                val hp = parseHostPort(_target.value) ?: break
                _status.value = PcRelayStatus.CONNECTING
                val wsOk = runCatching { runBidirectionalWsSession(hp.first, hp.second) }
                    .onFailure { err ->
                        val friendly = formatClashFriendlyError(err)
                        _lastError.value = friendly
                        onLog("PC", "反向推流断开 (${hp.first}:${hp.second}): $friendly", true)
                    }
                    .getOrDefault(false)

                if (!wsOk && isActive && _enabled.value) {
                    runCatching { pushSnapshotHttp(hp.first, hp.second, snapshotFlow.value) }
                }
                if (isActive && _enabled.value) {
                    delay(1_000L)
                }
            }
            _status.value = PcRelayStatus.OFF
        }
    }

    fun stop() {
        workerJob?.cancel()
        workerJob = null
        _status.value = PcRelayStatus.OFF
        _lastError.value = null
    }

    fun destroy() {
        stop()
        discoverJob?.cancel()
        collectorJob?.cancel()
        scope.cancel()
    }

    private suspend fun runBidirectionalWsSession(host: String, port: Int): Boolean {
        val socket = connectBypassingVpnIfPossible(host, port, 4_000)
        try {
            val input = socket.getInputStream()
            val output = socket.getOutputStream()
            val keyBytes = ByteArray(16).also { rng.nextBytes(it) }
            val secKey = Base64.getEncoder().encodeToString(keyBytes)
            val expectedAccept = WebSocketFrameCodec.computeAcceptKey(secKey)

            val handshake = buildString {
                append("GET /ws-relay HTTP/1.1\r\n")
                append("Host: ").append(host).append(':').append(port).append("\r\n")
                append("Upgrade: websocket\r\n")
                append("Connection: Upgrade\r\n")
                append("Sec-WebSocket-Key: ").append(secKey).append("\r\n")
                append("Sec-WebSocket-Version: 13\r\n\r\n")
            }
            output.write(handshake.toByteArray(StandardCharsets.US_ASCII))
            output.flush()

            val respHeaders = readHttpHeaderBlock(input)
            if (!respHeaders.startsWith("HTTP/1.1 101") || !respHeaders.contains(expectedAccept)) {
                error("WebSocket 握手失败（若开启 Clash 代理请检查是否拦截了局域网 3030 端口）")
            }

            val writeLock = Any()
            fun sendMaskedText(json: String) {
                synchronized(writeLock) {
                    output.write(WebSocketFrameCodec.encodeClientText(json))
                    output.flush()
                }
            }

            _status.value = PcRelayStatus.CONNECTED_WS
            _lastError.value = null
            onLog("PC", "已双向直连电脑 $host:$port (WebSocket 无丢帧队列)", false)

            // Seed current snapshot if queue is empty, then send style
            synchronized(queueLock) {
                if (pendingFrames.isEmpty() && snapshotFlow.value.seq > 0L) {
                    pendingFrames.addLast(snapshotFlow.value)
                }
            }
            sendMaskedText(styleFlow.value.toEnvelopeJson())
            wakeSignal.trySend(Unit)

            val pushJob = scope.launch {
                while (isActive && !socket.isClosed) {
                    val batch = ArrayList<PulseSnapshot>()
                    synchronized(queueLock) {
                        while (pendingFrames.isNotEmpty()) {
                            batch.add(pendingFrames.removeFirst())
                        }
                    }
                    if (batch.isNotEmpty()) {
                        for (snap in batch) {
                            val ok = runCatching {
                                sendMaskedText("{\"type\":\"snapshot\",\"data\":${snap.toJson()}}")
                            }.isSuccess
                            if (!ok) {
                                // Put unsent frame back so next reconnect replays it without dropping
                                synchronized(queueLock) {
                                    if (pendingFrames.size < MAX_BUFFERED_FRAMES) {
                                        pendingFrames.addFirst(snap)
                                    }
                                }
                                runCatching { socket.close() }
                                return@launch
                            }
                        }
                    } else {
                        wakeSignal.receive()
                    }
                }
            }

            val stylePushJob = scope.launch {
                var lastStyle = styleFlow.value
                styleFlow.collect { style ->
                    if (style != lastStyle) {
                        lastStyle = style
                        runCatching { sendMaskedText(style.toEnvelopeJson()) }
                            .onFailure { runCatching { socket.close() } }
                    }
                }
            }

            val pingJob = scope.launch {
                while (isActive && !socket.isClosed) {
                    delay(3_000L)
                    runCatching {
                        synchronized(writeLock) {
                            output.write(WebSocketFrameCodec.encodeClientFrame(WebSocketFrameCodec.OPCODE_PING, ByteArray(0)))
                            output.flush()
                        }
                    }.onFailure { runCatching { socket.close() } }
                }
            }

            try {
                while (scope.isActive && !socket.isClosed) {
                    val frame = WebSocketFrameCodec.readFrame(input)
                    when (frame.opcode) {
                        WebSocketFrameCodec.OPCODE_TEXT -> handleIncomingPcMessage(frame.text())
                        WebSocketFrameCodec.OPCODE_PING -> {
                            synchronized(writeLock) {
                                output.write(WebSocketFrameCodec.encodeClientPong(frame.payload))
                                output.flush()
                            }
                        }
                        WebSocketFrameCodec.OPCODE_CLOSE -> {
                            runCatching {
                                synchronized(writeLock) {
                                    output.write(WebSocketFrameCodec.encodeClientClose())
                                    output.flush()
                                }
                            }
                            break
                        }
                    }
                }
            } finally {
                pushJob.cancel()
                stylePushJob.cancel()
                pingJob.cancel()
            }
            return true
        } finally {
            runCatching { socket.close() }
        }
    }

    private fun handleIncomingPcMessage(rawText: String) {
        val root = runCatching { PulseJson.parseObject(rawText) }.getOrNull() ?: return
        when (root.str("type")) {
            "style" -> {
                val parsed = OverlayStyle.fromEnvelopeOrRaw(rawText, styleFlow.value) ?: return
                if (parsed != styleFlow.value) {
                    onRemoteStyle(parsed)
                }
            }
            "command" -> {
                if (root.str("action") == "mock") {
                    val enable = root["enable"] as? Boolean
                    val bpm = if (root["bpm"] is Number) root.intVal("bpm") else null
                    onMockCommand(enable, bpm)
                }
            }
        }
    }

    private fun pushSnapshotHttp(host: String, port: Int, snap: PulseSnapshot) {
        val url = URL("http://$host:$port/api/push")
        val conn = openLanHttpConnection(url).apply {
            requestMethod = "POST"
            connectTimeout = 3_000
            readTimeout = 3_000
            doOutput = true
            setRequestProperty("Content-Type", "application/json; charset=utf-8")
        }
        try {
            conn.outputStream.use { it.write(snap.toJson().toByteArray(StandardCharsets.UTF_8)) }
            if (conn.responseCode in 200..299) {
                _status.value = PcRelayStatus.CONNECTED_HTTP
                _lastError.value = null
                val body = conn.inputStream.bufferedReader(StandardCharsets.UTF_8).use { it.readText() }
                val map = runCatching { PulseJson.parseObject(body) }.getOrNull()
                val remoteStyleMap = map?.get("style") as? Map<String, Any?>
                if (remoteStyleMap != null) {
                    val parsed = OverlayStyle.fromMap(remoteStyleMap, styleFlow.value)
                    if (parsed != styleFlow.value) onRemoteStyle(parsed)
                }
            }
        } finally {
            conn.disconnect()
        }
    }

    /**
     * Resolves the physical Wi-Fi Android Network (excluding VPN/TUN networks like Clash)
     * so LAN traffic travels directly over wlan0 whenever OS policy allows.
     */
    private fun findPhysicalWifiNetwork(): Network? {
        val cm = connectivityManager ?: return null
        @Suppress("DEPRECATION")
        val all = runCatching { cm.allNetworks }.getOrNull() ?: return null
        return all.firstOrNull { net ->
            val caps = runCatching { cm.getNetworkCapabilities(net) }.getOrNull() ?: return@firstOrNull false
            caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) &&
                !caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
        }
    }

    private fun connectBypassingVpnIfPossible(host: String, port: Int, timeoutMs: Int): Socket {
        val wifiNet = if (isPrivateLanIp(host)) findPhysicalWifiNetwork() else null
        if (wifiNet != null) {
            val boundAttempt = runCatching {
                val s = wifiNet.socketFactory.createSocket()
                s.tcpNoDelay = true
                s.keepAlive = true
                s.soTimeout = 12_000
                s.connect(InetSocketAddress(host, port), timeoutMs)
                s
            }
            if (boundAttempt.isSuccess) return boundAttempt.getOrThrow()
        }
        return Socket().apply {
            tcpNoDelay = true
            keepAlive = true
            soTimeout = 12_000
            connect(InetSocketAddress(host, port), timeoutMs)
        }
    }

    private fun openLanHttpConnection(url: URL): HttpURLConnection {
        val wifiNet = if (isPrivateLanIp(url.host)) findPhysicalWifiNetwork() else null
        if (wifiNet != null) {
            val attempt = runCatching { wifiNet.openConnection(url, Proxy.NO_PROXY) as HttpURLConnection }
            if (attempt.isSuccess) return attempt.getOrThrow()
        }
        return url.openConnection(Proxy.NO_PROXY) as HttpURLConnection
    }

    private suspend fun discoverPcServer(): String? = coroutineScope {
        // 1. Fast UDP broadcast discovery on port 3031 (works immediately on same Wi-Fi, bound to wlan0)
        val udpResult = runCatching { probeUdpDiscovery() }.getOrNull()
        if (udpResult != null) return@coroutineScope udpResult

        // 2. Fallback parallel /24 HTTP /api/health probe (for routers blocking UDP broadcast)
        val lanIp = LanIpResolver.primaryLanIp()
        val prefix = lanIp.substringBeforeLast('.', "")
        if (prefix.isBlank() || lanIp == "127.0.0.1") return@coroutineScope null
        val selfLastOctet = lanIp.substringAfterLast('.').toIntOrNull()

        val candidates = (1..254).filter { it != selfLastOctet }
        var matched: String? = null
        for (chunk in candidates.chunked(32)) {
            if (matched != null || !isActive) break
            val results = chunk.map { last ->
                async(Dispatchers.IO) {
                    val ip = "$prefix.$last"
                    if (probeHealthEndpoint(ip, 3030)) "$ip:3030" else null
                }
            }.awaitAll()
            matched = results.firstOrNull { it != null }
        }
        matched
    }

    private fun probeUdpDiscovery(): String? {
        val wifiNet = findPhysicalWifiNetwork()
        val sock = DatagramSocket().apply { soTimeout = 700 }
        try {
            if (wifiNet != null) {
                runCatching { wifiNet.bindSocket(sock) }
            }
            sock.broadcast = true
            val query = "MIBAND_DISCOVER".toByteArray(StandardCharsets.UTF_8)
            val targets = buildList {
                add("255.255.255.255")
                val lanIp = LanIpResolver.primaryLanIp()
                val prefix = lanIp.substringBeforeLast('.', "")
                if (prefix.isNotBlank() && lanIp != "127.0.0.1") add("$prefix.255")
            }
            for (t in targets) {
                runCatching {
                    sock.send(DatagramPacket(query, query.size, InetAddress.getByName(t), DISCOVERY_UDP_PORT))
                }
            }
            val buf = ByteArray(1024)
            val resp = DatagramPacket(buf, buf.size)
            sock.receive(resp)
            val text = String(resp.data, 0, resp.length, StandardCharsets.UTF_8)
            val map = PulseJson.parseObject(text) ?: return null
            if (!map.bool("ok", false)) return null
            val port = map.intVal("port", 3030)
            val ip = resp.address?.hostAddress ?: return null
            return "$ip:$port"
        } finally {
            runCatching { sock.close() }
        }
    }

    private fun probeHealthEndpoint(ip: String, port: Int): Boolean {
        return runCatching {
            val conn = openLanHttpConnection(URL("http://$ip:$port/api/health")).apply {
                connectTimeout = 800
                readTimeout = 800
                requestMethod = "GET"
            }
            try {
                if (conn.responseCode != 200) return@runCatching false
                val body = conn.inputStream.bufferedReader(StandardCharsets.UTF_8).use { it.readText() }
                val map = PulseJson.parseObject(body) ?: return@runCatching false
                map.bool("ok", false) && map.containsKey("phoneRelays")
            } finally {
                conn.disconnect()
            }
        }.getOrDefault(false)
    }

    private fun formatClashFriendlyError(err: Throwable): String {
        val msg = err.message.orEmpty()
        return when {
            "EPERM" in msg || "Operation not permitted" in msg ->
                "连接被系统 VPN/Clash 拦截：请在 Clash 开启「绕过私有网络」或将 MiBand Pulse 加入分流白名单"
            "timed out" in msg.lowercase() ->
                "连接超时：请检查电脑与手机在同一 Wi-Fi、电脑已运行中继、且手机 Clash 未劫持局域网 IP"
            "ECONNREFUSED" in msg || "Connection refused" in msg ->
                "电脑 3030 端口未启动或被拒绝：请先确认电脑端中继已启动"
            else -> msg.ifBlank { "连接电脑失败" }
        }
    }

    private fun isPrivateLanIp(host: String): Boolean {
        return host.startsWith("192.168.") ||
            host.startsWith("10.") ||
            Regex("^172\\.(1[6-9]|2\\d|3[01])\\.").containsMatchIn(host) ||
            host == "127.0.0.1"
    }

    private fun readHttpHeaderBlock(input: InputStream): String {
        val buf = ByteArrayOutputStream(256)
        var state = 0
        while (buf.size() < 8_192) {
            val b = input.read()
            if (b == -1) break
            buf.write(b)
            state = when {
                state == 0 && b == '\r'.code -> 1
                state == 1 && b == '\n'.code -> 2
                state == 2 && b == '\r'.code -> 3
                state == 3 && b == '\n'.code -> 4
                b == '\r'.code -> 1
                else -> 0
            }
            if (state == 4) break
        }
        return String(buf.toByteArray(), StandardCharsets.US_ASCII)
    }

    private fun normalizeTarget(raw: String): String {
        val cleaned = raw.trim()
            .removePrefix("http://")
            .removePrefix("https://")
            .removePrefix("ws://")
            .removePrefix("wss://")
            .substringBefore('/')
            .trim()
        if (cleaned.isEmpty()) return ""
        return if (':' in cleaned) cleaned else "$cleaned:3030"
    }

    private fun parseHostPort(target: String): Pair<String, Int>? {
        val clean = normalizeTarget(target)
        if (clean.isEmpty()) return null
        val idx = clean.lastIndexOf(':')
        if (idx <= 0) return null
        val host = clean.substring(0, idx).trim()
        val port = clean.substring(idx + 1).trim().toIntOrNull() ?: return null
        if (host.isEmpty() || port !in 1..65535) return null
        return host to port
    }
}
