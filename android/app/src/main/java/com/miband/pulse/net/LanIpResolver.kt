package com.miband.pulse.net

import java.net.Inet4Address
import java.net.NetworkInterface

object LanIpResolver {
    private val VPN_OR_TUNNEL_PREFIXES = listOf("tun", "tap", "ppp", "wg", "utun", "clash", "mihomo", "radmin")

    /**
     * Resolves candidate physical LAN IPv4 addresses on the phone, prioritizing Wi-Fi (wlan*)
     * and filtering out Clash/VPN tunnel interfaces (tun0, 198.18.*, etc.).
     */
    fun getLanIpv4Addresses(): List<String> {
        val prioritized = mutableListOf<Pair<Int, String>>()
        val interfaces = runCatching { NetworkInterface.getNetworkInterfaces() }.getOrNull() ?: return emptyList()
        while (interfaces.hasMoreElements()) {
            val nif = interfaces.nextElement()
            val up = runCatching { nif.isUp && !nif.isLoopback && !nif.isVirtual }.getOrDefault(false)
            if (!up) continue

            val name = nif.name.orEmpty().lowercase()
            if (VPN_OR_TUNNEL_PREFIXES.any { name.startsWith(it) }) continue

            val addrs = nif.inetAddresses
            while (addrs.hasMoreElements()) {
                val addr = addrs.nextElement()
                if (addr is Inet4Address && !addr.isLoopbackAddress && !addr.isLinkLocalAddress) {
                    val host = addr.hostAddress ?: continue
                    // Skip Clash/Mihomo fake-ip pool (198.18.0.0/15)
                    if (host.startsWith("198.18.") || host.startsWith("198.19.")) continue
                    val score = when {
                        name.startsWith("wlan") -> 0
                        name.startsWith("ap") || name.startsWith("swlan") -> 1
                        name.startsWith("eth") || name.startsWith("rndis") -> 2
                        host.startsWith("192.168.") -> 3
                        host.startsWith("10.") -> 4
                        else -> 5
                    }
                    prioritized.add(score to host)
                }
            }
        }
        return prioritized.sortedBy { it.first }.map { it.second }.distinct()
    }

    fun primaryLanIp(): String = getLanIpv4Addresses().firstOrNull() ?: "127.0.0.1"
}
