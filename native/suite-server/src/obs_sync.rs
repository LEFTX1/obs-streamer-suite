use crate::configs::{atomic_write_file, clamp_num, now_ms, ConfigManager};
use crate::rawinput::InputHub;
use crate::ws::{encode_masked_ws_frame, WsFrameEvent, WsFrameReader};
use base64::Engine;
use ring::digest;
use serde_json::{json, Value};
use std::collections::HashSet;
use std::fs;
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream, ToSocketAddrs};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicU16, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};
use url::Url;

const EMBEDDED_DESIGN_SPEC: &str = include_str!("../../../shared/design-spec.json");

fn design_spec() -> &'static Value {
    static SPEC: OnceLock<Value> = OnceLock::new();
    SPEC.get_or_init(|| serde_json::from_str(EMBEDDED_DESIGN_SPEC).unwrap_or_else(|_| json!({})))
}

fn sanitize_host(raw: &str) -> String {
    let trimmed = raw.trim();
    let stripped = trimmed
        .strip_prefix("ws://")
        .or_else(|| trimmed.strip_prefix("wss://"))
        .or_else(|| trimmed.strip_prefix("WS://"))
        .or_else(|| trimmed.strip_prefix("WSS://"))
        .unwrap_or(trimmed);
    let host = stripped.split('/').next().unwrap_or("");
    if host.is_empty()
        || host.len() > 64
        || !host.bytes().all(|b| {
            b.is_ascii_alphanumeric()
                || matches!(b, b'.' | b'_' | b':' | b'-' | b'[' | b']')
        })
    {
        "127.0.0.1".to_string()
    } else {
        host.to_string()
    }
}

fn is_local_or_lan_host(host_raw: &str) -> bool {
    let h = host_raw.trim().trim_start_matches('[').trim_end_matches(']').to_ascii_lowercase();
    if matches!(h.as_str(), "127.0.0.1" | "localhost" | "::1") {
        return true;
    }
    let parts: Vec<&str> = h.split('.').collect();
    if parts.len() == 4 {
        if let (Ok(a), Ok(b), Ok(_), Ok(_)) = (
            parts[0].parse::<u8>(),
            parts[1].parse::<u8>(),
            parts[2].parse::<u8>(),
            parts[3].parse::<u8>(),
        ) {
            if a == 10 {
                return true;
            }
            if a == 192 && b == 168 {
                return true;
            }
            if a == 172 && (16..=31).contains(&b) {
                return true;
            }
        }
    }
    false
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ObsSourceClass {
    pub widget: &'static str,
    pub part: &'static str,
}

pub fn classify_obs_browser_url(raw_url: &str, server_port: u16) -> Option<ObsSourceClass> {
    let trimmed = raw_url.trim();
    if trimmed.is_empty() {
        return None;
    }
    let parsed = Url::parse(trimmed).ok()?;
    if parsed.scheme() != "http" && parsed.scheme() != "https" {
        return None;
    }
    let host = parsed.host_str()?;
    if !is_local_or_lan_host(host) {
        return None;
    }
    let url_port = parsed.port_or_known_default().unwrap_or(80);
    if server_port > 0 && url_port != server_port {
        return None;
    }
    let p = parsed.path().to_ascii_lowercase();
    if matches!(p.as_str(), "/" | "/obs" | "/index.html") {
        return Some(ObsSourceClass {
            widget: "pulse",
            part: "all",
        });
    }
    if p == "/input" || p == "/input.html" {
        let mut part = "all";
        for (k, v) in parsed.query_pairs() {
            if k == "part" {
                let vl = v.to_ascii_lowercase();
                if vl == "kbd" {
                    part = "kbd";
                } else if vl == "mouse" {
                    part = "mouse";
                }
            }
        }
        return Some(ObsSourceClass {
            widget: "input",
            part,
        });
    }
    if p == "/cam" || p == "/cam.html" {
        let mut slot = "cam-main";
        for (k, v) in parsed.query_pairs() {
            if k == "slot" && v.eq_ignore_ascii_case("hand") {
                slot = "cam-hand";
            }
        }
        return Some(ObsSourceClass {
            widget: slot,
            part: "all",
        });
    }
    if p == "/gear" || p == "/gear.html" {
        return Some(ObsSourceClass {
            widget: "gear",
            part: "all",
        });
    }
    None
}

pub fn compute_widget_obs_size(
    widget: &str,
    style: &Value,
    cam_main: &Value,
    cam_hand: &Value,
    input_cfg: &Value,
    gear_cfg: &Value,
    part: &str,
) -> Option<(i64, i64)> {
    match widget {
        "input" => {
            let spec = design_spec();
            let inp = spec.get("input")?;
            let ku = inp.get("keyUnit").and_then(|v| v.as_f64()).unwrap_or(52.0);
            let kh = inp.get("keyHeight").and_then(|v| v.as_f64()).unwrap_or(50.0);
            let kg = inp.get("keyGap").and_then(|v| v.as_f64()).unwrap_or(8.0);
            let layout_key = input_cfg
                .get("layout")
                .and_then(|v| v.as_str())
                .unwrap_or("wasd-minimal");
            let layouts = inp.get("layouts")?;
            let rows = layouts
                .get(layout_key)
                .or_else(|| layouts.get("wasd-minimal"))
                .and_then(|v| v.as_array())?;
            let slant = clamp_num(input_cfg.get("slant"), 0.0, 18.0, 10.0);
            let rad = slant * std::f64::consts::PI / 180.0;
            let half_skew = ((0.5 * kh * rad.tan()) * 100.0).round() / 100.0;
            let skew_bleed = half_skew.ceil() + 2.0;

            let mut kbd_w = 0.0f64;
            for row in rows {
                if let Some(cells) = row.as_array() {
                    let mut rw = 0.0f64;
                    for (i, c) in cells.iter().enumerate() {
                        let cw = c
                            .get("spacerW")
                            .or_else(|| c.get("w"))
                            .and_then(|v| v.as_f64())
                            .unwrap_or(ku);
                        rw += cw + if i > 0 { kg } else { 0.0 };
                    }
                    if rw > kbd_w {
                        kbd_w = rw;
                    }
                }
            }
            let kbd_h = rows.len() as f64 * kh + (rows.len().saturating_sub(1)) as f64 * kg;
            let show_kbd = part != "mouse";
            let show_mouse = if part == "mouse" {
                true
            } else if part == "kbd" {
                false
            } else {
                layout_key != "compact-keys"
                    && input_cfg.get("showMouse").and_then(|v| v.as_bool()) != Some(false)
            };

            let ks = (clamp_num(input_cfg.get("keyboardScale"), 50.0, 200.0, 100.0) / 100.0)
                .clamp(0.5, 2.0);
            let ms = (clamp_num(input_cfg.get("mouseScale"), 50.0, 200.0, 100.0) / 100.0)
                .clamp(0.5, 2.0);
            let mouse_h: f64 = if rows.len() <= 2 { 98.0 } else { 118.0 };
            let mouse_w = ((mouse_h / 162.0) * 112.0).round();
            let mouse_gap = clamp_num(input_cfg.get("mouseGap"), 0.0, 180.0, 20.0);
            let kbd_half = (kbd_w / 2.0 + skew_bleed) * ks;
            let mouse_half = (mouse_w / 2.0) * ms;

            let (vw, vh) = if show_kbd && !show_mouse {
                let pad = (14.0 * ks.max(1.0)).ceil();
                ((pad * 2.0 + kbd_half * 2.0).ceil(), (pad * 2.0 + kbd_h * ks).ceil())
            } else if !show_kbd && show_mouse {
                let pad = (14.0 * ms.max(1.0)).ceil();
                ((pad * 2.0 + mouse_half * 2.0).ceil(), (pad * 2.0 + mouse_h * ms).ceil())
            } else {
                let pad_l = (24.0 * ks.max(1.0)).ceil();
                let pad_r = (24.0 * (if show_mouse { ms } else { ks }).max(1.0)).ceil();
                let pad_y = (24.0 * (if show_mouse { ks.max(ms) } else { ks }).max(1.0)).ceil();
                let content_h = (kbd_h * ks).max(if show_mouse { mouse_h * ms } else { 0.0 });
                let w = (pad_l
                    + kbd_half * 2.0
                    + if show_mouse { mouse_gap + mouse_half * 2.0 } else { 0.0 }
                    + pad_r)
                    .ceil();
                let h = (pad_y * 2.0 + content_h).ceil();
                (w, h)
            };

            let total_scale = (clamp_num(input_cfg.get("scale"), 20.0, 200.0, 90.0) / 100.0)
                .clamp(0.2, 2.0);
            let disp_w = (vw * total_scale).round();
            let disp_h = (vh * total_scale).round();
            let apm_extra = if input_cfg.get("showApm").and_then(|v| v.as_bool()) == Some(true)
                && part != "mouse"
            {
                30.0
            } else {
                0.0
            };
            Some((
                (disp_w + 12.0).clamp(80.0, 1920.0) as i64,
                (disp_h + apm_extra + 12.0).clamp(60.0, 1080.0) as i64,
            ))
        }
        "pulse" => {
            let fs = clamp_num(style.get("fontSize"), 36.0, 220.0, 68.0);
            let sc = clamp_num(style.get("scale"), 50.0, 250.0, 100.0) / 100.0;
            let u = (fs * sc).round();
            let bg_alpha = style.get("bgAlpha").and_then(|v| v.as_f64()).unwrap_or(-1.0);
            let show_heart = style.get("showHeart").and_then(|v| v.as_bool()) != Some(false);
            let show_unit = style.get("showUnit").and_then(|v| v.as_bool()) != Some(false);
            let show_ecg = style.get("showEcg").and_then(|v| v.as_bool()) != Some(false);
            let pad_w = if bg_alpha <= 1.0 { 0.32 } else { 0.60 };
            let w_units = pad_w
                + if show_heart { 1.78 } else { 0.0 }
                + if show_unit { 2.68 } else { 1.95 }
                + if show_ecg { 3.11 } else { 0.0 }
                + if show_heart { 0.14 } else { 0.06 };
            let h_units = (if show_heart { 2.06 } else { 1.48 })
                + if bg_alpha <= 1.0 { 0.0 } else { 0.16 };
            Some((
                ((u * w_units).round() + 12.0).clamp(120.0, 1920.0) as i64,
                ((u * h_units).round() + 12.0).clamp(64.0, 1080.0) as i64,
            ))
        }
        "cam-main" | "cam-hand" => {
            let (cam, def_w, def_h) = if widget == "cam-hand" {
                (cam_hand, 380.0, 285.0)
            } else {
                (cam_main, 640.0, 360.0)
            };
            if cam.get("obsFit").and_then(|v| v.as_str()) == Some("fill") {
                return None;
            }
            let w = clamp_num(cam.get("w"), 120.0, 1920.0, def_w).round() as i64;
            let h = clamp_num(cam.get("h"), 90.0, 1080.0, def_h).round() as i64;
            Some((w, h))
        }
        "gear" => {
            let nat_w = clamp_num(gear_cfg.get("width"), 220.0, 560.0, 360.0);
            let nat_h = if gear_cfg.get("displayMode").and_then(|v| v.as_str()) == Some("card") {
                196.0
            } else {
                48.0
            };
            let s = clamp_num(gear_cfg.get("scale"), 25.0, 200.0, 100.0) / 100.0;
            Some((
                ((nat_w * s).round() + 16.0).clamp(120.0, 1920.0) as i64,
                ((nat_h * s).round() + 16.0).clamp(48.0, 1080.0) as i64,
            ))
        }
        _ => None,
    }
}

fn sha256_b64(input: &str) -> String {
    let d = digest::digest(&digest::SHA256, input.as_bytes());
    base64::engine::general_purpose::STANDARD.encode(d.as_ref())
}

fn compute_obs_auth(password: &str, salt: &str, challenge: &str) -> String {
    let secret = sha256_b64(&format!("{password}{salt}"));
    sha256_b64(&format!("{secret}{challenge}"))
}

fn next_mask(seed: &mut u64) -> [u8; 4] {
    *seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
    (*seed as u32).to_be_bytes()
}

struct ObsWsClient {
    stream: TcpStream,
    reader: WsFrameReader,
    req_seq: u64,
    mask_seed: u64,
}

impl ObsWsClient {
    fn connect(host: &str, port: u16, password: &str) -> Result<Self, String> {
        let addr_str = format!("{host}:{port}");
        let sock_addr: SocketAddr = addr_str
            .to_socket_addrs()
            .map_err(|e| format!("无法解析 OBS 地址 ({addr_str}): {e}"))?
            .next()
            .ok_or_else(|| format!("无法解析 OBS 地址 ({addr_str})"))?;
        let mut stream = TcpStream::connect_timeout(&sock_addr, Duration::from_secs(5)).map_err(|e| {
            if e.kind() == std::io::ErrorKind::ConnectionRefused {
                format!("无法连接 OBS WebSocket ({host}:{port})，请确认 OBS 已运行并开启 WebSocket 服务器")
            } else {
                format!("OBS WebSocket 连接错误: {e}")
            }
        })?;
        let _ = stream.set_nodelay(true);
        let _ = stream.set_read_timeout(Some(Duration::from_secs(5)));
        let _ = stream.set_write_timeout(Some(Duration::from_secs(5)));

        let mut seed = now_ms() as u64 ^ 0x9e37_79b9_7f4a_7c15;
        let mut key_bytes = [0u8; 16];
        for chunk in key_bytes.chunks_exact_mut(4) {
            chunk.copy_from_slice(&next_mask(&mut seed));
        }
        let ws_key = base64::engine::general_purpose::STANDARD.encode(key_bytes);
        let req = format!(
            "GET / HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {ws_key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
        );
        stream
            .write_all(req.as_bytes())
            .map_err(|e| format!("OBS WebSocket 握手发送失败: {e}"))?;

        let mut hdr_buf = Vec::with_capacity(512);
        let mut tmp = [0u8; 1024];
        let hdr_end = loop {
            let n = stream
                .read(&mut tmp)
                .map_err(|e| format!("OBS WebSocket 握手超时或失败: {e}"))?;
            if n == 0 {
                return Err("OBS WebSocket 连接已关闭".into());
            }
            hdr_buf.extend_from_slice(&tmp[..n]);
            if let Some(pos) = memchr::memmem::find(&hdr_buf, b"\r\n\r\n") {
                break pos;
            }
            if hdr_buf.len() > 16384 {
                return Err("OBS WebSocket 握手响应头过大".into());
            }
        };
        let hdr_str = String::from_utf8_lossy(&hdr_buf[..hdr_end]);
        if !hdr_str.to_ascii_lowercase().starts_with("http/1.1 101 ") {
            return Err("OBS WebSocket 握手失败，请确认端口为 4455 且已开启 WebSocket".into());
        }
        let leftover = hdr_buf[hdr_end + 4..].to_vec();
        let mut client = Self {
            stream,
            reader: WsFrameReader::new(leftover),
            req_seq: 0,
            mask_seed: seed,
        };

        // Wait for op: 0 Hello, send op: 1 Identify, wait for op: 2 Identified
        loop {
            let ev = client
                .reader
                .read_next(&mut client.stream)
                .map_err(|e| format!("OBS WebSocket 读取失败: {e}"))?;
            match ev {
                None => return Err("OBS WebSocket 连接已关闭".into()),
                Some(WsFrameEvent::Ping(p)) => {
                    let m = next_mask(&mut client.mask_seed);
                    let _ = client.stream.write_all(&encode_masked_ws_frame(0xA, &p, m));
                }
                Some(WsFrameEvent::Pong) => {}
                Some(WsFrameEvent::Close(code)) => {
                    let c = code.unwrap_or(1000);
                    return Err(if c == 4009 {
                        "OBS WebSocket 密码验证失败，请核对密码或关闭身份认证".into()
                    } else {
                        format!("OBS WebSocket 已关闭 (code={c})")
                    });
                }
                Some(WsFrameEvent::Text(txt)) => {
                    let Ok(v) = serde_json::from_str::<Value>(&txt) else {
                        continue;
                    };
                    let op = v.get("op").and_then(|x| x.as_i64()).unwrap_or(-1);
                    let d = v.get("d").unwrap_or(&Value::Null);
                    if op == 0 {
                        let mut identify = json!({ "rpcVersion": 1, "eventSubscriptions": 0 });
                        if let Some(auth_obj) = d.get("authentication").and_then(|x| x.as_object()) {
                            if password.is_empty() {
                                let m = next_mask(&mut client.mask_seed);
                                let _ = client.stream.write_all(&encode_masked_ws_frame(0x8, &[], m));
                                return Err("OBS 开启了身份认证，请输入服务器密码".into());
                            }
                            let salt = auth_obj.get("salt").and_then(|x| x.as_str()).unwrap_or("");
                            let ch = auth_obj.get("challenge").and_then(|x| x.as_str()).unwrap_or("");
                            identify["authentication"] = json!(compute_obs_auth(password, salt, ch));
                        }
                        client.send_json(&json!({ "op": 1, "d": identify }))?;
                    } else if op == 2 {
                        return Ok(client);
                    }
                }
            }
        }
    }

    fn send_json(&mut self, val: &Value) -> Result<(), String> {
        let s = serde_json::to_string(val).map_err(|e| e.to_string())?;
        let m = next_mask(&mut self.mask_seed);
        let frame = encode_masked_ws_frame(0x1, s.as_bytes(), m);
        self.stream
            .write_all(&frame)
            .map_err(|e| format!("OBS WebSocket 发送失败: {e}"))
    }

    fn request(&mut self, req_type: &str, req_data: Value) -> Result<Value, String> {
        self.req_seq += 1;
        let req_id = format!("oss-{}", self.req_seq);
        self.send_json(&json!({
            "op": 6,
            "d": {
                "requestType": req_type,
                "requestId": req_id,
                "requestData": req_data
            }
        }))?;
        loop {
            let ev = self
                .reader
                .read_next(&mut self.stream)
                .map_err(|e| format!("OBS 请求失败 ({req_type}): {e}"))?;
            match ev {
                None => return Err("OBS WebSocket 连接已断开".into()),
                Some(WsFrameEvent::Ping(p)) => {
                    let m = next_mask(&mut self.mask_seed);
                    let _ = self.stream.write_all(&encode_masked_ws_frame(0xA, &p, m));
                }
                Some(WsFrameEvent::Pong) => {}
                Some(WsFrameEvent::Close(code)) => {
                    return Err(format!("OBS WebSocket 已关闭 (code={})", code.unwrap_or(1000)));
                }
                Some(WsFrameEvent::Text(txt)) => {
                    let Ok(v) = serde_json::from_str::<Value>(&txt) else {
                        continue;
                    };
                    if v.get("op").and_then(|x| x.as_i64()) != Some(7) {
                        continue;
                    }
                    let d = v.get("d").unwrap_or(&Value::Null);
                    if d.get("requestId").and_then(|x| x.as_str()) != Some(req_id.as_str()) {
                        continue;
                    }
                    let st = d.get("requestStatus").unwrap_or(&Value::Null);
                    if st.get("result").and_then(|x| x.as_bool()) == Some(true) {
                        return Ok(d.get("responseData").cloned().unwrap_or_else(|| json!({})));
                    }
                    let code = st.get("code").and_then(|x| x.as_i64()).unwrap_or(0);
                    let comment = st
                        .get("comment")
                        .and_then(|x| x.as_str())
                        .unwrap_or(req_type);
                    return Err(format!("OBS 返回错误 ({code}): {comment}"));
                }
            }
        }
    }

    fn close(mut self) {
        let m = next_mask(&mut self.mask_seed);
        let _ = self.stream.write_all(&encode_masked_ws_frame(0x8, &[], m));
        let _ = self.stream.shutdown(std::net::Shutdown::Both);
    }
}

#[derive(Clone)]
struct ObsSyncCfg {
    enabled: bool,
    host: String,
    port: u16,
    password: String,
    auto_sync: bool,
}

impl Default for ObsSyncCfg {
    fn default() -> Self {
        Self {
            enabled: false,
            host: "127.0.0.1".into(),
            port: 4455,
            password: String::new(),
            auto_sync: true,
        }
    }
}

struct ObsSyncState {
    cfg: ObsSyncCfg,
    client: Option<ObsWsClient>,
    obs_version: String,
    last_error: String,
    last_sync_at: i64,
    matched_sources: Vec<Value>,
    debounce_due: Option<Instant>,
    queued_widget: Option<Option<String>>,
}

pub struct ObsSyncManager {
    history_dir: PathBuf,
    config_file: PathBuf,
    server_port: Arc<AtomicU16>,
    configs: Arc<ConfigManager>,
    input_hub: Arc<InputHub>,
    stop_flag: AtomicBool,
    state: Mutex<ObsSyncState>,
}

impl ObsSyncManager {
    pub fn new(
        history_dir: PathBuf,
        server_port: Arc<AtomicU16>,
        configs: Arc<ConfigManager>,
        input_hub: Arc<InputHub>,
        disable_auto_connect: bool,
    ) -> Arc<Self> {
        let config_file = history_dir.join("obs-sync-config.json");
        let mut cfg = ObsSyncCfg::default();
        if let Ok(raw_text) = fs::read_to_string(&config_file) {
            if let Ok(v) = serde_json::from_str::<Value>(&raw_text) {
                if let Some(o) = v.as_object() {
                    cfg.enabled = o.get("enabled").and_then(|x| x.as_bool()).unwrap_or(false);
                    if let Some(h) = o.get("host").and_then(|x| x.as_str()) {
                        cfg.host = sanitize_host(h);
                    }
                    cfg.port = clamp_num(o.get("port"), 1.0, 65535.0, 4455.0).round() as u16;
                    cfg.password = o
                        .get("password")
                        .and_then(|x| x.as_str())
                        .unwrap_or("")
                        .chars()
                        .take(128)
                        .collect();
                    cfg.auto_sync = o.get("autoSync").and_then(|x| x.as_bool()).unwrap_or(true);
                }
            }
        }
        let boot_connect = cfg.enabled && !disable_auto_connect;
        let mgr = Arc::new(Self {
            history_dir,
            config_file,
            server_port,
            configs,
            input_hub,
            stop_flag: AtomicBool::new(false),
            state: Mutex::new(ObsSyncState {
                cfg,
                client: None,
                obs_version: String::new(),
                last_error: String::new(),
                last_sync_at: 0,
                matched_sources: Vec::new(),
                debounce_due: if boot_connect {
                    Some(Instant::now() + Duration::from_millis(600))
                } else {
                    None
                },
                queued_widget: if boot_connect { Some(None) } else { None },
            }),
        });
        let m_bg = Arc::clone(&mgr);
        let _ = thread::Builder::new()
            .name("obs-sync-debounce".into())
            .spawn(move || {
                while !m_bg.stop_flag.load(Ordering::Relaxed) {
                    let job = {
                        let mut g = m_bg.state.lock().unwrap();
                        if g.debounce_due.is_some_and(|d| d <= Instant::now()) {
                            g.debounce_due = None;
                            g.queued_widget.take()
                        } else {
                            None
                        }
                    };
                    if let Some(widget_opt) = job {
                        let _ = m_bg.sync_now(widget_opt.as_deref(), false, true);
                    }
                    thread::sleep(Duration::from_millis(40));
                }
            });
        mgr
    }

    fn save_cfg(&self, cfg: &ObsSyncCfg) {
        let val = json!({
            "enabled": cfg.enabled,
            "host": cfg.host,
            "port": cfg.port,
            "password": cfg.password,
            "autoSync": cfg.auto_sync
        });
        let text = serde_json::to_string_pretty(&val).unwrap_or_else(|_| "{}".into());
        atomic_write_file(&self.history_dir, &self.config_file, &text);
    }

    fn status_from(st: &ObsSyncState) -> Value {
        json!({
            "enabled": st.cfg.enabled,
            "host": st.cfg.host,
            "port": st.cfg.port,
            "autoSync": st.cfg.auto_sync,
            "hasPassword": !st.cfg.password.is_empty(),
            "connected": st.client.is_some(),
            "obsVersion": st.obs_version,
            "lastError": st.last_error,
            "lastSyncAt": st.last_sync_at,
            "matchedSources": st.matched_sources
        })
    }

    pub fn get_status(&self) -> Value {
        let g = self.state.lock().unwrap();
        Self::status_from(&g)
    }

    pub fn disconnect(&self) -> Value {
        let mut g = self.state.lock().unwrap();
        if let Some(c) = g.client.take() {
            c.close();
        }
        g.obs_version.clear();
        g.last_error.clear();
        Self::status_from(&g)
    }

    pub fn schedule_sync(&self, widget: Option<&str>) {
        let mut g = self.state.lock().unwrap();
        if !g.cfg.enabled || !g.cfg.auto_sync {
            return;
        }
        let next_w = match (&g.queued_widget, widget) {
            (None, Some(w)) => Some(Some(w.to_string())),
            (Some(Some(cur)), Some(w)) if cur == w => Some(Some(cur.clone())),
            _ => Some(None),
        };
        g.queued_widget = next_w;
        g.debounce_due = Some(Instant::now() + Duration::from_millis(180));
    }

    pub fn update_config(&self, raw: &Value) -> Value {
        let Some(o) = raw.as_object() else {
            return json!({"ok": false, "error": "Invalid JSON", "status": self.get_status()});
        };
        let (enabled, reset_transform) = {
            let mut g = self.state.lock().unwrap();
            let prev_key = format!("{}:{}:{}", g.cfg.host, g.cfg.port, g.cfg.password);
            let next_enabled = o.get("enabled").and_then(|x| x.as_bool()).unwrap_or(g.cfg.enabled);
            let next_host = o
                .get("host")
                .and_then(|x| x.as_str())
                .map(sanitize_host)
                .unwrap_or_else(|| g.cfg.host.clone());
            let next_port = clamp_num(o.get("port"), 1.0, 65535.0, g.cfg.port as f64).round() as u16;
            let next_auto = o.get("autoSync").and_then(|x| x.as_bool()).unwrap_or(g.cfg.auto_sync);
            let mut next_pwd = g.cfg.password.clone();
            if o.get("clearPassword").and_then(|x| x.as_bool()) == Some(true) {
                next_pwd.clear();
            } else if let Some(p) = o.get("password").and_then(|x| x.as_str()) {
                if !p.is_empty() {
                    next_pwd = p.chars().take(128).collect();
                } else if o.get("keepPassword").and_then(|x| x.as_bool()) != Some(true) {
                    next_pwd.clear();
                }
            }
            g.cfg = ObsSyncCfg {
                enabled: next_enabled,
                host: next_host,
                port: next_port,
                password: next_pwd,
                auto_sync: next_auto,
            };
            self.save_cfg(&g.cfg);
            let next_key = format!("{}:{}:{}", g.cfg.host, g.cfg.port, g.cfg.password);
            if !g.cfg.enabled {
                if let Some(c) = g.client.take() {
                    c.close();
                }
                g.obs_version.clear();
                g.last_error.clear();
                return json!({"ok": true, "status": Self::status_from(&g)});
            }
            if prev_key != next_key {
                if let Some(c) = g.client.take() {
                    c.close();
                }
                g.obs_version.clear();
            }
            (g.cfg.enabled, o.get("resetTransform").and_then(|x| x.as_bool()) == Some(true))
        };
        if !enabled {
            return json!({"ok": true, "status": self.get_status()});
        }
        let sync = self.sync_now(None, reset_transform, true);
        let ok = sync.get("ok").and_then(|x| x.as_bool()).unwrap_or(false);
        let err = sync.get("error").and_then(|x| x.as_str()).unwrap_or("").to_string();
        let status = sync.get("status").cloned().unwrap_or_else(|| self.get_status());
        json!({"ok": ok, "error": err, "sync": sync, "status": status})
    }

    pub fn sync_now(&self, widget: Option<&str>, reset_transform: bool, auto_connect: bool) -> Value {
        let mut g = self.state.lock().unwrap();
        if g.client.is_none() && !auto_connect && !g.cfg.enabled {
            return json!({"ok": false, "error": "OBS 红框同步尚未启用", "status": Self::status_from(&g)});
        }
        if g.client.is_none() {
            match ObsWsClient::connect(&g.cfg.host, g.cfg.port, &g.cfg.password) {
                Ok(mut c) => {
                    if let Ok(ver) = c.request("GetVersion", json!({})) {
                        g.obs_version = ver
                            .get("obsVersion")
                            .or_else(|| ver.get("obsWebSocketVersion"))
                            .and_then(|x| x.as_str())
                            .unwrap_or("")
                            .to_string();
                    }
                    g.last_error.clear();
                    g.client = Some(c);
                }
                Err(e) => {
                    g.last_error = e.clone();
                    return json!({"ok": false, "error": e, "status": Self::status_from(&g)});
                }
            }
        }

        let style = self.configs.get_style(Some("obs"));
        let cam_main = self.configs.get_cam(Some("main"), Some("obs"));
        let cam_hand = self.configs.get_cam(Some("hand"), Some("obs"));
        let input_cfg = self.input_hub.get_config(Some("obs"));
        let gear_cfg = self.configs.get_gear(Some("obs"));
        let srv_port = self.server_port.load(Ordering::Relaxed);

        let res = (|| -> Result<(usize, usize, Vec<Value>), String> {
            let c = g.client.as_mut().ok_or_else(|| "OBS WebSocket 未连接".to_string())?;
            let list = c.request("GetInputList", json!({"inputKind": "browser_source"}))?;
            let inputs = list.get("inputs").and_then(|v| v.as_array()).cloned().unwrap_or_default();
            let mut next_matched = Vec::new();
            let mut updated_count = 0usize;

            for item in inputs {
                let Some(input_name) = item.get("inputName").and_then(|v| v.as_str()) else {
                    continue;
                };
                let Ok(settings_resp) = c.request("GetInputSettings", json!({"inputName": input_name})) else {
                    continue;
                };
                let st = settings_resp.get("inputSettings").unwrap_or(&Value::Null);
                let url_s = st.get("url").and_then(|v| v.as_str()).unwrap_or("");
                let Some(cls) = classify_obs_browser_url(url_s, srv_port) else {
                    continue;
                };
                let target = compute_widget_obs_size(
                    cls.widget,
                    &style,
                    &cam_main,
                    &cam_hand,
                    &input_cfg,
                    &gear_cfg,
                    cls.part,
                );
                let mut cur_w = st.get("width").and_then(|v| v.as_i64()).unwrap_or(0);
                let mut cur_h = st.get("height").and_then(|v| v.as_i64()).unwrap_or(0);
                let (target_w, target_h) = target.unwrap_or((cur_w, cur_h));
                let mut synced = target.is_none() || (cur_w == target_w && cur_h == target_h);

                if let Some((tw, th)) = target {
                    if (widget.is_none() || widget == Some(cls.widget)) && (cur_w != tw || cur_h != th) {
                        c.request(
                            "SetInputSettings",
                            json!({
                                "inputName": input_name,
                                "inputSettings": {"width": tw, "height": th},
                                "overlay": true
                            }),
                        )?;
                        cur_w = tw;
                        cur_h = th;
                        synced = true;
                        updated_count += 1;
                    }
                }
                next_matched.push(json!({
                    "inputName": input_name,
                    "widget": cls.widget,
                    "part": cls.part,
                    "currentW": cur_w,
                    "currentH": cur_h,
                    "targetW": target_w,
                    "targetH": target_h,
                    "synced": synced
                }));
            }

            let mut reset_count = 0usize;
            if reset_transform && !next_matched.is_empty() {
                let matched_names: HashSet<String> = next_matched
                    .iter()
                    .filter(|x| widget.is_none() || x.get("widget").and_then(|v| v.as_str()) == widget)
                    .filter_map(|x| x.get("inputName").and_then(|v| v.as_str()).map(String::from))
                    .collect();
                let scene_resp = c.request("GetSceneList", json!({}))?;
                let scenes = scene_resp
                    .get("scenes")
                    .and_then(|v| v.as_array())
                    .cloned()
                    .unwrap_or_default();
                for sc in scenes {
                    let Some(sc_name) = sc.get("sceneName").and_then(|v| v.as_str()) else {
                        continue;
                    };
                    let items_resp = c.request("GetSceneItemList", json!({"sceneName": sc_name}))?;
                    let sc_items = items_resp
                        .get("sceneItems")
                        .and_then(|v| v.as_array())
                        .cloned()
                        .unwrap_or_default();
                    for si in sc_items {
                        let Some(src_name) = si.get("sourceName").and_then(|v| v.as_str()) else {
                            continue;
                        };
                        let Some(si_id) = si.get("sceneItemId").and_then(|v| v.as_i64()) else {
                            continue;
                        };
                        if !matched_names.contains(src_name) {
                            continue;
                        }
                        c.request(
                            "SetSceneItemTransform",
                            json!({
                                "sceneName": sc_name,
                                "sceneItemId": si_id,
                                "sceneItemTransform": {
                                    "cropTop": 0,
                                    "cropBottom": 0,
                                    "cropLeft": 0,
                                    "cropRight": 0,
                                    "scaleX": 1,
                                    "scaleY": 1
                                }
                            }),
                        )?;
                        reset_count += 1;
                    }
                }
            }
            Ok((updated_count, reset_count, next_matched))
        })();

        match res {
            Ok((updated_count, reset_count, matched)) => {
                g.matched_sources = matched;
                g.last_error.clear();
                g.last_sync_at = now_ms();
                json!({
                    "ok": true,
                    "updatedCount": updated_count,
                    "resetCount": reset_count,
                    "status": Self::status_from(&g)
                })
            }
            Err(e) => {
                if let Some(c) = g.client.take() {
                    c.close();
                }
                g.obs_version.clear();
                g.last_error = e.clone();
                json!({"ok": false, "error": e, "status": Self::status_from(&g)})
            }
        }
    }

    pub fn setup_spout_source(
        &self,
        sender_name: &str,
        source_name: &str,
        hide_browser_sources: bool,
    ) -> Value {
        let mut g = self.state.lock().unwrap();
        let had_existing = g.client.is_some();
        for attempt in 0..2 {
            if g.client.is_none() {
                match ObsWsClient::connect(&g.cfg.host, g.cfg.port, &g.cfg.password) {
                    Ok(mut c) => {
                        if let Ok(ver) = c.request("GetVersion", json!({})) {
                            g.obs_version = ver
                                .get("obsVersion")
                                .or_else(|| ver.get("obsWebSocketVersion"))
                                .and_then(|x| x.as_str())
                                .unwrap_or("")
                                .to_string();
                        }
                        g.last_error.clear();
                        g.client = Some(c);
                    }
                    Err(e) => {
                        g.last_error = e.clone();
                        return json!({"ok": false, "obsConnected": false, "error": e, "status": Self::status_from(&g)});
                    }
                }
            }

            let srv_port = self.server_port.load(Ordering::Relaxed);
            let res = (|| -> Result<Value, String> {
                let c = g.client.as_mut().ok_or_else(|| "OBS WebSocket 未连接".to_string())?;
                let kinds_resp = c.request("GetInputKindList", json!({"unversioned": false}))?;
                let has_spout = kinds_resp
                    .get("inputKinds")
                    .and_then(|v| v.as_array())
                    .is_some_and(|arr| arr.iter().any(|x| x.as_str() == Some("spout_capture")));
                if !has_spout {
                    return Ok(json!({
                        "ok": false,
                        "obsConnected": true,
                        "pluginLoaded": false,
                        "restartObsRequired": true,
                        "error": "OBS 当前会话尚未加载 win-spout 插件，请重启一次 OBS 后再点一键接入"
                    }));
                }

                let cur_scene_resp = c.request("GetCurrentProgramScene", json!({}))?;
                let scene_name = cur_scene_resp
                    .get("currentProgramSceneName")
                    .or_else(|| cur_scene_resp.get("sceneName"))
                    .and_then(|v| v.as_str())
                    .unwrap_or("")
                    .to_string();
                if scene_name.is_empty() {
                    return Err("未能获取 OBS 当前场景名称".into());
                }

                // compositemode 4 = COMPOSITE_MODE_PREMULTIPLIED (matches Direct2D premultiplied alpha)
                let spout_settings = json!({
                    "spoutsenders": sender_name,
                    "usefirstavailablesender": false,
                    "compositemode": 4
                });

                let existing = c.request("GetInputList", json!({"inputKind": "spout_capture"}))?;
                let already_exists = existing
                    .get("inputs")
                    .and_then(|v| v.as_array())
                    .is_some_and(|arr| arr.iter().any(|x| x.get("inputName").and_then(|s| s.as_str()) == Some(source_name)));

                let mut created = false;
                if already_exists {
                    c.request(
                        "SetInputSettings",
                        json!({
                            "inputName": source_name,
                            "inputSettings": spout_settings,
                            "overlay": true
                        }),
                    )?;
                    let items = c.request("GetSceneItemList", json!({"sceneName": scene_name}))?;
                    let in_scene = items
                        .get("sceneItems")
                        .and_then(|v| v.as_array())
                        .and_then(|arr| {
                            arr.iter()
                                .find(|x| x.get("sourceName").and_then(|s| s.as_str()) == Some(source_name))
                                .and_then(|x| x.get("sceneItemId").and_then(|id| id.as_i64()))
                        });
                    if let Some(sid) = in_scene {
                        let _ = c.request(
                            "SetSceneItemEnabled",
                            json!({"sceneName": scene_name, "sceneItemId": sid, "sceneItemEnabled": true}),
                        );
                    } else {
                        let _ = c.request(
                            "CreateSceneItem",
                            json!({"sceneName": scene_name, "sourceName": source_name, "sceneItemEnabled": true}),
                        );
                    }
                } else {
                    c.request(
                        "CreateInput",
                        json!({
                            "sceneName": scene_name,
                            "inputName": source_name,
                            "inputKind": "spout_capture",
                            "inputSettings": spout_settings,
                            "sceneItemEnabled": true
                        }),
                    )?;
                    created = true;
                }

                let mut hidden_browsers: Vec<String> = Vec::new();
                if hide_browser_sources {
                    if let Ok(items) = c.request("GetSceneItemList", json!({"sceneName": scene_name})) {
                        let sc_items = items
                            .get("sceneItems")
                            .and_then(|v| v.as_array())
                            .cloned()
                            .unwrap_or_default();
                        for si in sc_items {
                            let Some(src_name) = si.get("sourceName").and_then(|v| v.as_str()) else {
                                continue;
                            };
                            let Some(sid) = si.get("sceneItemId").and_then(|v| v.as_i64()) else {
                                continue;
                            };
                            if si.get("inputKind").and_then(|v| v.as_str()) != Some("browser_source") {
                                continue;
                            }
                            if let Ok(st_resp) = c.request("GetInputSettings", json!({"inputName": src_name})) {
                                let u = st_resp
                                    .get("inputSettings")
                                    .and_then(|s| s.get("url"))
                                    .and_then(|v| v.as_str())
                                    .unwrap_or("");
                                if classify_obs_browser_url(u, srv_port).is_some() {
                                    if c.request(
                                        "SetSceneItemEnabled",
                                        json!({"sceneName": scene_name, "sceneItemId": sid, "sceneItemEnabled": false}),
                                    )
                                    .is_ok()
                                    {
                                        hidden_browsers.push(src_name.to_string());
                                    }
                                }
                            }
                        }
                    }
                }

                Ok(json!({
                    "ok": true,
                    "obsConnected": true,
                    "pluginLoaded": true,
                    "sceneName": scene_name,
                    "sourceName": source_name,
                    "senderName": sender_name,
                    "created": created,
                    "hiddenBrowserSources": hidden_browsers
                }))
            })();

            match res {
                Ok(v) => return v,
                Err(e) => {
                    if let Some(c) = g.client.take() {
                        c.close();
                    }
                    g.obs_version.clear();
                    g.last_error = e.clone();
                    if attempt == 0 && had_existing {
                        continue; // Automatically reconnect once if previous OBS session closed
                    }
                    return json!({"ok": false, "obsConnected": false, "error": e, "status": Self::status_from(&g)});
                }
            }
        }
        json!({"ok": false, "obsConnected": false, "error": g.last_error, "status": Self::status_from(&g)})
    }

    pub fn stop(&self) {
        self.stop_flag.store(true, Ordering::Relaxed);
        let mut g = self.state.lock().unwrap();
        if let Some(c) = g.client.take() {
            c.close();
        }
    }
}
