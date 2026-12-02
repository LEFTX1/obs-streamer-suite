package com.miband.pulse.server

import com.miband.pulse.model.BleConnectionState
import com.miband.pulse.model.OverlayStyle
import com.miband.pulse.model.PulseJson
import com.miband.pulse.model.PulseSnapshot
import com.miband.pulse.model.num
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import java.io.BufferedReader
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.io.InputStreamReader
import java.net.HttpURLConnection
import java.net.Socket
import java.net.URL
import java.nio.charset.StandardCharsets
import java.util.concurrent.Callable
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

class LanRelayServerTest {

    private lateinit var snapshotFlow: MutableStateFlow<PulseSnapshot>
    private lateinit var snapshotEvents: MutableSharedFlow<PulseSnapshot>
    private lateinit var styleFlow: MutableStateFlow<OverlayStyle>
    private lateinit var server: LanRelayServer
    private var port: Int = 0
    private var mockCommandReceived: Pair<Boolean?, Int?>? = null

    private val templateHtml = """
        <!DOCTYPE html>
        <html>
        <head><!--PULSE_CONFIG--></head>
        <body>MiBand Pulse</body>
        </html>
    """.trimIndent()

    @Before
    fun setUp() {
        mockCommandReceived = null
        styleFlow = MutableStateFlow(OverlayStyle())
        snapshotEvents = MutableSharedFlow(replay = 1, extraBufferCapacity = 64)
        snapshotFlow = MutableStateFlow(
            PulseSnapshot(
                bpm = 82,
                sensorContact = true,
                connected = true,
                stale = false,
                mockMode = false,
                bleState = BleConnectionState.CONNECTED,
                deviceName = "Xiaomi Smart Band 9 Pro",
                deviceAddress = "AA:BB:CC:DD:EE:FF",
                rrIntervalsMs = listOf(732),
                seq = 1L,
                timestampMs = 1_700_000_000_000L
            )
        )
        server = LanRelayServer(
            snapshotFlow = snapshotFlow,
            snapshotEvents = snapshotEvents,
            overlayHtmlProvider = { templateHtml },
            styleFlow = styleFlow,
            onStyleUpdate = { styleFlow.value = it },
            onMockCommand = { enable, bpm -> mockCommandReceived = enable to bpm }
        )
        val started = server.start(0)
        assertTrue("Server should bind ephemeral port", started)
        assertTrue(server.isRunning.value)
        port = server.boundPort.value
        assertTrue("Bound port must be > 0", port > 0)
    }

    @After
    fun tearDown() {
        server.stop()
        assertFalse(server.isRunning.value)
    }

    @Test
    fun `root endpoint serves overlay html with injected host config`() {
        val conn = (URL("http://127.0.0.1:$port/").openConnection() as HttpURLConnection).apply {
            connectTimeout = 3_000
            readTimeout = 3_000
        }
        assertEquals(200, conn.responseCode)
        assertEquals("text/html; charset=utf-8", conn.contentType)
        assertTrue(conn.getHeaderField("Cache-Control").contains("no-store"))
        assertEquals("*", conn.getHeaderField("Access-Control-Allow-Origin"))

        val body = conn.inputStream.bufferedReader(StandardCharsets.UTF_8).use { it.readText() }
        assertFalse("Marker should be replaced", body.contains("<!--PULSE_CONFIG-->"))
        assertTrue(body.contains("window.__PULSE_CONFIG__="))
        assertTrue(body.contains("ws://127.0.0.1:$port/ws"))
        assertTrue(body.contains("MiBand Pulse"))
        conn.disconnect()
    }

    @Test
    fun `heartrate json jsonp health mock and 404 endpoints behave as specified`() {
        val hrBody = httpGet("/heartrate")
        assertTrue(hrBody.contains("\"bpm\":82"))
        assertTrue(hrBody.contains("\"heart_rate\":82"))
        assertTrue(hrBody.contains("\"connected\":true"))
        assertTrue(hrBody.contains("\"seq\":1"))

        val apiHrBody = httpGet("/api/hr")
        assertEquals(hrBody, apiHrBody)

        val simpleJson = httpGet("/json")
        assertTrue(simpleJson.contains("\"bpm\":82"))
        assertTrue(simpleJson.contains("\"measured_at\":\"2023-11-14T22:13:20Z\""))

        val jsonpDefault = httpGet("/heartrate.js")
        assertTrue(jsonpDefault.startsWith("window[\"__pulseJsonp\"]&&window[\"__pulseJsonp\"]("))
        assertTrue(jsonpDefault.contains("\"bpm\":82"))

        val jsonpCustom = httpGet("/heartrate.js?callback=obsCb_1")
        assertTrue(jsonpCustom.startsWith("window[\"obsCb_1\"]&&window[\"obsCb_1\"]("))

        // Unsafe callback name should fall back to __pulseJsonp
        val jsonpSanitized = httpGet("/heartrate.js?callback=alert(1)")
        assertTrue(jsonpSanitized.startsWith("window[\"__pulseJsonp\"]&&window[\"__pulseJsonp\"]("))

        val healthBody = httpGet("/api/health")
        assertTrue(healthBody.contains("\"ok\":true"))
        assertTrue(healthBody.contains("\"bpm\":82"))

        val mockBody = httpGet("/api/mock?enable=1&bpm=118")
        assertEquals(true to 118, mockCommandReceived)
        assertTrue(mockBody.contains("\"bpm\":82"))

        val conn404 = (URL("http://127.0.0.1:$port/does-not-exist").openConnection() as HttpURLConnection)
        assertEquals(404, conn404.responseCode)
        conn404.disconnect()
    }

    @Test
    fun `heartrate wait=1 blocks until snapshot seq increments`() {
        val executor = Executors.newSingleThreadExecutor()
        try {
            val future = executor.submit(Callable {
                httpGet("/heartrate?wait=1", readTimeoutMs = 5_000)
            })

            Thread.sleep(150)
            emitSnapshot(
                snapshotFlow.value.copy(
                    bpm = 124,
                    seq = 2L,
                    timestampMs = 1_700_000_001_000L
                )
            )

            val response = future.get(4, TimeUnit.SECONDS)
            assertTrue("Expected updated BPM in long-poll response: $response", response.contains("\"bpm\":124"))
            assertTrue(response.contains("\"seq\":2"))
        } finally {
            executor.shutdownNow()
        }
    }

    @Test
    fun `events endpoint streams initial and updated SSE frames`() {
        Socket("127.0.0.1", port).use { socket ->
            socket.soTimeout = 5_000
            val out = socket.getOutputStream()
            out.write(
                ("GET /events HTTP/1.1\r\n" +
                    "Host: 127.0.0.1:$port\r\n" +
                    "Accept: text/event-stream\r\n\r\n").toByteArray(StandardCharsets.US_ASCII)
            )
            out.flush()

            val reader = BufferedReader(InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8))
            val statusLine = reader.readLine()
            assertEquals("HTTP/1.1 200 OK", statusLine)

            val headers = mutableListOf<String>()
            while (true) {
                val line = reader.readLine() ?: break
                if (line.isEmpty()) break
                headers += line
            }
            assertTrue(headers.any { it.equals("Content-Type: text/event-stream; charset=utf-8", ignoreCase = true) })

            val initialEvent = reader.readLine()
            assertTrue("Expected initial SSE data line, got: $initialEvent", initialEvent.startsWith("data: "))
            assertTrue(initialEvent.contains("\"bpm\":82"))
            assertEquals("", reader.readLine()) // SSE blank line separator
            assertEquals(1, server.viewerCount.value)

            emitSnapshot(snapshotFlow.value.copy(bpm = 136, seq = 2L))
            val pushedEvent = reader.readLine()
            assertTrue("Expected pushed SSE data line, got: $pushedEvent", pushedEvent.startsWith("data: "))
            assertTrue(pushedEvent.contains("\"bpm\":136"))
        }
    }

    @Test
    fun `websocket endpoint completes RFC 6455 handshake streams updates and handles ping close`() {
        Socket("127.0.0.1", port).use { socket ->
            socket.soTimeout = 5_000
            val input = socket.getInputStream()
            val out = socket.getOutputStream()

            val clientKey = "dGhlIHNhbXBsZSBub25jZQ=="
            val expectedAccept = "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
            val request = "GET /ws HTTP/1.1\r\n" +
                "Host: 127.0.0.1:$port\r\n" +
                "Upgrade: websocket\r\n" +
                "Connection: Upgrade\r\n" +
                "Sec-WebSocket-Key: $clientKey\r\n" +
                "Sec-WebSocket-Version: 13\r\n\r\n"
            out.write(request.toByteArray(StandardCharsets.US_ASCII))
            out.flush()

            val headerText = readHttpHeaderBlock(input)
            assertTrue("Expected 101 Switching Protocols, got:\n$headerText", headerText.startsWith("HTTP/1.1 101"))
            assertTrue(headerText.contains("Sec-WebSocket-Accept: $expectedAccept"))

            // 1. Immediate initial snapshot + initial style frames
            val initialFrame = WebSocketFrameCodec.readFrame(input)
            assertEquals(WebSocketFrameCodec.OPCODE_TEXT, initialFrame.opcode)
            assertTrue(initialFrame.text().contains("\"bpm\":82"))

            val initialStyleFrame = WebSocketFrameCodec.readFrame(input)
            assertEquals(WebSocketFrameCodec.OPCODE_TEXT, initialStyleFrame.opcode)
            assertTrue(initialStyleFrame.text().contains("\"type\":\"style\""))

            waitUntil(2_000) { server.viewerCount.value == 1 }
            assertEquals(1, server.viewerCount.value)

            // 2. Live snapshot push
            emitSnapshot(snapshotFlow.value.copy(bpm = 148, seq = 2L))
            val updateFrame = WebSocketFrameCodec.readFrame(input)
            assertEquals(WebSocketFrameCodec.OPCODE_TEXT, updateFrame.opcode)
            assertTrue(updateFrame.text().contains("\"bpm\":148"))
            assertTrue(updateFrame.text().contains("\"seq\":2"))

            // 3. Bidirectional style sync from client -> server updates styleFlow
            val styleMsg = "{\"type\":\"style\",\"style\":{\"theme\":\"cyber\",\"scale\":120}}".toByteArray(StandardCharsets.UTF_8)
            out.write(maskedClientFrame(WebSocketFrameCodec.OPCODE_TEXT, styleMsg))
            out.flush()
            waitUntil(2_000) { styleFlow.value.theme == "cyber" }
            assertEquals("cyber", styleFlow.value.theme)
            assertEquals(120, styleFlow.value.scale)
            val echoedStyleFrame = WebSocketFrameCodec.readFrame(input)
            assertTrue(echoedStyleFrame.text().contains("\"theme\":\"cyber\""))

            // 4. Masked client PING -> server PONG
            out.write(maskedClientFrame(WebSocketFrameCodec.OPCODE_PING, "hb".toByteArray(StandardCharsets.UTF_8)))
            out.flush()
            val pongFrame = WebSocketFrameCodec.readFrame(input)
            assertEquals(WebSocketFrameCodec.OPCODE_PONG, pongFrame.opcode)
            assertEquals("hb", pongFrame.text())

            // 5. Masked client CLOSE -> server CLOSE and viewerCount cleanup
            out.write(maskedClientFrame(WebSocketFrameCodec.OPCODE_CLOSE, ByteArray(0)))
            out.flush()
            val closeFrame = WebSocketFrameCodec.readFrame(input)
            assertEquals(WebSocketFrameCodec.OPCODE_CLOSE, closeFrame.opcode)
        }

        waitUntil(2_000) { server.viewerCount.value == 0 }
        assertEquals(0, server.viewerCount.value)
    }

    @Test
    fun `style endpoint supports get and post updates`() {
        val getInitial = httpGet("/api/style")
        assertTrue(getInitial.contains("\"theme\":\"neon\""))

        val conn = (URL("http://127.0.0.1:$port/api/style").openConnection() as HttpURLConnection).apply {
            requestMethod = "POST"
            doOutput = true
            setRequestProperty("Content-Type", "application/json")
        }
        conn.outputStream.use { it.write("{\"theme\":\"ecg\",\"fontSize\":80}".toByteArray(StandardCharsets.UTF_8)) }
        assertEquals(200, conn.responseCode)
        val postBody = conn.inputStream.bufferedReader(StandardCharsets.UTF_8).use { it.readText() }
        conn.disconnect()
        assertTrue(postBody.contains("\"theme\":\"ecg\""))
        assertEquals("ecg", styleFlow.value.theme)
        assertEquals(80, styleFlow.value.fontSize)
    }

    @Test
    fun `lossless shared event stream delivers rapid burst frames without dropping any seq`() {
        Socket("127.0.0.1", port).use { socket ->
            socket.soTimeout = 5_000
            val input = socket.getInputStream()
            val out = socket.getOutputStream()

            val clientKey = "dGhlIHNhbXBsZSBub25jZQ=="
            val request = "GET /ws HTTP/1.1\r\n" +
                "Host: 127.0.0.1:$port\r\n" +
                "Upgrade: websocket\r\n" +
                "Connection: Upgrade\r\n" +
                "Sec-WebSocket-Key: $clientKey\r\n" +
                "Sec-WebSocket-Version: 13\r\n\r\n"
            out.write(request.toByteArray(StandardCharsets.US_ASCII))
            out.flush()

            val headerText = readHttpHeaderBlock(input)
            assertTrue(headerText.startsWith("HTTP/1.1 101"))

            // Consume initial snapshot (seq=1) and initial style frame
            val initialFrame = WebSocketFrameCodec.readFrame(input)
            assertTrue(initialFrame.text().contains("\"seq\":1"))
            WebSocketFrameCodec.readFrame(input)

            waitUntil(2_000) { server.viewerCount.value == 1 && snapshotEvents.subscriptionCount.value >= 1 }
            assertEquals(1, snapshotEvents.subscriptionCount.value)

            // Emit rapid burst seq=2..15 with zero delay to simulate dense BLE notifications
            for (seq in 2..15) {
                val snap = snapshotFlow.value.copy(bpm = 70 + seq, seq = seq.toLong())
                emitSnapshot(snap)
            }

            val receivedSeqs = mutableListOf<Long>()
            while (receivedSeqs.size < 14) {
                val frame = WebSocketFrameCodec.readFrame(input)
                if (frame.opcode == WebSocketFrameCodec.OPCODE_PING) {
                    out.write(maskedClientFrame(WebSocketFrameCodec.OPCODE_PONG, frame.payload))
                    out.flush()
                    continue
                }
                assertEquals(WebSocketFrameCodec.OPCODE_TEXT, frame.opcode)
                val obj = PulseJson.parseObject(frame.text())
                if (obj != null && obj.containsKey("seq")) {
                    receivedSeqs.add(obj.num("seq", -1L))
                }
            }
            assertEquals((2L..15L).toList(), receivedSeqs)

            // Long-poll after=1 should return immediately when seq > 1
            val startMs = System.currentTimeMillis()
            val afterBody = httpGet("/heartrate?wait=1&after=1", readTimeoutMs = 1_500)
            val elapsedMs = System.currentTimeMillis() - startMs
            assertTrue("Expected immediate long-poll return, took ${elapsedMs}ms", elapsedMs < 1_000)
            val afterObj = PulseJson.parseObject(afterBody)
            assertEquals(15L, afterObj?.num("seq", -1L))

            out.write(maskedClientFrame(WebSocketFrameCodec.OPCODE_CLOSE, ByteArray(0)))
            out.flush()
            WebSocketFrameCodec.readFrame(input)
        }
    }

    private fun emitSnapshot(snap: PulseSnapshot) {
        snapshotFlow.value = snap
        assertTrue("SharedFlow buffer should accept seq=${snap.seq}", snapshotEvents.tryEmit(snap))
    }

    private fun httpGet(path: String, readTimeoutMs: Int = 3_000): String {
        val conn = (URL("http://127.0.0.1:$port$path").openConnection() as HttpURLConnection).apply {
            connectTimeout = 3_000
            readTimeout = readTimeoutMs
        }
        try {
            assertEquals(200, conn.responseCode)
            return conn.inputStream.bufferedReader(StandardCharsets.UTF_8).use { it.readText() }
        } finally {
            conn.disconnect()
        }
    }

    private fun readHttpHeaderBlock(input: InputStream): String {
        val buf = ByteArrayOutputStream()
        var state = 0
        while (true) {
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

    private fun maskedClientFrame(opcode: Int, payload: ByteArray): ByteArray {
        val mask = byteArrayOf(0x12, 0x34, 0x56, 0x78)
        val out = ByteArrayOutputStream()
        out.write(0x80 or (opcode and 0x0F))
        out.write(0x80 or payload.size)
        out.write(mask)
        for (i in payload.indices) {
            out.write((payload[i].toInt() xor mask[i % 4].toInt()) and 0xFF)
        }
        return out.toByteArray()
    }

    private fun waitUntil(timeoutMs: Long, condition: () -> Boolean) {
        val deadline = System.currentTimeMillis() + timeoutMs
        while (System.currentTimeMillis() < deadline) {
            if (condition()) return
            Thread.sleep(20)
        }
    }
}
