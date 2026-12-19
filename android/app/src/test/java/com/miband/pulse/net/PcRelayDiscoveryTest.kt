package com.miband.pulse.net

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.ConnectException

class PcRelayDiscoveryTest {

    @Test
    fun `normalizeTarget and parseHostPort accept URLs, fullwidth punctuation, and bare IPs`() {
        assertEquals("192.168.5.72:3030", PcRelayClient.normalizeTarget("192.168.5.72"))
        assertEquals("192.168.5.72:3030", PcRelayClient.normalizeTarget("http://192.168.5.72:3030/?obs=1"))
        assertEquals("192.168.5.72:3030", PcRelayClient.normalizeTarget("WS://192.168.5.72:3030/ws"))
        assertEquals("192.168.5.72:3030", PcRelayClient.normalizeTarget(" 192。168，5。72：3030 "))
        assertEquals("192.168.5.72:3030", PcRelayClient.normalizeTarget("192.168.5.72:"))
        assertEquals("", PcRelayClient.normalizeTarget("   "))

        assertEquals("192.168.5.72" to 3030, PcRelayClient.parseHostPort("192.168.5.72"))
        assertEquals("192.168.5.72" to 8080, PcRelayClient.parseHostPort("https://192.168.5.72:8080/stage"))
        assertNull(PcRelayClient.parseHostPort(""))
        assertNull(PcRelayClient.parseHostPort(":3030"))
        assertNull(PcRelayClient.parseHostPort("192.168.5.72:99999"))
    }

    @Test
    fun `extractDiscoveryCandidates ignores Radmin virtual senderIp and prioritizes matching LAN IP from ips`() {
        val payload = """{"ok":true,"engine":"rust-native","port":3030,"ips":["10.0.0.8","192.168.5.72"]}"""
        val parsed = PcRelayClient.extractDiscoveryCandidates(
            jsonText = payload,
            senderIp = "26.185.155.246",
            phoneLanIp = "192.168.5.66",
            phonePrefixLen = 24
        )
        assertNotNull(parsed)
        assertEquals(3030, parsed!!.first)
        assertEquals(listOf("192.168.5.72", "10.0.0.8"), parsed.second)
        assertFalse(parsed.second.contains("26.185.155.246"))
    }

    @Test
    fun `LanIpResolver computes subnet broadcast, filters cellular interfaces, and builds scan prefixes`() {
        assertEquals("192.168.5.255", LanIpResolver.computeSubnetBroadcast("192.168.5.66", 24))
        assertEquals("192.168.7.255", LanIpResolver.computeSubnetBroadcast("192.168.6.66", 23))
        assertTrue(LanIpResolver.isSameSubnet("192.168.5.66", "192.168.5.72", 24))
        assertFalse(LanIpResolver.isSameSubnet("192.168.5.66", "192.168.6.72", 24))
        assertTrue(LanIpResolver.isSameSubnet("192.168.4.66", "192.168.5.72", 23))

        assertTrue(LanIpResolver.isIgnoredInterfaceName("rmnet_data0"))
        assertTrue(LanIpResolver.isIgnoredInterfaceName("ccmni1"))
        assertTrue(LanIpResolver.isIgnoredInterfaceName("tun0"))
        assertFalse(LanIpResolver.isIgnoredInterfaceName("wlan0"))

        assertTrue(LanIpResolver.isVirtualOrFakeIp("198.18.0.1"))
        assertTrue(LanIpResolver.isVirtualOrFakeIp("26.185.155.246"))
        assertTrue(LanIpResolver.isVirtualOrFakeIp("100.64.0.5"))
        assertFalse(LanIpResolver.isVirtualOrFakeIp("192.168.5.72"))

        assertEquals(listOf("192.168.5"), LanIpResolver.candidateScanPrefixes("192.168.5.66", 24, "192.168.5.1"))
        val slash23 = LanIpResolver.candidateScanPrefixes("192.168.5.66", 23, "192.168.4.1")
        assertEquals(listOf("192.168.5", "192.168.4"), slash23)
    }

    @Test
    fun `formatClashFriendlyError classifies refused and permission errors clearly`() {
        val refused = PcRelayClient.formatClashFriendlyError(ConnectException("Connection refused"))
        assertTrue(refused.contains("3030"))
        val perm = PcRelayClient.formatClashFriendlyError(RuntimeException("sendto failed: EPERM (Operation not permitted)"))
        assertTrue(perm.contains("Clash"))
    }
}
