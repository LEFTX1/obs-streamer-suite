use serde_json::json;
use std::net::UdpSocket;
use std::sync::atomic::{AtomicBool, AtomicU16, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::Duration;

fn is_ignored_iface(name: &str) -> bool {
    let low = name.to_ascii_lowercase();
    for pat in [
        "loopback",
        "mihomo",
        "clash",
        "meta",
        "wintun",
        "wireguard",
        "radmin",
        "zerotier",
        "tailscale",
        "vethernet",
        "hyper-v",
        "wsl",
        "vmware",
        "vbox",
        "virtualbox",
        "bluetooth",
        "hamachi",
        "npcap",
        "openvpn",
        "nekoray",
        "sing-box",
        "v2ray",
    ] {
        if low.contains(pat) {
            return true;
        }
    }
    // Word-boundary check for tun/tap/wgN/utunN
    for tok in low.split(|c: char| !c.is_ascii_alphanumeric()) {
        if tok == "tun" || tok == "tap" {
            return true;
        }
        if let Some(rest) = tok.strip_prefix("wg") {
            if rest.is_empty() || rest.bytes().all(|b| b.is_ascii_digit()) {
                return true;
            }
        }
        if let Some(rest) = tok.strip_prefix("utun") {
            if rest.is_empty() || rest.bytes().all(|b| b.is_ascii_digit()) {
                return true;
            }
        }
    }
    false
}

fn ip_priority_score(ip: &str, name: &str) -> u8 {
    let low = name.to_ascii_lowercase();
    let iface_bias = if low.contains("以太网") || low.contains("ethernet") || low.contains("wi-fi") || low.contains("wlan") {
        0
    } else {
        1
    };
    let net_bias = if ip.starts_with("192.168.") {
        0
    } else if ip.starts_with("10.") {
        2
    } else {
        4
    };
    net_bias + iface_bias
}

fn is_virtual_ip(ip: &str) -> bool {
    if ip.is_empty()
        || ip.starts_with("127.")
        || ip.starts_with("169.254.")
        || ip.starts_with("198.18.")
        || ip.starts_with("198.19.")
        || ip.starts_with("26.")
    {
        return true;
    }
    if let Some(rest) = ip.strip_prefix("100.") {
        if let Some(second) = rest.split('.').next().and_then(|s| s.parse::<u8>().ok()) {
            if (64..=127).contains(&second) {
                return true;
            }
        }
    }
    false
}

#[cfg(windows)]
pub fn list_physical_ips(with_name: bool) -> Vec<String> {
    use std::ffi::c_void;
    use std::ptr::null_mut;

    const AF_INET: u32 = 2;
    const GAA_FLAG_SKIP_ANYCAST: u32 = 0x0002;
    const GAA_FLAG_SKIP_MULTICAST: u32 = 0x0004;
    const GAA_FLAG_SKIP_DNS_SERVER: u32 = 0x0008;
    const ERROR_BUFFER_OVERFLOW: u32 = 111;
    const IF_OPER_STATUS_UP: u32 = 1;

    #[repr(C)]
    struct SOCKET_ADDRESS {
        lp_sockaddr: *const SOCKADDR_IN,
        i_sockaddr_length: i32,
    }

    #[repr(C)]
    struct SOCKADDR_IN {
        sin_family: u16,
        sin_port: u16,
        sin_addr: [u8; 4],
        sin_zero: [u8; 8],
    }

    #[repr(C)]
    struct IP_ADAPTER_UNICAST_ADDRESS_LH {
        length: u32,
        flags: u32,
        next: *const IP_ADAPTER_UNICAST_ADDRESS_LH,
        address: SOCKET_ADDRESS,
    }

    #[repr(C)]
    struct IP_ADAPTER_ADDRESSES_LH {
        length: u32,
        if_index: u32,
        next: *const IP_ADAPTER_ADDRESSES_LH,
        adapter_name: *const u8,
        first_unicast_address: *const IP_ADAPTER_UNICAST_ADDRESS_LH,
        first_anycast_address: *const c_void,
        first_multicast_address: *const c_void,
        first_dns_server_address: *const c_void,
        dns_suffix: *const u16,
        description: *const u16,
        friendly_name: *const u16,
        physical_address: [u8; 8],
        physical_address_length: u32,
        flags: u32,
        mtu: u32,
        if_type: u32,
        oper_status: u32,
    }

    #[link(name = "iphlpapi")]
    extern "system" {
        fn GetAdaptersAddresses(
            family: u32,
            flags: u32,
            reserved: *mut c_void,
            adapter_addresses: *mut IP_ADAPTER_ADDRESSES_LH,
            size_pointer: *mut u32,
        ) -> u32;
    }

    unsafe fn wstr_to_string(ptr: *const u16) -> String {
        if ptr.is_null() {
            return String::new();
        }
        let mut len = 0usize;
        while *ptr.add(len) != 0 && len < 256 {
            len += 1;
        }
        String::from_utf16_lossy(std::slice::from_raw_parts(ptr, len))
    }

    let mut out = Vec::new();
    let flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    let mut size: u32 = 16384;
    let mut buf = vec![0u8; size as usize];
    let mut rc = unsafe {
        GetAdaptersAddresses(
            AF_INET,
            flags,
            null_mut(),
            buf.as_mut_ptr().cast::<IP_ADAPTER_ADDRESSES_LH>(),
            &mut size,
        )
    };
    if rc == ERROR_BUFFER_OVERFLOW && size > 0 && size <= 1024 * 1024 {
        buf.resize(size as usize, 0);
        rc = unsafe {
            GetAdaptersAddresses(
                AF_INET,
                flags,
                null_mut(),
                buf.as_mut_ptr().cast::<IP_ADAPTER_ADDRESSES_LH>(),
                &mut size,
            )
        };
    }
    if rc != 0 {
        return out;
    }

    let mut candidates: Vec<(u8, String)> = Vec::new();
    let mut cur = buf.as_ptr().cast::<IP_ADAPTER_ADDRESSES_LH>();
    while !cur.is_null() {
        let a = unsafe { &*cur };
        if a.oper_status == IF_OPER_STATUS_UP {
            let fname = unsafe { wstr_to_string(a.friendly_name) };
            let desc = unsafe { wstr_to_string(a.description) };
            if !is_ignored_iface(&fname) && !is_ignored_iface(&desc) {
                let mut u = a.first_unicast_address;
                while !u.is_null() {
                    let ua = unsafe { &*u };
                    if !ua.address.lp_sockaddr.is_null() {
                        let sa = unsafe { &*ua.address.lp_sockaddr };
                        if sa.sin_family == AF_INET as u16 {
                            let ip = format!(
                                "{}.{}.{}.{}",
                                sa.sin_addr[0], sa.sin_addr[1], sa.sin_addr[2], sa.sin_addr[3]
                            );
                            if !is_virtual_ip(&ip) {
                                let score = ip_priority_score(&ip, &fname);
                                let entry = if with_name {
                                    format!("{fname}: {ip}")
                                } else {
                                    ip
                                };
                                candidates.push((score, entry));
                            }
                        }
                    }
                    u = ua.next;
                }
            }
        }
        cur = a.next;
    }
    candidates.sort_by_key(|(score, _)| *score);
    for (_, entry) in candidates {
        if !out.contains(&entry) {
            out.push(entry);
        }
    }
    out
}

#[cfg(not(windows))]
pub fn list_physical_ips(_with_name: bool) -> Vec<String> {
    Vec::new()
}

pub fn sort_ips_for_peer(mut ips: Vec<String>, peer_ip: std::net::IpAddr) -> Vec<String> {
    if let std::net::IpAddr::V4(v4) = peer_ip {
        let oct = v4.octets();
        let p24 = format!("{}.{}.{}.", oct[0], oct[1], oct[2]);
        let p16 = format!("{}.{}.", oct[0], oct[1]);
        ips.sort_by_key(|ip| {
            if ip.starts_with(&p24) {
                0u8
            } else if ip.starts_with(&p16) {
                1u8
            } else {
                2u8
            }
        });
    }
    ips
}

pub fn spawn_udp_discovery(
    discovery_port: u16,
    http_port: Arc<AtomicU16>,
    stop: Arc<AtomicBool>,
) {
    let _ = thread::Builder::new()
        .name("udp-discovery".into())
        .spawn(move || {
            let Ok(sock) = UdpSocket::bind(("0.0.0.0", discovery_port)) else {
                return;
            };
            let _ = sock.set_broadcast(true);
            let _ = sock.set_read_timeout(Some(Duration::from_millis(250)));
            println!(
                "UDP Auto-Discovery listening on 0.0.0.0:{discovery_port} (for zero-config phone search)"
            );
            let mut buf = [0u8; 512];
            while !stop.load(Ordering::Relaxed) {
                if let Ok((n, peer)) = sock.recv_from(&mut buf) {
                    if let Ok(s) = std::str::from_utf8(&buf[..n]) {
                        let trimmed = s.trim();
                        if trimmed == "MIBAND_DISCOVER" || trimmed.starts_with("MIBAND_DISCOVER ") {
                            let ips = sort_ips_for_peer(list_physical_ips(false), peer.ip());
                            let payload = json!({
                                "ok": true,
                                "engine": "rust-native",
                                "port": http_port.load(Ordering::Relaxed),
                                "ips": ips
                            })
                            .to_string();
                            let _ = sock.send_to(payload.as_bytes(), peer);
                        }
                    }
                }
            }
        });
}
