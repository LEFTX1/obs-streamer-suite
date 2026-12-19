package com.miband.pulse.net

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import java.net.Inet4Address
import java.net.NetworkInterface

object LanIpResolver {
    private val IGNORED_IFACE_PREFIXES = listOf(
        "tun", "tap", "ppp", "wg", "utun", "clash", "mihomo", "radmin",
        "rmnet", "ccmni", "pdp", "wwan", "v4-", "dummy", "sit", "ip6tnl", "lo"
    )

    data class LanNetworkInfo(
        val ip: String,
        val prefixLength: Int,
        val broadcastIp: String?,
        val gatewayIp: String?,
        val interfaceName: String
    )

    fun isVirtualOrFakeIp(host: String): Boolean {
        if (host.isBlank() ||
            host.startsWith("127.") ||
            host.startsWith("169.254.") ||
            host.startsWith("198.18.") ||
            host.startsWith("198.19.") ||
            host.startsWith("26.")
        ) {
            return true
        }
        if (host.startsWith("100.")) {
            val second = host.substringAfter("100.").substringBefore('.').toIntOrNull()
            if (second != null && second in 64..127) return true
        }
        return false
    }

    fun isPrivateLanIp(host: String): Boolean {
        if (host == "127.0.0.1") return true
        if (host.startsWith("192.168.") || host.startsWith("10.")) return true
        val parts = host.split('.')
        if (parts.size == 4 && parts[0] == "172") {
            val second = parts[1].toIntOrNull() ?: return false
            if (second in 16..31) return true
        }
        return false
    }

    fun isIgnoredInterfaceName(rawName: String?): Boolean {
        val name = rawName.orEmpty().lowercase()
        if (name.isBlank()) return false
        return IGNORED_IFACE_PREFIXES.any { name.startsWith(it) }
    }

    fun ipv4ToInt(ip: String): Int? {
        val parts = ip.trim().split('.')
        if (parts.size != 4) return null
        var acc = 0
        for (part in parts) {
            val v = part.toIntOrNull() ?: return null
            if (v !in 0..255) return null
            acc = (acc shl 8) or v
        }
        return acc
    }

    fun intToIpv4(value: Int): String {
        return "${(value ushr 24) and 0xFF}.${(value ushr 16) and 0xFF}.${(value ushr 8) and 0xFF}.${value and 0xFF}"
    }

    fun computeSubnetBroadcast(ip: String, prefixLength: Int): String? {
        val addrInt = ipv4ToInt(ip) ?: return null
        val clamped = prefixLength.coerceIn(8, 30)
        val mask = (-1) shl (32 - clamped)
        val bcast = addrInt or mask.inv()
        return intToIpv4(bcast)
    }

    fun isSameSubnet(ipA: String, ipB: String, prefixLength: Int): Boolean {
        val a = ipv4ToInt(ipA) ?: return false
        val b = ipv4ToInt(ipB) ?: return false
        val clamped = prefixLength.coerceIn(8, 32)
        val mask = if (clamped == 32) -1 else (-1) shl (32 - clamped)
        return (a and mask) == (b and mask)
    }

    /**
     * Builds ordered /24 prefixes to scan when UDP discovery is blocked by router/AP isolation.
     * Prioritizes the phone's own /24, then up to 2 adjacent /24s for /22-/23 subnets, plus gateway /24.
     */
    fun candidateScanPrefixes(ip: String, prefixLength: Int = 24, gatewayIp: String? = null): List<String> {
        val out = LinkedHashSet<String>()
        val ownPrefix = ip.substringBeforeLast('.', "")
        if (ownPrefix.isNotBlank() && ip != "127.0.0.1" && !isVirtualOrFakeIp(ip)) {
            out += ownPrefix
            if (prefixLength in 16..23) {
                val addrInt = ipv4ToInt(ip)
                if (addrInt != null) {
                    val mask = (-1) shl (32 - prefixLength)
                    val netStart = addrInt and mask
                    val ownThird = (addrInt ushr 8) and 0xFF
                    val a = (addrInt ushr 24) and 0xFF
                    val b = (addrInt ushr 16) and 0xFF
                    val startThird = (netStart ushr 8) and 0xFF
                    val endThird = ((netStart or mask.inv()) ushr 8) and 0xFF
                    for (delta in listOf(-1, 1, -2, 2)) {
                        val t = ownThird + delta
                        if (t in startThird..endThird) {
                            out += "$a.$b.$t"
                        }
                        if (out.size >= 4) break
                    }
                }
            }
        }
        val gwPrefix = gatewayIp?.substringBeforeLast('.', "")
        if (!gwPrefix.isNullOrBlank() && !isVirtualOrFakeIp(gatewayIp) && out.size < 4) {
            out += gwPrefix
        }
        return out.toList()
    }

    /**
     * Uses Android ConnectivityManager + LinkProperties to obtain exact physical Wi-Fi / Ethernet IPv4,
     * prefix length, subnet broadcast, and default gateway, avoiding cellular or VPN TUN interfaces.
     */
    fun resolveWifiLanInfo(context: Context): LanNetworkInfo? {
        val cm = context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return null
        @Suppress("DEPRECATION")
        val networks = runCatching { cm.allNetworks }.getOrNull() ?: return null
        val candidates = mutableListOf<Pair<Int, LanNetworkInfo>>()
        for (net in networks) {
            val caps = runCatching { cm.getNetworkCapabilities(net) }.getOrNull() ?: continue
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) continue
            val isWifi = caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
            val isEth = caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
            if (!isWifi && !isEth) continue

            val lp = runCatching { cm.getLinkProperties(net) }.getOrNull() ?: continue
            val ifaceName = lp.interfaceName.orEmpty()
            if (isIgnoredInterfaceName(ifaceName)) continue

            val gatewayIp = lp.routes.firstOrNull { route ->
                route.isDefaultRoute && route.gateway is Inet4Address
            }?.gateway?.hostAddress

            for (la in lp.linkAddresses) {
                val addr = la.address
                if (addr is Inet4Address && !addr.isLoopbackAddress && !addr.isLinkLocalAddress) {
                    val host = addr.hostAddress ?: continue
                    if (isVirtualOrFakeIp(host)) continue
                    val prefix = la.prefixLength.takeIf { it in 8..32 } ?: 24
                    val bcast = computeSubnetBroadcast(host, prefix)
                    val score = (if (isWifi) 0 else 10) + (if (isPrivateLanIp(host)) 0 else 5)
                    candidates += score to LanNetworkInfo(
                        ip = host,
                        prefixLength = prefix,
                        broadcastIp = bcast,
                        gatewayIp = gatewayIp,
                        interfaceName = ifaceName
                    )
                }
            }
        }
        return candidates.minByOrNull { it.first }?.second
    }

    /**
     * Resolves candidate physical LAN IPv4 addresses on the phone, prioritizing Wi-Fi (wlan*)
     * and filtering out Clash/VPN tunnel and cellular (rmnet/ccmni) interfaces.
     */
    fun getLanIpv4Addresses(): List<String> {
        val prioritized = mutableListOf<Pair<Int, String>>()
        val interfaces = runCatching { NetworkInterface.getNetworkInterfaces() }.getOrNull() ?: return emptyList()
        while (interfaces.hasMoreElements()) {
            val nif = interfaces.nextElement()
            val up = runCatching { nif.isUp && !nif.isLoopback && !nif.isVirtual }.getOrDefault(false)
            if (!up) continue

            val name = nif.name.orEmpty().lowercase()
            if (isIgnoredInterfaceName(name)) continue

            val addrs = nif.inetAddresses
            while (addrs.hasMoreElements()) {
                val addr = addrs.nextElement()
                if (addr is Inet4Address && !addr.isLoopbackAddress && !addr.isLinkLocalAddress) {
                    val host = addr.hostAddress ?: continue
                    if (isVirtualOrFakeIp(host)) continue
                    val score = when {
                        name.startsWith("wlan") || name.startsWith("wifi") -> 0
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
