package com.miband.pulse.update

import com.sun.net.httpserver.HttpServer
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.InetSocketAddress
import java.nio.charset.StandardCharsets

class AppUpdaterTest {

    @Test
    fun `parseManifestJson decodes mirrors sha256 and releaseHistory`() {
        val raw = """
            {
              "versionCode": 5,
              "versionName": "1.4.0",
              "forceUpdate": true,
              "sha256": "ABCDEF0123456789",
              "repoUrl": "https://github.com/LEFTX1/miband-obs-live",
              "changelog": "最新更新",
              "releaseHistory": [
                { "versionCode": 5, "versionName": "1.4.0", "notes": "支持双向推流" },
                { "versionCode": 4, "versionName": "1.3.0", "notes": "修复广播提前开启适配" },
                { "versionCode": 2, "versionName": "1.1.0", "notes": "初版云更新" }
              ],
              "apkMirrors": [
                "https://ghfast.top/https://example.com/app.apk",
                "https://example.com/app.apk"
              ],
              "fallbackPageUrl": "https://github.com/LEFTX1/miband-obs-live/releases"
            }
        """.trimIndent()

        val manifest = AppUpdater.parseManifestJson(raw)
        assertEquals(5L, manifest.versionCode)
        assertEquals("1.4.0", manifest.versionName)
        assertTrue(manifest.forceUpdate)
        assertEquals("abcdef0123456789", manifest.sha256)
        assertEquals(2, manifest.apkMirrors.size)
        assertEquals(3, manifest.releaseHistory.size)

        // User jumping from v2 -> v5 gets merged notes for v5 and v4 only (not v2)
        val merged = manifest.buildMergedSummary(currentVersionCode = 2L)
        assertEquals(2, merged.skippedCount)
        assertTrue(merged.mergedChangelog.contains("【v1.4.0】"))
        assertTrue(merged.mergedChangelog.contains("【v1.3.0】"))
        assertFalse(merged.mergedChangelog.contains("【v1.1.0】"))
    }

    @Test
    fun `fetchManifest skips stale cached CDN response and picks highest versionCode`() {
        val cdnServer = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0).apply {
            createContext("/jsdelivr.net/old.json") { ex ->
                val body = """{"versionCode":2,"versionName":"1.1.0","changelog":"old","sha256":"abc","apkMirrors":[],"fallbackPageUrl":""}""".toByteArray(StandardCharsets.UTF_8)
                ex.sendResponseHeaders(200, body.size.toLong())
                ex.responseBody.use { it.write(body) }
            }
            start()
        }
        val liveServer = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0).apply {
            createContext("/live.json") { ex ->
                val body = """{"versionCode":4,"versionName":"1.2.1","changelog":"new","sha256":"def","apkMirrors":[],"fallbackPageUrl":""}""".toByteArray(StandardCharsets.UTF_8)
                ex.sendResponseHeaders(200, body.size.toLong())
                ex.responseBody.use { it.write(body) }
            }
            start()
        }
        try {
            val result = AppUpdater.fetchManifest(
                listOf(
                    "http://127.0.0.1:${cdnServer.address.port}/jsdelivr.net/old.json",
                    "http://127.0.0.1:${liveServer.address.port}/live.json"
                )
            )
            assertTrue(result.isSuccess)
            val manifest = result.getOrThrow()
            assertEquals(4L, manifest.versionCode)
            assertEquals("1.2.1", manifest.versionName)
        } finally {
            cdnServer.stop(0)
            liveServer.stop(0)
        }
    }
}
