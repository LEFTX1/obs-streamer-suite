package com.miband.pulse.net

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.wifi.WifiManager
import com.miband.pulse.model.OverlayStyle
import com.miband.pulse.model.PcRelayStatus
import com.miband.pulse.model.PulseJson
import com.miband.pulse.model.PulseSnapshot
import com.miband.pulse.model.arr
import com.miband.pulse.model.bool
import com.miband.pulse.model.intVal
import com.miband.pulse.model.obj
import com.miband.pulse.model.str
import com.miband.pulse.server.WebSocketFrameCodec
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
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
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withTimeoutOrNull
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.ConnectException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.Socket
import java.net.SocketTimeoutException
import java.net.URL
import java.nio.charset.StandardCharsets
import java.security.SecureRandom
import java.util.Base64

/**
 * Outbound lossless bidirectional relay client (Phone -> PC `obs-suite-server` / `server.mjs`).
 *
 * Reliability & VPN/Router Conflict Mitigations:
 * - Resolves non-VPN Wi-Fi/Ethernet `Network`s ordered by subnet match (`LinkProperties`) and binds TCP/UDP/HTTP
 *   directly to physical LAN, bypassing Android Clash TUN (`tun0`) when allowed.
 * - Acquires `WifiManager.MulticastLock` during UDP 3031 discovery so MIUI/HyperOS Wi-Fi firmware delivers broadcasts.
 * - Parses and health-verifies `ips` returned inside UDP JSON payloads (immune to Radmin/VPN source-IP hijacking).
 * - Falls back to bounded-concurrency (64) raw TCP:3030 SYN probing + `/api/health` verification (~1.4s full /24 scan).
 * - Auto-rediscovers via UDP 3031 after repeated failures to recover transparently from PC DHCP IP changes.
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
        private const val DEFAULT_PC_PORT = 3030

        private val SCHEME_PREFIX_REGEX = Regex("^(https?|wss?)://", RegexOption.IGNORE_CASE)

        internal fun normalizeTarget(raw: String): String {
            var cleaned = raw.trim()
                .replace('：', ':')
                .replace('。', '.')
                .replace('，', '.')
                .replace(Regex("\\s+"), "")
            cleaned = SCHEME_PREFIX_REGEX.replace(cleaned, "")
            cleaned = cleaned.substringBefore('/').substringBefore('?').substringBefore('#').trim()
            if (cleaned.isEmpty()) return ""
            if (cleaned.endsWith(':')) return "${cleaned}$DEFAULT_PC_PORT"
            return if (':' in cleaned) cleaned else "$cleaned:$DEFAULT_PC_PORT"
        }

        internal fun parseHostPort(target: String): Pair<String, Int>? {
            val clean = normalizeTarget(target)
            if (clean.isEmpty()) return null
            val idx = clean.lastIndexOf(':')
            if (idx <= 0) return null
            val host = clean.substring(0, idx).trim()
            val port = clean.substring(idx + 1).trim().toIntOrNull() ?: return null
            if (host.isEmpty() || port !in 1..65535) return null
            return host to port
        }

        /**
         * Extracts candidate PC endpoints from a UDP 3031 discovery JSON reply, prioritizing
         * physical LAN IPs reported in `ips` (immune to Radmin/VPN source-IP mismatch on `resp.address`).
         */
        internal fun extractDiscoveryCandidates(
            jsonText: String,
            senderIp: String?,
            phoneLanIp: String? = null,
            phonePrefixLen: Int = 24
        ): Pair<Int, List<String>>? {
            val map = runCatching { PulseJson.parseObject(jsonText) }.getOrNull() ?: return null
            if (!map.bool("ok", false)) return null
            val port = map.intVal("port", DEFAULT_PC_PORT).takeIf { it in 1..65535 } ?: DEFAULT_PC_PORT
            val rawCandidates = LinkedHashSet<String>()
            val ipsArr = map.arr("ips")
            if (ipsArr != null) {
                for (item in ipsArr) {
                    val ip = (item as? String)?.trim().orEmpty()
                    if (ip.isNotEmpty() && !LanIpResolver.isVirtualOrFakeIp(ip)) {
                        rawCandidates += ip
                    }
                }
            }
            val cleanSender = senderIp?.trim().orEmpty()
            if (cleanSender.isNotEmpty() && !LanIpResolver.isVirtualOrFakeIp(cleanSender)) {
                rawCandidates += cleanSender
            }
            if (rawCandidates.isEmpty() && cleanSender.isNotEmpty() && !cleanSender.startsWith("127.")) {
                rawCandidates += cleanSender
            }
            val ordered = rawCandidates.sortedBy { ip ->
                when {
                    !phoneLanIp.isNullOrBlank() && LanIpResolver.isSameSubnet(ip, phoneLanIp, phonePrefixLen) -> 0
                    LanIpResolver.isPrivateLanIp(ip) -> 1
                    else -> 2
                }
            }
            return port to ordered
        }

        internal fun formatClashFriendlyError(err: Throwable): String {
            val msg = err.message.orEmpty()
            return when {
                "EPERM" in msg || "Operation not permitted" in msg ->
                    "连接被手机 VPN/Clash 拦截：请在 Clash 开启「绕过私有网络」或将 MiBand Pulse 加入分流白名单"
                "ECONNREFUSED" in msg || "Connection refused" in msg || err is ConnectException ->
                    "电脑 3030 端口未启动或被拒绝：请先确认电脑端中继服务已运行"
                "ENETUNREACH" in msg || "Network is unreachable" in msg ->
                    "手机当前无可用局域网路由：请确认手机已连接 Wi-Fi 且未开启仅移动数据"
                "timed out" in msg.lowercase() || err is SocketTimeoutException ->
                    "连接超时：请检查电脑与手机在同一路由器 Wi-Fi、电脑防火墙已放行 3030、且手机 VPN 未劫持内网"
                else -> msg.ifBlank { "连接电脑失败" }
            }
        }
    }

    private data class PhysicalNetEntry(
        val network: Network,
        val info: LanIpResolver.LanNetworkInfo?
    )

    private val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val rng = SecureRandom()
    private val connectivityManager =
        context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
    private val wifiManager =
        context.applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager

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

    private val _networkSummary = MutableStateFlow(buildNetworkSummary())
    val networkSummary: StateFlow<String> = _networkSummary.asStateFlow()

    private val queueLock = Any()
    private val pendingFrames = ArrayDeque<PulseSnapshot>(MAX_BUFFERED_FRAMES)
    private var lastEnqueuedSeq = -1L
    private val wakeSignal = Channel<Unit>(Channel.CONFLATED)
    private val reconnectSignal = Channel<Unit>(Channel.CONFLATED)

    @Volatile private var lastRemoteStyle: OverlayStyle? = null
    private var collectorJob: Job? = null
    private var workerJob: Job? = null
    private var discoverJob: Job? = null
    private var wifiCallback: ConnectivityManager.NetworkCallback? = null

    init {
        startLosslessCollector()
        registerWifiWatcher()
        if (_enabled.value && _target.value.isNotBlank()) {
            start()
        }
    }

    fun refreshNetworkSummary() {
        _networkSummary.value = buildNetworkSummary()
    }

    private fun buildNetworkSummary(): String {
        val info = LanIpResolver.resolveWifiLanInfo(context)
        val vpnOn = isVpnActive()
        val ipPart = info?.let { "Wi-Fi: ${it.ip}/${it.prefixLength}" }
            ?: LanIpResolver.getLanIpv4Addresses().firstOrNull()?.let { "LAN: $it" }
            ?: "未检测到局域网 Wi-Fi"
        return if (vpnOn) "$ipPart · VPN/代理开启" else ipPart
    }

    private fun isVpnActive(): Boolean {
        val cm = connectivityManager ?: return false
        @Suppress("DEPRECATION")
        val all = runCatching { cm.allNetworks }.getOrNull() ?: return false
        return all.any { net ->
            runCatching { cm.getNetworkCapabilities(net)?.hasTransport(NetworkCapabilities.TRANSPORT_VPN) == true }
                .getOrDefault(false)
        }
    }

    private fun registerWifiWatcher() {
        val cm = connectivityManager ?: return
        runCatching {
            val req = NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .build()
            val cb = object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) {
                    refreshNetworkSummary()
                    reconnectSignal.trySend(Unit)
                }

                override fun onLost(network: Network) {
                    refreshNetworkSummary()
                }
            }
            cm.registerNetworkCallback(req, cb)
            wifiCallback = cb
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
            refreshNetworkSummary()
            try {
                val discovery = discoverPcServer()
                if (discovery.target != null) {
                    onLog("PC", "自动发现电脑中继服务: ${discovery.target} (${discovery.detail})", false)
                    configure(discovery.target, enable = autoConnect)
                } else {
                    _lastError.value = discovery.detail
                    onLog("PC", discovery.detail, true)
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
            if (enable && clean.isBlank()) {
                _status.value = PcRelayStatus.ERROR
                _lastError.value = "请输入电脑局域网 IP:端口（例 192.168.5.72:3030）或点「自动搜寻」"
            }
        }
    }

    fun start() {
        val hostPort = parseHostPort(_target.value)
        if (hostPort == null) {
            _status.value = PcRelayStatus.ERROR
            _lastError.value = "请输入电脑 IP:端口（例 192.168.5.72:3030）或点「自动搜寻」"
            return
        }
        workerJob?.cancel()
        _lastError.value = null
        refreshNetworkSummary()
        workerJob = scope.launch {
            var consecutiveFailures = 0
            var lastAutoRediscoverMs = 0L

            while (isActive && _enabled.value) {
                val hp = parseHostPort(_target.value) ?: break
                _status.value = PcRelayStatus.CONNECTING
                var sessionError: Throwable? = null
                val wsOk = runCatching { runBidirectionalWsSession(hp.first, hp.second) }
                    .onFailure { err ->
                        sessionError = err
                        val friendly = formatClashFriendlyError(err)
                        _lastError.value = friendly
                        onLog("PC", "反向推流断开 (${hp.first}:${hp.second}): $friendly", true)
                    }
                    .getOrDefault(false)

                if (wsOk) {
                    consecutiveFailures = 0
                } else if (isActive && _enabled.value) {
                    val httpOk = runCatching {
                        pushSnapshotHttp(hp.first, hp.second, snapshotFlow.value)
                    }.isSuccess

                    if (httpOk) {
                        consecutiveFailures = 0
                        runHttpRelayLoop(hp.first, hp.second)
                    } else {
                        consecutiveFailures++
                        _status.value = PcRelayStatus.ERROR
                        sessionError?.let { err ->
                            _lastError.value = formatClashFriendlyError(err)
                        }

                        // Recover transparently if PC DHCP renewed to a new LAN IP
                        val now = System.currentTimeMillis()
                        if (consecutiveFailures >= 3 &&
                            !_isDiscovering.value &&
                            (now - lastAutoRediscoverMs) >= 25_000L
                        ) {
                            lastAutoRediscoverMs = now
                            val lanInfo = LanIpResolver.resolveWifiLanInfo(context)
                            val found = runCatching { probeUdpDiscovery(lanInfo) }.getOrNull()
                            if (!found.isNullOrBlank() && found != _target.value) {
                                onLog("PC", "检测到电脑局域网 IP 已变更为 $found，正在自动切换重连...", false)
                                prefs.edit().putString(KEY_PC_TARGET, found).apply()
                                _target.value = found
                                _lastError.value = null
                                consecutiveFailures = 0
                                continue
                            }
                        }
                    }
                }

                if (isActive && _enabled.value) {
                    withTimeoutOrNull(1_200L) { reconnectSignal.receive() }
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
        wifiCallback?.let { cb ->
            runCatching { connectivityManager?.unregisterNetworkCallback(cb) }
        }
        wifiCallback = null
        scope.cancel()
    }

    private suspend fun runHttpRelayLoop(host: String, port: Int) {
        val startedAt = System.currentTimeMillis()
        var lastSendAt = startedAt
        while (scope.isActive && _enabled.value) {
            if (System.currentTimeMillis() - startedAt >= 30_000L) {
                return
            }
            val batch = ArrayList<PulseSnapshot>()
            synchronized(queueLock) {
                while (pendingFrames.isNotEmpty()) {
                    batch.add(pendingFrames.removeFirst())
                }
            }
            val toSend = batch.lastOrNull()
            if (toSend != null || (System.currentTimeMillis() - lastSendAt) >= 2_500L) {
                val snap = toSend ?: snapshotFlow.value
                val ok = runCatching { pushSnapshotHttp(host, port, snap) }.isSuccess
                if (!ok) {
                    if (toSend != null) {
                        synchronized(queueLock) {
                            if (pendingFrames.size < MAX_BUFFERED_FRAMES) pendingFrames.addFirst(toSend)
                        }
                    }
                    return
                }
                lastSendAt = System.currentTimeMillis()
            }
            withTimeoutOrNull(1_000L) { wakeSignal.receive() }
        }
    }

    private suspend fun runBidirectionalWsSession(host: String, port: Int): Boolean {
        val socket = connectBypassingVpnIfPossible(host, port, 3_200)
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
            if (!respHeaders.startsWith("HTTP/1.1 101", ignoreCase = true) ||
                !respHeaders.contains(expectedAccept)
            ) {
                error("WebSocket 握手失败（若开启 Clash 代理请检查是否拦截了局域网 $port 端口）")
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

            sendMaskedText("{\"type\":\"hello\",\"client\":\"android\"}")
            synchronized(queueLock) {
                if (pendingFrames.isEmpty() && snapshotFlow.value.seq > 0L) {
                    pendingFrames.addLast(snapshotFlow.value)
                }
            }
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
                var lastSentStyle = styleFlow.value
                styleFlow.collect { style ->
                    if (style != lastSentStyle && style != lastRemoteStyle) {
                        lastSentStyle = style
                        runCatching { sendMaskedText(style.toEnvelopeJson()) }
                            .onFailure { runCatching { socket.close() } }
                    } else {
                        lastSentStyle = style
                    }
                }
            }

            val pingJob = scope.launch {
                while (isActive && !socket.isClosed) {
                    delay(3_000L)
                    runCatching {
                        synchronized(writeLock) {
                            output.write(
                                WebSocketFrameCodec.encodeClientFrame(
                                    WebSocketFrameCodec.OPCODE_PING,
                                    ByteArray(0)
                                )
                            )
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
                lastRemoteStyle = parsed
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
            connectTimeout = 2_500
            readTimeout = 2_500
            doOutput = true
            setRequestProperty("Connection", "close")
            setRequestProperty("Content-Type", "application/json; charset=utf-8")
        }
        try {
            conn.outputStream.use { it.write(snap.toJson().toByteArray(StandardCharsets.UTF_8)) }
            if (conn.responseCode in 200..299) {
                _status.value = PcRelayStatus.CONNECTED_HTTP
                _lastError.value = null
                val body = conn.inputStream.bufferedReader(StandardCharsets.UTF_8).use { it.readText() }
                val map = runCatching { PulseJson.parseObject(body) }.getOrNull()
                val remoteStyleMap = map?.obj("style")
                if (remoteStyleMap != null) {
                    val parsed = OverlayStyle.fromMap(remoteStyleMap, styleFlow.value)
                    lastRemoteStyle = parsed
                    if (parsed != styleFlow.value) onRemoteStyle(parsed)
                }
            } else {
                error("HTTP ${conn.responseCode}")
            }
        } finally {
            conn.disconnect()
        }
    }

    /**
     * Resolves all physical Wi-Fi / Ethernet Android Networks (excluding VPN/TUN networks like Clash)
     * sorted so the network matching `targetHost`'s subnet comes first.
     */
    private fun findPhysicalLanNetworks(targetHost: String? = null): List<PhysicalNetEntry> {
        val cm = connectivityManager ?: return emptyList()
        @Suppress("DEPRECATION")
        val all = runCatching { cm.allNetworks }.getOrNull() ?: return emptyList()
        val entries = mutableListOf<Pair<Int, PhysicalNetEntry>>()
        for (net in all) {
            val caps = runCatching { cm.getNetworkCapabilities(net) }.getOrNull() ?: continue
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) continue
            val isWifi = caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
            val isEth = caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
            if (!isWifi && !isEth) continue

            val lp = runCatching { cm.getLinkProperties(net) }.getOrNull()
            val ifaceName = lp?.interfaceName.orEmpty()
            if (LanIpResolver.isIgnoredInterfaceName(ifaceName)) continue

            val v4 = lp?.linkAddresses?.firstOrNull { la ->
                val a = la.address
                a is java.net.Inet4Address && !a.isLoopbackAddress && !a.isLinkLocalAddress &&
                    !LanIpResolver.isVirtualOrFakeIp(a.hostAddress.orEmpty())
            }
            val info = v4?.let { la ->
                val hostIp = la.address.hostAddress.orEmpty()
                val prefix = la.prefixLength.takeIf { p -> p in 8..32 } ?: 24
                val gw = lp.routes.firstOrNull { it.isDefaultRoute && it.gateway is java.net.Inet4Address }
                    ?.gateway?.hostAddress
                LanIpResolver.LanNetworkInfo(
                    ip = hostIp,
                    prefixLength = prefix,
                    broadcastIp = LanIpResolver.computeSubnetBroadcast(hostIp, prefix),
                    gatewayIp = gw,
                    interfaceName = ifaceName
                )
            }
            var score = if (isWifi) 0 else 10
            if (info == null) score += 20
            if (!targetHost.isNullOrBlank() && info != null &&
                LanIpResolver.isSameSubnet(info.ip, targetHost, info.prefixLength)
            ) {
                score -= 5
            }
            entries += score to PhysicalNetEntry(net, info)
        }
        return entries.sortedBy { it.first }.map { it.second }
    }

    private fun findBestWifiNetwork(targetHost: String? = null): Network? =
        findPhysicalLanNetworks(targetHost).firstOrNull()?.network

    private fun connectBypassingVpnIfPossible(
        host: String,
        port: Int,
        timeoutMs: Int,
        allowFallbackOnTimeout: Boolean = true
    ): Socket {
        val isLanTarget = LanIpResolver.isPrivateLanIp(host)
        val lanNets = if (isLanTarget) findPhysicalLanNetworks(host) else emptyList()
        var primaryError: Throwable? = null

        for (entry in lanNets) {
            val attempt = runCatching {
                val s = entry.network.socketFactory.createSocket()
                s.tcpNoDelay = true
                s.keepAlive = true
                s.soTimeout = 15_000
                s.connect(InetSocketAddress(host, port), timeoutMs)
                s
            }
            if (attempt.isSuccess) return attempt.getOrThrow()
            val err = attempt.exceptionOrNull()
            if (primaryError == null) primaryError = err
            // Port actively refused over physical Wi-Fi -> server is not running on target; fail fast
            if (err is ConnectException && ("ECONNREFUSED" in (err.message ?: "") || "Connection refused" in (err.message ?: ""))) {
                throw err
            }
        }

        if (primaryError != null && !allowFallbackOnTimeout) {
            val msg = primaryError.message.orEmpty()
            val isBindBlocked = primaryError is SecurityException || "EPERM" in msg || "ENETUNREACH" in msg
            if (!isBindBlocked) throw primaryError
        }

        val fallback = runCatching {
            Socket().apply {
                tcpNoDelay = true
                keepAlive = true
                soTimeout = 15_000
                connect(InetSocketAddress(host, port), timeoutMs)
            }
        }
        if (fallback.isSuccess) return fallback.getOrThrow()

        val fbErr = fallback.exceptionOrNull()
        val combined = primaryError ?: fbErr ?: IOException("连接 $host:$port 失败")
        if (primaryError != null && fbErr != null && primaryError !== fbErr) {
            throw IOException("Wi-Fi直连失败(${primaryError.message})；默认路由(${fbErr.message})", primaryError)
        }
        throw combined
    }

    private fun openLanHttpConnection(url: URL): HttpURLConnection {
        val wifiNet = if (LanIpResolver.isPrivateLanIp(url.host)) findBestWifiNetwork(url.host) else null
        if (wifiNet != null) {
            val attempt = runCatching { wifiNet.openConnection(url, Proxy.NO_PROXY) as HttpURLConnection }
            if (attempt.isSuccess) return attempt.getOrThrow()
        }
        return url.openConnection(Proxy.NO_PROXY) as HttpURLConnection
    }

    private data class DiscoveryResult(val target: String?, val detail: String)

    private suspend fun discoverPcServer(): DiscoveryResult = coroutineScope {
        val lanInfo = LanIpResolver.resolveWifiLanInfo(context)
        val localIp = lanInfo?.ip ?: LanIpResolver.primaryLanIp()
        val prefixLen = lanInfo?.prefixLength ?: 24
        val vpnOn = isVpnActive()

        val multicastLock = runCatching {
            wifiManager?.createMulticastLock("MiBandPulse::LanDiscovery")?.apply {
                setReferenceCounted(false)
                acquire()
            }
        }.getOrNull()

        try {
            // 1. Run fast check on existing target + multi-burst UDP 3031 discovery in parallel
            val savedHp = parseHostPort(_target.value)
            val savedCheck = async(Dispatchers.IO) {
                if (savedHp != null && probeHealthEndpoint(savedHp.first, savedHp.second, timeoutMs = 450)) {
                    "${savedHp.first}:${savedHp.second}"
                } else {
                    null
                }
            }
            val udpCheck = async(Dispatchers.IO) {
                runCatching { probeUdpDiscovery(lanInfo) }.getOrNull()
            }

            val udpRes = udpCheck.await()
            if (udpRes != null) {
                savedCheck.cancel()
                return@coroutineScope DiscoveryResult(udpRes, "UDP 3031 秒级发现")
            }
            val savedRes = savedCheck.await()
            if (savedRes != null) {
                return@coroutineScope DiscoveryResult(savedRes, "已保存地址连通")
            }

            // 2. Fallback fast bounded-parallel raw TCP:3030 SYN scan + /api/health verification
            val prefixes = LanIpResolver.candidateScanPrefixes(localIp, prefixLen, lanInfo?.gatewayIp)
            if (prefixes.isEmpty()) {
                val vpnTip = if (vpnOn) "（检测到 VPN/Clash 已开启，请开启「绕过局域网」）" else ""
                return@coroutineScope DiscoveryResult(
                    null,
                    "未检测到手机 Wi-Fi 局域网 IP：请确认手机已连接路由器 Wi-Fi 而非仅使用流量$vpnTip"
                )
            }

            val tcpMatch = scanPrefixesForHealth(prefixes, localIp)
            if (tcpMatch != null) {
                return@coroutineScope DiscoveryResult(tcpMatch, "局域网 TCP 3030 扫描发现")
            }

            val subnetText = prefixes.joinToString(", ") { "$it.*" }
            val vpnHint = if (vpnOn) "；当前检测到 VPN/Clash 运行中，请确认开启「绕过私有网络/局域网」" else ""
            DiscoveryResult(
                null,
                "在 $subnetText 未搜到电脑 3030 服务（本机 $localIp，UDP 3031 无应答且 TCP 扫描无响应）。请确认电脑中继已启动、同路由器且未开 Wi-Fi AP 隔离$vpnHint"
            )
        } finally {
            runCatching { if (multicastLock?.isHeld == true) multicastLock.release() }
        }
    }

    private suspend fun scanPrefixesForHealth(prefixes: List<String>, selfIp: String): String? = coroutineScope {
        val selfOctet = selfIp.substringAfterLast('.').toIntOrNull()
        val selfPrefix = selfIp.substringBeforeLast('.', "")
        val orderedLastOctets = buildList {
            for (o in 2..254) add(o)
            add(1)
        }
        val targets = buildList {
            for (p in prefixes) {
                for (last in orderedLastOctets) {
                    if (p == selfPrefix && last == selfOctet) continue
                    add("$p.$last")
                }
            }
        }

        val found = CompletableDeferred<String?>()
        val sem = Semaphore(64)
        val scanJob = launch {
            for (ip in targets) {
                if (!isActive || found.isCompleted) break
                launch(Dispatchers.IO) {
                    sem.withPermit {
                        if (!isActive || found.isCompleted) return@withPermit
                        if (probeTcpPort(ip, DEFAULT_PC_PORT, 350) && probeHealthEndpoint(ip, DEFAULT_PC_PORT, 750)) {
                            found.complete("$ip:$DEFAULT_PC_PORT")
                        }
                    }
                }
            }
        }
        val matched = withTimeoutOrNull(4_500L) {
            scanJob.invokeOnCompletion {
                if (!found.isCompleted) found.complete(null)
            }
            found.await()
        }
        scanJob.cancel()
        matched
    }

    private fun probeUdpDiscovery(lanInfo: LanIpResolver.LanNetworkInfo?): String? {
        val wifiNet = findBestWifiNetwork(lanInfo?.ip)
        val localIp = lanInfo?.ip ?: LanIpResolver.primaryLanIp()
        val prefixLen = lanInfo?.prefixLength ?: 24
        val sock = DatagramSocket().apply { soTimeout = 280 }
        try {
            if (wifiNet != null) {
                runCatching { wifiNet.bindSocket(sock) }
            }
            sock.broadcast = true
            val query = "MIBAND_DISCOVER".toByteArray(StandardCharsets.UTF_8)
            val targets = LinkedHashSet<String>().apply {
                add("255.255.255.255")
                lanInfo?.broadcastIp?.let { add(it) }
                val p24 = localIp.substringBeforeLast('.', "")
                if (p24.isNotBlank() && localIp != "127.0.0.1") add("$p24.255")
                parseHostPort(_target.value)?.first?.let { savedHost ->
                    if (LanIpResolver.isPrivateLanIp(savedHost)) add(savedHost)
                }
            }

            val deadline = System.currentTimeMillis() + 1_150L
            for (burst in 0 until 3) {
                for (t in targets) {
                    runCatching {
                        sock.send(DatagramPacket(query, query.size, InetAddress.getByName(t), DISCOVERY_UDP_PORT))
                    }
                }
                val windowEnd = minOf(deadline, System.currentTimeMillis() + 360L)
                while (System.currentTimeMillis() < windowEnd) {
                    val buf = ByteArray(1024)
                    val resp = DatagramPacket(buf, buf.size)
                    val received = runCatching {
                        sock.receive(resp)
                        true
                    }.getOrDefault(false)
                    if (!received) break

                    val text = String(resp.data, 0, resp.length, StandardCharsets.UTF_8)
                    val parsed = extractDiscoveryCandidates(
                        jsonText = text,
                        senderIp = resp.address?.hostAddress,
                        phoneLanIp = localIp,
                        phonePrefixLen = prefixLen
                    ) ?: continue

                    val (port, candidateIps) = parsed
                    for (ip in candidateIps) {
                        if (probeTcpPort(ip, port, 420) && probeHealthEndpoint(ip, port, 650)) {
                            return "$ip:$port"
                        }
                    }
                }
                if (burst < 2 && System.currentTimeMillis() + 120L < deadline) {
                    runCatching { Thread.sleep(100L) }
                }
            }
            return null
        } finally {
            runCatching { sock.close() }
        }
    }

    private fun probeTcpPort(host: String, port: Int, timeoutMs: Int): Boolean {
        return runCatching {
            val s = connectBypassingVpnIfPossible(host, port, timeoutMs, allowFallbackOnTimeout = false)
            runCatching { s.close() }
            true
        }.getOrDefault(false)
    }

    private fun probeHealthEndpoint(ip: String, port: Int, timeoutMs: Int = 800): Boolean {
        return runCatching {
            val conn = openLanHttpConnection(URL("http://$ip:$port/api/health")).apply {
                connectTimeout = timeoutMs
                readTimeout = timeoutMs
                requestMethod = "GET"
                setRequestProperty("Connection", "close")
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
}
