package com.miband.pulse.server

import com.miband.pulse.model.OverlayStyle
import com.miband.pulse.model.PulseJson
import com.miband.pulse.model.PulseSnapshot
import com.miband.pulse.model.intVal
import com.miband.pulse.model.str
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.io.OutputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.SocketException
import java.net.URLDecoder
import java.nio.charset.StandardCharsets
import java.time.Instant
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicInteger

/**
 * Embedded HTTP/1.1 + WebSocket (RFC 6455) + SSE + Long-Poll + JSONP server for OBS Browser Sources.
 */
class LanRelayServer(
    private val snapshotFlow: StateFlow<PulseSnapshot>,
    private val overlayHtmlProvider: () -> String,
    private val snapshotEvents: Flow<PulseSnapshot>? = null,
    private val styleFlow: StateFlow<OverlayStyle> = MutableStateFlow(OverlayStyle()),
    private val onStyleUpdate: ((OverlayStyle) -> Unit)? = null,
    private val onMockCommand: ((Boolean?, Int?) -> Unit)? = null,
    private val historyJsonProvider: ((String) -> String)? = null,
    private val historyJsonWindowProvider: ((String, Long?) -> String)? = null,
    private val onClearHistory: (() -> Unit)? = null,
    private val onLog: (String, String, Boolean) -> Unit = { _, _, _ -> }
) {
    private val _isRunning = MutableStateFlow(false)
    val isRunning: StateFlow<Boolean> = _isRunning.asStateFlow()

    private val _boundPort = MutableStateFlow(0)
    val boundPort: StateFlow<Int> = _boundPort.asStateFlow()

    private val _viewerCount = MutableStateFlow(0)
    val viewerCount: StateFlow<Int> = _viewerCount.asStateFlow()

    private val _lastError = MutableStateFlow<String?>(null)
    val lastError: StateFlow<String?> = _lastError.asStateFlow()

    private var scope: CoroutineScope? = null
    private var serverSocket: ServerSocket? = null
    private val activeWsCount = AtomicInteger(0)
    private val activeSseCount = AtomicInteger(0)
    private val activeSockets = CopyOnWriteArrayList<Socket>()

    fun start(port: Int = 3030): Boolean {
        stop()
        return try {
            val ss = ServerSocket().apply {
                reuseAddress = true
                bind(InetSocketAddress(InetAddress.getByName("0.0.0.0"), port))
            }
            val actualPort = ss.localPort
            serverSocket = ss
            _boundPort.value = actualPort
            _lastError.value = null
            _isRunning.value = true

            val newScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
            scope = newScope
            newScope.launch {
                acceptLoop(ss, newScope)
            }
            onLog("Server", "HTTP/WS/SSE server started on port $actualPort", false)
            true
        } catch (e: Exception) {
            _lastError.value = e.message ?: "Failed to bind port $port"
            _isRunning.value = false
            onLog("Server", "Failed to start on port $port: ${e.message}", true)
            false
        }
    }

    fun stop() {
        _isRunning.value = false
        runCatching { serverSocket?.close() }
        serverSocket = null
        activeSockets.forEach { runCatching { it.close() } }
        activeSockets.clear()
        activeWsCount.set(0)
        activeSseCount.set(0)
        _viewerCount.value = 0
        scope?.cancel()
        scope = null
    }

    private suspend fun acceptLoop(ss: ServerSocket, serverScope: CoroutineScope) {
        while (serverScope.isActive && !ss.isClosed) {
            try {
                val client = ss.accept()
                client.tcpNoDelay = true
                client.keepAlive = true
                activeSockets.add(client)
                serverScope.launch {
                    handleClient(client, serverScope)
                }
            } catch (_: SocketException) {
                break
            } catch (e: Exception) {
                if (serverScope.isActive) {
                    onLog("Server", "Accept error: ${e.message}", true)
                }
            }
        }
    }

    private suspend fun handleClient(socket: Socket, serverScope: CoroutineScope) {
        try {
            val input = socket.getInputStream()
            val output = socket.getOutputStream()
            val req = readHttpRequest(input) ?: return

            val upgrade = req.headers["upgrade"]
            if (upgrade.equals("websocket", ignoreCase = true) && req.path == "/ws") {
                handleWebSocket(socket, input, output, req, serverScope)
                return
            }

            if (req.method.equals("OPTIONS", ignoreCase = true)) {
                writeHttpResponse(output, 204, "No Content", "text/plain", ByteArray(0))
                return
            }

            when (req.path) {
                "/", "/obs", "/index.html" -> {
                    val host = req.headers["host"] ?: "127.0.0.1:${_boundPort.value}"
                    val html = injectOverlayConfig(overlayHtmlProvider(), host)
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "text/html; charset=utf-8",
                        html.toByteArray(StandardCharsets.UTF_8),
                        extraHeaders = mapOf("Cache-Control" to "no-cache, no-store, must-revalidate")
                    )
                }

                "/favicon.ico", "/favicon.svg" -> {
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "image/svg+xml; charset=utf-8",
                        PULSE_FAVICON_SVG.toByteArray(StandardCharsets.UTF_8),
                        extraHeaders = mapOf("Cache-Control" to "public, max-age=3600")
                    )
                }

                "/heartrate", "/api/hr" -> {
                    val waitParam = req.query["wait"]
                    val snapshot = if (waitParam == "1" || waitParam == "true") {
                        val afterSeq = req.query["after"]?.toLongOrNull() ?: snapshotFlow.value.seq
                        if (snapshotFlow.value.seq > afterSeq) {
                            snapshotFlow.value
                        } else {
                            withTimeoutOrNull(20_000L) {
                                mergedSnapshotStream().first { it.seq > afterSeq }
                            } ?: snapshotFlow.value
                        }
                    } else {
                        snapshotFlow.value
                    }
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        snapshot.toJson().toByteArray(StandardCharsets.UTF_8)
                    )
                }

                "/json" -> {
                    val snap = snapshotFlow.value
                    val iso = Instant.ofEpochMilli(snap.timestampMs).toString()
                    val json = "{\"bpm\":${snap.bpm},\"measured_at\":\"$iso\"}"
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        json.toByteArray(StandardCharsets.UTF_8)
                    )
                }

                "/heartrate.js" -> {
                    val cb = req.query["callback"]
                        ?.takeIf { it.matches(Regex("[A-Za-z0-9_.]{1,64}")) }
                        ?: "__pulseJsonp"
                    val body = "window[\"$cb\"]&&window[\"$cb\"](${snapshotFlow.value.toJson()});"
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/javascript; charset=utf-8",
                        body.toByteArray(StandardCharsets.UTF_8)
                    )
                }

                "/events" -> {
                    handleSse(socket, output, serverScope)
                }

                "/api/health" -> {
                    val snap = snapshotFlow.value
                    val json = "{\"ok\":true,\"viewers\":${_viewerCount.value},\"bpm\":${snap.bpm},\"connected\":${snap.connected}}"
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        json.toByteArray(StandardCharsets.UTF_8)
                    )
                }

                "/api/mock" -> {
                    val enable = req.query["enable"]?.let { it == "1" || it == "true" }
                    val bpm = req.query["bpm"]?.toIntOrNull()
                    onMockCommand?.invoke(enable, bpm)
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        snapshotFlow.value.toJson().toByteArray(StandardCharsets.UTF_8)
                    )
                }

                "/api/style" -> {
                    if (req.method.equals("POST", ignoreCase = true) && req.body.isNotBlank()) {
                        val parsed = OverlayStyle.fromEnvelopeOrRaw(req.body, styleFlow.value)
                        if (parsed != null) {
                            onStyleUpdate?.invoke(parsed)
                        }
                    }
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        styleFlow.value.toJson().toByteArray(StandardCharsets.UTF_8)
                    )
                }

                "/api/history" -> {
                    if (req.method.equals("DELETE", ignoreCase = true)) {
                        onClearHistory?.invoke()
                    }
                    val range = req.query["range"] ?: "all"
                    val endMs = req.query["end"]?.toLongOrNull()
                    val json = historyJsonWindowProvider?.invoke(range, endMs)
                        ?: historyJsonProvider?.invoke(range)
                        ?: "{\"ok\":true,\"range\":\"all\",\"summary\":{\"count\":0},\"points\":[],\"events\":[]}"
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        json.toByteArray(StandardCharsets.UTF_8),
                        extraHeaders = mapOf("Cache-Control" to "no-store")
                    )
                }

                "/api/history/clear" -> {
                    if (req.method.equals("POST", ignoreCase = true) || req.method.equals("DELETE", ignoreCase = true)) {
                        onClearHistory?.invoke()
                    }
                    writeHttpResponse(
                        output,
                        200,
                        "OK",
                        "application/json; charset=utf-8",
                        "{\"ok\":true}".toByteArray(StandardCharsets.UTF_8),
                        extraHeaders = mapOf("Cache-Control" to "no-store")
                    )
                }

                else -> {
                    writeHttpResponse(
                        output,
                        404,
                        "Not Found",
                        "text/plain; charset=utf-8",
                        "Not Found".toByteArray(StandardCharsets.UTF_8)
                    )
                }
            }
        } catch (_: Exception) {
            // Client disconnected or malformed request
        } finally {
            activeSockets.remove(socket)
            runCatching { socket.close() }
        }
    }

    private suspend fun handleSse(socket: Socket, output: OutputStream, serverScope: CoroutineScope) {
        activeSseCount.incrementAndGet()
        updateViewerCount()
        try {
            val header = buildString {
                append("HTTP/1.1 200 OK\r\n")
                append("Content-Type: text/event-stream; charset=utf-8\r\n")
                append("Cache-Control: no-cache, no-store\r\n")
                append("Connection: keep-alive\r\n")
                append("Access-Control-Allow-Origin: *\r\n")
                append("\r\n")
            }
            output.write(header.toByteArray(StandardCharsets.US_ASCII))
            output.flush()

            var lastSentSeq = -1L
            val stream = mergedSnapshotStream()
            while (serverScope.isActive && !socket.isClosed) {
                val snap = snapshotFlow.value
                if (snap.seq > lastSentSeq) {
                    lastSentSeq = snap.seq
                    val frame = "data: ${snap.toJson()}\n\n"
                    output.write(frame.toByteArray(StandardCharsets.UTF_8))
                    output.flush()
                }
                val nextSnap = withTimeoutOrNull(8_000L) {
                    stream.first { it.seq > lastSentSeq }
                }
                if (nextSnap == null) {
                    output.write(": keepalive\n\n".toByteArray(StandardCharsets.US_ASCII))
                    output.flush()
                } else {
                    lastSentSeq = nextSnap.seq
                    val frame = "data: ${nextSnap.toJson()}\n\n"
                    output.write(frame.toByteArray(StandardCharsets.UTF_8))
                    output.flush()
                }
            }
        } finally {
            activeSseCount.decrementAndGet()
            updateViewerCount()
        }
    }

    private suspend fun handleWebSocket(
        socket: Socket,
        input: InputStream,
        output: OutputStream,
        req: HttpRequest,
        serverScope: CoroutineScope
    ) {
        val wsKey = req.headers["sec-websocket-key"]
        if (wsKey.isNullOrBlank()) {
            writeHttpResponse(output, 400, "Bad Request", "text/plain", "Missing Sec-WebSocket-Key".toByteArray())
            return
        }
        val accept = WebSocketFrameCodec.computeAcceptKey(wsKey)
        val handshake = buildString {
            append("HTTP/1.1 101 Switching Protocols\r\n")
            append("Upgrade: websocket\r\n")
            append("Connection: Upgrade\r\n")
            append("Sec-WebSocket-Accept: ").append(accept).append("\r\n")
            append("\r\n")
        }
        output.write(handshake.toByteArray(StandardCharsets.US_ASCII))
        output.flush()

        val writeLock = Any()
        fun sendFrame(bytes: ByteArray) {
            synchronized(writeLock) {
                output.write(bytes)
                output.flush()
            }
        }

        activeWsCount.incrementAndGet()
        updateViewerCount()
        var pushJob: Job? = null
        var styleJob: Job? = null
        var pingJob: Job? = null
        try {
            // Send immediate snapshot + active style on connect
            val initial = snapshotFlow.value
            sendFrame(WebSocketFrameCodec.encodeText(initial.toJson()))
            val initialStyle = styleFlow.value
            sendFrame(WebSocketFrameCodec.encodeText(initialStyle.toEnvelopeJson()))

            pushJob = serverScope.launch {
                var lastSeq = initial.seq
                mergedSnapshotStream().collect { snap ->
                    if (snap.seq > lastSeq) {
                        lastSeq = snap.seq
                        runCatching { sendFrame(WebSocketFrameCodec.encodeText(snap.toJson())) }
                            .onFailure { runCatching { socket.close() } }
                    }
                }
            }

            styleJob = serverScope.launch {
                var lastStyle = initialStyle
                styleFlow.collect { style ->
                    if (style != lastStyle) {
                        lastStyle = style
                        runCatching { sendFrame(WebSocketFrameCodec.encodeText(style.toEnvelopeJson())) }
                            .onFailure { runCatching { socket.close() } }
                    }
                }
            }

            pingJob = serverScope.launch {
                while (isActive && !socket.isClosed) {
                    delay(5_000L)
                    runCatching { sendFrame(WebSocketFrameCodec.encodePing()) }
                        .onFailure { runCatching { socket.close() } }
                }
            }

            while (serverScope.isActive && !socket.isClosed) {
                val frame = WebSocketFrameCodec.readFrame(input)
                when (frame.opcode) {
                    WebSocketFrameCodec.OPCODE_TEXT -> {
                        handleIncomingWsText(frame.text())
                    }
                    WebSocketFrameCodec.OPCODE_CLOSE -> {
                        runCatching { sendFrame(WebSocketFrameCodec.encodeClose()) }
                        break
                    }
                    WebSocketFrameCodec.OPCODE_PING -> {
                        sendFrame(WebSocketFrameCodec.encodePong(frame.payload))
                    }
                    WebSocketFrameCodec.OPCODE_PONG -> {
                        // alive
                    }
                }
            }
        } finally {
            pushJob?.cancel()
            styleJob?.cancel()
            pingJob?.cancel()
            activeWsCount.decrementAndGet()
            updateViewerCount()
        }
    }

    private fun handleIncomingWsText(rawText: String) {
        val root = runCatching { PulseJson.parseObject(rawText) }.getOrNull() ?: return
        when (root.str("type")) {
            "style" -> {
                val parsed = OverlayStyle.fromEnvelopeOrRaw(rawText, styleFlow.value) ?: return
                if (parsed != styleFlow.value) {
                    onStyleUpdate?.invoke(parsed)
                }
            }
            "command" -> {
                if (root.str("action") == "mock") {
                    val enable = root["enable"] as? Boolean
                    val bpm = if (root["bpm"] is Number) root.intVal("bpm") else null
                    onMockCommand?.invoke(enable, bpm)
                }
            }
        }
    }

    private fun mergedSnapshotStream(): Flow<PulseSnapshot> =
        snapshotEvents ?: snapshotFlow

    private fun updateViewerCount() {
        _viewerCount.value = (activeWsCount.get() + activeSseCount.get()).coerceAtLeast(0)
    }

    private fun injectOverlayConfig(template: String, hostHeader: String): String {
        val safeHost = hostHeader
            .replace("\\", "\\\\")
            .replace("\"", "\\\"")
            .replace("</", "<\\/")
        val injection = "<script>window.__PULSE_CONFIG__={host:\"$safeHost\",wsUrl:\"ws://$safeHost/ws\",sseUrl:\"/events\",pollUrl:\"/heartrate\",jsonpUrl:\"/heartrate.js\"};</script>"
        val marker = "<!--PULSE_CONFIG-->"
        return if (template.contains(marker)) {
            template.replace(marker, injection)
        } else {
            val parts = template.split("<script>", limit = 2)
            if (parts.size == 2) parts[0] + injection + "\n<script>" + parts[1] else injection + template
        }
    }

    private data class HttpRequest(
        val method: String,
        val path: String,
        val query: Map<String, String>,
        val headers: Map<String, String>,
        val body: String = ""
    )

    private fun readHttpRequest(input: InputStream): HttpRequest? {
        val headerBytes = ByteArrayOutputStream(512)
        var state = 0
        while (headerBytes.size() < 16_384) {
            val b = input.read()
            if (b == -1) return null
            headerBytes.write(b)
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
        if (state != 4) return null

        val raw = String(headerBytes.toByteArray(), StandardCharsets.US_ASCII)
        val lines = raw.split("\r\n").filter { it.isNotEmpty() }
        if (lines.isEmpty()) return null

        val requestLine = lines[0].split(' ')
        if (requestLine.size < 2) return null
        val method = requestLine[0].uppercase()
        val rawTarget = requestLine[1]
        val qIdx = rawTarget.indexOf('?')
        val path = if (qIdx >= 0) rawTarget.substring(0, qIdx) else rawTarget
        val queryStr = if (qIdx >= 0) rawTarget.substring(qIdx + 1) else ""
        val query = parseQuery(queryStr)

        val headers = HashMap<String, String>(lines.size)
        for (i in 1 until lines.size) {
            val colon = lines[i].indexOf(':')
            if (colon > 0) {
                val key = lines[i].substring(0, colon).trim().lowercase()
                val value = lines[i].substring(colon + 1).trim()
                headers[key] = value
            }
        }
        val contentLength = (headers["content-length"]?.toIntOrNull() ?: 0).coerceIn(0, 16_384)
        val body = if (contentLength > 0) {
            val buf = ByteArray(contentLength)
            var offset = 0
            while (offset < contentLength) {
                val n = input.read(buf, offset, contentLength - offset)
                if (n == -1) break
                offset += n
            }
            String(buf, 0, offset, StandardCharsets.UTF_8)
        } else {
            ""
        }
        return HttpRequest(method, path, query, headers, body)
    }

    private fun parseQuery(queryStr: String): Map<String, String> {
        if (queryStr.isBlank()) return emptyMap()
        val map = LinkedHashMap<String, String>()
        for (pair in queryStr.split('&')) {
            if (pair.isEmpty()) continue
            val eq = pair.indexOf('=')
            val k = if (eq >= 0) pair.substring(0, eq) else pair
            val v = if (eq >= 0) pair.substring(eq + 1) else ""
            runCatching {
                map[URLDecoder.decode(k, "UTF-8")] = URLDecoder.decode(v, "UTF-8")
            }
        }
        return map
    }

    private fun writeHttpResponse(
        output: OutputStream,
        status: Int,
        reason: String,
        contentType: String,
        body: ByteArray,
        extraHeaders: Map<String, String> = emptyMap()
    ) {
        val header = buildString {
            append("HTTP/1.1 ").append(status).append(' ').append(reason).append("\r\n")
            append("Content-Type: ").append(contentType).append("\r\n")
            append("Content-Length: ").append(body.size).append("\r\n")
            append("Access-Control-Allow-Origin: *\r\n")
            append("Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n")
            append("Access-Control-Allow-Headers: Content-Type\r\n")
            append("Connection: close\r\n")
            extraHeaders.forEach { (k, v) ->
                append(k).append(": ").append(v).append("\r\n")
            }
            append("\r\n")
        }
        output.write(header.toByteArray(StandardCharsets.US_ASCII))
        if (body.isNotEmpty()) {
            output.write(body)
        }
        output.flush()
    }

    companion object {
        private const val PULSE_FAVICON_SVG =
            "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 64 64\" width=\"64\" height=\"64\">" +
                "<rect x=\"2\" y=\"2\" width=\"60\" height=\"60\" rx=\"15\" fill=\"#120912\" stroke=\"#ff3b6b\" stroke-opacity=\"0.48\" stroke-width=\"2\"/>" +
                "<path d=\"M32 51.5C32 51.5 13 39.2 13 25.5C13 18.9 18.2 14 24.4 14C28.1 14 30.7 15.8 32 18.4C33.3 15.8 35.9 14 39.6 14C45.8 14 51 18.9 51 25.5C51 39.2 32 51.5 32 51.5Z\" fill=\"#ff3b6b\"/>" +
                "<path d=\"M12.5 33.5H22.5L27.5 21L33.5 44.5L38.5 29.5L42.5 33.5H51.5\" fill=\"none\" stroke=\"#ffffff\" stroke-width=\"3.6\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>" +
                "</svg>"
    }
}
