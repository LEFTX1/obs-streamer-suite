mod configs;
mod history;
mod net_ifaces;
mod obs_sync;
mod overlay_mgr;
mod rawinput;
mod spout_plugin;
mod ws;

use crate::configs::{
    now_ms, sanitize_cam_slot, sanitize_preset_id, sanitize_preset_name, sanitize_profile,
    sanitize_stage_preset_store, ConfigManager, MAX_STAGE_PRESETS,
};
use crate::history::HistoryStore;
use crate::net_ifaces::{list_physical_ips, spawn_udp_discovery};
use crate::obs_sync::{classify_obs_browser_url, compute_widget_obs_size, ObsSyncManager};
use crate::overlay_mgr::{NativeOverlayManager, OverlayStartOpts};
use crate::rawinput::{run_codec_self_test, InputHub};
use crate::ws::{
    encode_ws_frame, encode_ws_text, encode_ws_text_into, encode_ws_text_stack, ws_accept_key,
    HubBroker, SseConn, ViewerConn, WsFrameEvent, WsFrameReader,
};
use ahash::AHashMap;
use chrono::{DateTime, SecondsFormat, Utc};
use serde_json::{json, Value};
use std::borrow::Cow;
use std::env;
use std::fs;
use std::io::{self, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::process::{self, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU16, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::thread;
use std::time::{Duration, Instant, UNIX_EPOCH};

#[cfg(windows)]
use std::os::windows::process::CommandExt;

#[cfg(windows)]
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

struct CachedFile {
    data: Arc<[u8]>,
    utf8: Option<Arc<str>>,
    split_tpl: Option<(Arc<str>, Arc<str>)>,
    etag: String,
    mtime_ns: u128,
    size: u64,
    checked_at: Instant,
}

struct HrSnapshotState {
    current: Value,
    current_json: Arc<str>,
    current_safe_json: Arc<str>,
    seq: u64,
    mock_enabled: bool,
    mock_fixed_bpm: Option<i64>,
    mock_tick: u64,
}

struct AppState {
    overlay_dir: PathBuf,
    assets_dir: PathBuf,
    shared_dir: PathBuf,
    repo_root: PathBuf,
    server_port: Arc<AtomicU16>,
    stop: Arc<AtomicBool>,
    broker: Arc<HubBroker>,
    configs: Arc<ConfigManager>,
    history: Arc<HistoryStore>,
    input_hub: Arc<InputHub>,
    overlay_mgr: Arc<NativeOverlayManager>,
    obs_sync: Arc<ObsSyncManager>,
    hr: RwLock<HrSnapshotState>,
    file_cache: RwLock<AHashMap<PathBuf, Arc<CachedFile>>>,
    preset_rand_seq: AtomicU64,
}

fn html_config_marker(file: &str) -> Option<&'static str> {
    match file {
        "index.html" => Some("<!--PULSE_CONFIG-->"),
        "cam.html" => Some("<!--CAM_CONFIG-->"),
        "gear.html" => Some("<!--GEAR_CONFIG-->"),
        "input.html" => Some("<!--INPUT_CONFIG-->"),
        "stage.html" => Some("<!--STAGE_CONFIG-->"),
        _ => None,
    }
}

fn make_safe_arc(raw: &str) -> (Arc<str>, Arc<str>) {
    let j: Arc<str> = Arc::from(raw);
    if raw.contains('<') {
        (Arc::clone(&j), Arc::from(raw.replace('<', "\\u003c")))
    } else {
        (Arc::clone(&j), j)
    }
}

impl AppState {
    fn get_cached_file(&self, dir: &Path, name: &str, need_utf8: bool) -> Option<Arc<CachedFile>> {
        let full = dir.join(name);
        {
            let cache = self.file_cache.read().unwrap();
            if let Some(prev) = cache.get(&full) {
                if prev.checked_at.elapsed() < Duration::from_millis(250)
                    && (!need_utf8 || prev.utf8.is_some())
                {
                    return Some(Arc::clone(prev));
                }
            }
        }
        let meta = fs::metadata(&full).ok()?;
        if !meta.is_file() {
            self.file_cache.write().unwrap().remove(&full);
            return None;
        }
        let size = meta.len();
        let mtime_ns = meta
            .modified()
            .ok()
            .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
            .map(|d| d.as_nanos())
            .unwrap_or(0);
        {
            let cache = self.file_cache.read().unwrap();
            if let Some(prev) = cache.get(&full) {
                if prev.size == size && prev.mtime_ns == mtime_ns && (!need_utf8 || prev.utf8.is_some()) {
                    return Some(Arc::clone(prev));
                }
            }
        }
        let bytes = fs::read(&full).ok()?;
        let (utf8, split_tpl) = if need_utf8 {
            let text = String::from_utf8_lossy(&bytes).into_owned();
            let split = html_config_marker(name).and_then(|marker| {
                text.split_once(marker)
                    .map(|(a, b)| (Arc::<str>::from(a), Arc::<str>::from(b)))
            });
            (Some(Arc::<str>::from(text)), split)
        } else {
            (None, None)
        };
        let mtime_ms = (mtime_ns / 1_000_000) as u64;
        let etag = format!("\"{size:x}-{mtime_ms:x}\"");
        let entry = Arc::new(CachedFile {
            data: Arc::from(bytes),
            utf8,
            split_tpl,
            etag,
            mtime_ns,
            size,
            checked_at: Instant::now(),
        });
        self.file_cache
            .write()
            .unwrap()
            .insert(full, Arc::clone(&entry));
        Some(entry)
    }

    fn current_snapshot(&self) -> (Value, Arc<str>, u64) {
        let g = self.hr.read().unwrap();
        (g.current.clone(), Arc::clone(&g.current_json), g.seq)
    }

    fn current_snapshot_json(&self) -> (Arc<str>, u64) {
        let g = self.hr.read().unwrap();
        (Arc::clone(&g.current_json), g.seq)
    }

    fn current_snapshot_safe_json(&self) -> Arc<str> {
        let g = self.hr.read().unwrap();
        Arc::clone(&g.current_safe_json)
    }

    fn current_health_fields(&self) -> (i64, bool, bool) {
        let g = self.hr.read().unwrap();
        (
            g.current.get("bpm").and_then(|v| v.as_i64()).unwrap_or(0),
            g.current.get("connected").and_then(|v| v.as_bool()).unwrap_or(false),
            g.current.get("mock").and_then(|v| v.as_bool()).unwrap_or(false),
        )
    }

    fn apply_incoming_snapshot(&self, data: &Value) {
        let Some(obj) = data.as_object() else { return };
        let (json_str, seq, append_sample) = {
            let mut g = self.hr.write().unwrap();
            let bpm = obj
                .get("bpm")
                .and_then(|v| v.as_f64())
                .or_else(|| obj.get("heart_rate").and_then(|v| v.as_f64()))
                .unwrap_or(0.0);
            let bpm_i = bpm.round() as i64;
            let ts = now_ms();
            g.seq += 1;
            let next_seq = g.seq;
            if let Some(cur_o) = g.current.as_object_mut() {
                for (k, v) in obj {
                    cur_o.insert(k.clone(), v.clone());
                }
                cur_o.insert("bpm".into(), json!(bpm_i));
                cur_o.insert("heart_rate".into(), json!(bpm_i));
                cur_o.insert("seq".into(), json!(next_seq));
                cur_o.insert("ts".into(), json!(ts));
            }
            let is_mock = g.current.get("mock").and_then(|v| v.as_bool()).unwrap_or(false);
            let is_stale = g.current.get("stale").and_then(|v| v.as_bool()).unwrap_or(false);
            let raw = serde_json::to_string(&g.current).unwrap_or_else(|_| "{}".into());
            let (j, sj) = make_safe_arc(&raw);
            g.current_json = Arc::clone(&j);
            g.current_safe_json = sj;
            let sample = if !is_mock && !is_stale && bpm_i > 0 {
                Some((ts, bpm_i))
            } else {
                None
            };
            (j, next_seq, sample)
        };
        if let Some((ts, bpm_i)) = append_sample {
            self.history.append(ts, bpm_i);
        }
        self.broker.broadcast_all_viewers_and_sse(&json_str, seq);
    }

    fn set_mock_enabled(&self, enabled: bool, fixed_bpm: Option<i64>) {
        if !enabled {
            let broadcast = {
                let mut g = self.hr.write().unwrap();
                g.mock_enabled = false;
                g.mock_fixed_bpm = None;
                if g.current.get("mock").and_then(|v| v.as_bool()) == Some(true) {
                    g.seq += 1;
                    let next_seq = g.seq;
                    let ts = now_ms();
                    if let Some(o) = g.current.as_object_mut() {
                        o.insert("bpm".into(), json!(0));
                        o.insert("heart_rate".into(), json!(0));
                        o.insert("connected".into(), json!(false));
                        o.insert("stale".into(), json!(true));
                        o.insert("mock".into(), json!(false));
                        o.insert("device".into(), json!("等待手机反向推流..."));
                        o.insert("seq".into(), json!(next_seq));
                        o.insert("ts".into(), json!(ts));
                    }
                    let raw = serde_json::to_string(&g.current).unwrap_or_else(|_| "{}".into());
                    let (j, sj) = make_safe_arc(&raw);
                    g.current_json = Arc::clone(&j);
                    g.current_safe_json = sj;
                    Some((j, next_seq))
                } else {
                    None
                }
            };
            if let Some((js, seq)) = broadcast {
                self.broker.broadcast_all_viewers_and_sse(&js, seq);
            }
            return;
        }
        {
            let mut g = self.hr.write().unwrap();
            g.mock_enabled = true;
            g.mock_fixed_bpm = fixed_bpm;
        }
        self.emit_mock_tick();
    }

    fn emit_mock_tick(&self) {
        let bpm = {
            let mut g = self.hr.write().unwrap();
            if !g.mock_enabled {
                return;
            }
            let tick = g.mock_tick as f64;
            g.mock_tick += 1;
            g.mock_fixed_bpm.unwrap_or_else(|| {
                (94.0 + 20.0 * (tick * 0.25).sin() + 6.0 * (tick * 0.09).cos()).round() as i64
            })
        };
        let rr = (60000.0 / (bpm.max(40) as f64)).round() as i64;
        self.apply_incoming_snapshot(&json!({
            "bpm": bpm,
            "sensor_contact": true,
            "connected": true,
            "stale": false,
            "mock": true,
            "ble_state": "CONNECTED",
            "device": "本地演示模式",
            "rr_ms": [rr]
        }));
    }

    fn capture_preset_snapshot(&self, prof_raw: &str) -> Value {
        let prof = sanitize_profile(Some(prof_raw));
        json!({
            "stage": self.configs.get_stage(),
            "camMain": self.configs.get_cam(Some("main"), Some(prof)),
            "camHand": self.configs.get_cam(Some("hand"), Some(prof)),
            "input": self.input_hub.get_config(Some(prof)),
            "gear": self.configs.get_gear(Some(prof)),
            "style": self.configs.get_style(Some(prof))
        })
    }

    fn broadcast_style(&self, prof: &str, exclude_id: Option<u64>) {
        let style_j = self.configs.get_style_json(Some(prof));
        let mut msg = String::with_capacity(style_j.len() + 48);
        msg.push_str("{\"type\":\"style\",\"profile\":\"");
        msg.push_str(prof);
        msg.push_str("\",\"style\":");
        msg.push_str(&style_j);
        msg.push('}');
        self.broker.broadcast_style(prof, &msg, exclude_id);
    }

    fn broadcast_cam(&self, slot: &str, prof: &str, exclude_id: Option<u64>) {
        let cfg_j = self.configs.get_cam_json(Some(slot), Some(prof));
        let mut msg = String::with_capacity(cfg_j.len() + 72);
        msg.push_str("{\"type\":\"cam_config\",\"profile\":\"");
        msg.push_str(prof);
        msg.push_str("\",\"slot\":\"");
        msg.push_str(slot);
        msg.push_str("\",\"config\":");
        msg.push_str(&cfg_j);
        msg.push('}');
        self.broker
            .broadcast_role(Some(&["cam"]), &msg, exclude_id, Some(prof));
    }

    fn broadcast_gear(&self, prof: &str, exclude_id: Option<u64>) {
        let cfg_j = self.configs.get_gear_json(Some(prof));
        let mut msg = String::with_capacity(cfg_j.len() + 56);
        msg.push_str("{\"type\":\"gear_config\",\"profile\":\"");
        msg.push_str(prof);
        msg.push_str("\",\"config\":");
        msg.push_str(&cfg_j);
        msg.push('}');
        self.broker
            .broadcast_role(Some(&["gear"]), &msg, exclude_id, Some(prof));
    }

    fn broadcast_stage(&self, exclude_id: Option<u64>, target_prof: Option<&str>) {
        let cfg_j = self.configs.get_stage_json();
        let mut msg = String::with_capacity(cfg_j.len() + 40);
        msg.push_str("{\"type\":\"stage_config\",\"config\":");
        msg.push_str(&cfg_j);
        msg.push('}');
        self.broker.broadcast_role(None, &msg, exclude_id, target_prof);
    }

    fn broadcast_presets(&self) {
        let store = self.configs.get_presets();
        let msg = serde_json::to_string(&json!({
            "type": "stage_presets",
            "store": store
        }))
        .unwrap_or_default();
        self.broker.broadcast_role(None, &msg, None, None);
    }

    fn shutdown_cleanup(&self) {
        self.stop.store(true, Ordering::Relaxed);
        self.configs.flush_due_saves(true);
        self.history.flush();
        self.input_hub.stop();
        self.obs_sync.stop();
        self.overlay_mgr.stop();
    }
}

fn safe_json(val: &Value) -> String {
    serde_json::to_string(val)
        .unwrap_or_else(|_| "null".into())
        .replace('<', "\\u003c")
}

fn resolve_overlay_and_repo() -> (PathBuf, PathBuf) {
    if let Ok(explicit) = env::var("OBS_SUITE_OVERLAY_DIR") {
        let p = PathBuf::from(explicit.trim());
        if p.join("index.html").is_file() {
            let repo = p.parent().map(|x| x.to_path_buf()).unwrap_or_else(|| p.clone());
            return (p, repo);
        }
    }
    if let Ok(exe) = env::current_exe() {
        let mut cur = exe.parent().map(|p| p.to_path_buf());
        for _ in 0..6 {
            if let Some(dir) = cur.clone() {
                if dir.join("index.html").is_file() && dir.join("stage.html").is_file() {
                    let repo = dir.parent().map(|x| x.to_path_buf()).unwrap_or_else(|| dir.clone());
                    return (dir, repo);
                }
                let ov = dir.join("overlay");
                if ov.join("index.html").is_file() && ov.join("stage.html").is_file() {
                    return (ov, dir);
                }
                cur = dir.parent().map(|p| p.to_path_buf());
            }
        }
    }
    if let Ok(cwd) = env::current_dir() {
        if cwd.join("overlay").join("index.html").is_file() {
            return (cwd.join("overlay"), cwd);
        }
        if cwd.join("index.html").is_file() {
            let repo = cwd.parent().map(|x| x.to_path_buf()).unwrap_or_else(|| cwd.clone());
            return (cwd, repo);
        }
    }
    let fallback = PathBuf::from(".");
    (fallback.join("overlay"), fallback)
}

fn is_valid_asset_name(name: &str, exts: &[&str]) -> bool {
    if name.is_empty() || name.contains("..") || name.contains('/') || name.contains('\\') {
        return false;
    }
    let Some((stem, ext)) = name.rsplit_once('.') else {
        return false;
    };
    let ext_low = ext.to_ascii_lowercase();
    if !exts.contains(&ext_low.as_str()) {
        return false;
    }
    !stem.is_empty()
        && stem
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
}

struct HttpRequest {
    method: &'static str,
    target: String,
    host: Option<String>,
    if_none_match: Option<String>,
    sec_websocket_key: Option<String>,
    is_upgrade: bool,
    body: Vec<u8>,
    keep_alive: bool,
    leftover: Vec<u8>,
}

#[inline(always)]
fn trim_ascii_bytes(mut s: &[u8]) -> &[u8] {
    while let Some(&b) = s.first() {
        if b == b' ' || b == b'\t' {
            s = &s[1..];
        } else {
            break;
        }
    }
    while let Some(&b) = s.last() {
        if b == b' ' || b == b'\t' || b == b'\r' {
            s = &s[..s.len() - 1];
        } else {
            break;
        }
    }
    s
}

#[inline(always)]
fn contains_ascii_ignore_case(haystack: &[u8], needle: &[u8]) -> bool {
    if needle.is_empty() || haystack.len() < needle.len() {
        return false;
    }
    haystack.windows(needle.len()).any(|w| w.eq_ignore_ascii_case(needle))
}

fn read_http_request(stream: &mut TcpStream, carry: &mut Vec<u8>) -> io::Result<Option<HttpRequest>> {
    let mut tmp = [0u8; 4096];
    let hdr_end = loop {
        if let Some(pos) = memchr::memmem::find(carry, b"\r\n\r\n") {
            break pos;
        }
        if carry.len() > 65536 {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "header too large"));
        }
        match stream.read(&mut tmp) {
            Ok(0) => return Ok(None),
            Ok(n) => carry.extend_from_slice(&tmp[..n]),
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        }
    };

    // Zero-HashMap HTTP/1.1 header slice parser
    let hdr_bytes = &carry[..hdr_end];
    let first_end = memchr::memmem::find(hdr_bytes, b"\r\n").unwrap_or(hdr_bytes.len());
    let first_line = &hdr_bytes[..first_end];

    let sp1 = memchr::memchr(b' ', first_line).unwrap_or(first_line.len());
    let meth_b = &first_line[..sp1];
    let method: &'static str = if meth_b.eq_ignore_ascii_case(b"GET") {
        "GET"
    } else if meth_b.eq_ignore_ascii_case(b"POST") {
        "POST"
    } else if meth_b.eq_ignore_ascii_case(b"HEAD") {
        "HEAD"
    } else if meth_b.eq_ignore_ascii_case(b"OPTIONS") {
        "OPTIONS"
    } else if meth_b.eq_ignore_ascii_case(b"DELETE") {
        "DELETE"
    } else {
        "OTHER"
    };

    let after_m = if sp1 < first_line.len() {
        &first_line[sp1 + 1..]
    } else {
        b"/" as &[u8]
    };
    let sp2 = memchr::memchr(b' ', after_m).unwrap_or(after_m.len());
    let target = String::from_utf8_lossy(&after_m[..sp2]).into_owned();
    let version = if sp2 < after_m.len() {
        &after_m[sp2 + 1..]
    } else {
        b"HTTP/1.1" as &[u8]
    };

    let mut host: Option<String> = None;
    let mut if_none_match: Option<String> = None;
    let mut sec_websocket_key: Option<String> = None;
    let mut is_upgrade = false;
    let mut is_chunked = false;
    let mut content_length: Option<usize> = None;
    let mut conn_close = false;
    let mut conn_keep_alive = false;

    let mut cursor = if first_end + 2 <= hdr_bytes.len() {
        first_end + 2
    } else {
        hdr_bytes.len()
    };
    while cursor < hdr_bytes.len() {
        let next_rel = memchr::memmem::find(&hdr_bytes[cursor..], b"\r\n")
            .unwrap_or(hdr_bytes.len() - cursor);
        let line = &hdr_bytes[cursor..cursor + next_rel];
        cursor = (cursor + next_rel + 2).min(hdr_bytes.len());
        let Some(colon) = memchr::memchr(b':', line) else { continue };
        let k = trim_ascii_bytes(&line[..colon]);
        let v = trim_ascii_bytes(&line[colon + 1..]);
        match k.len() {
            4 if k.eq_ignore_ascii_case(b"host") => {
                host = Some(String::from_utf8_lossy(v).into_owned());
            }
            7 if k.eq_ignore_ascii_case(b"upgrade") => {
                is_upgrade = v.eq_ignore_ascii_case(b"websocket");
            }
            10 if k.eq_ignore_ascii_case(b"connection") => {
                if contains_ascii_ignore_case(v, b"close") {
                    conn_close = true;
                }
                if contains_ascii_ignore_case(v, b"keep-alive") {
                    conn_keep_alive = true;
                }
            }
            13 if k.eq_ignore_ascii_case(b"if-none-match") => {
                if_none_match = Some(String::from_utf8_lossy(v).into_owned());
            }
            14 if k.eq_ignore_ascii_case(b"content-length") => {
                if let Ok(s) = std::str::from_utf8(v) {
                    content_length = s.parse::<usize>().ok();
                }
            }
            17 if k.eq_ignore_ascii_case(b"sec-websocket-key") => {
                sec_websocket_key = Some(String::from_utf8_lossy(v).into_owned());
            }
            17 if k.eq_ignore_ascii_case(b"transfer-encoding") => {
                if contains_ascii_ignore_case(v, b"chunked") {
                    is_chunked = true;
                }
            }
            _ => {}
        }
    }

    let keep_alive = if version.ends_with(b"1.0") {
        conn_keep_alive
    } else {
        !conn_close
    };

    let mut rest = carry.split_off(hdr_end + 4);
    carry.clear();

    if is_upgrade {
        return Ok(Some(HttpRequest {
            method,
            target,
            host,
            if_none_match,
            sec_websocket_key,
            is_upgrade: true,
            body: Vec::new(),
            keep_alive: false,
            leftover: rest,
        }));
    }

    let mut body = Vec::new();
    if is_chunked {
        loop {
            while memchr::memmem::find(&rest, b"\r\n").is_none() {
                let n = stream.read(&mut tmp)?;
                if n == 0 {
                    break;
                }
                rest.extend_from_slice(&tmp[..n]);
            }
            let Some(crlf) = memchr::memmem::find(&rest, b"\r\n") else {
                break;
            };
            let sz_line = String::from_utf8_lossy(&rest[..crlf]);
            let chunk_sz = usize::from_str_radix(sz_line.split(';').next().unwrap_or("").trim(), 16)
                .unwrap_or(0);
            rest.drain(0..crlf + 2);
            if chunk_sz == 0 {
                if rest.len() >= 2 && &rest[..2] == b"\r\n" {
                    rest.drain(0..2);
                }
                break;
            }
            let need = chunk_sz + 2;
            while rest.len() < need {
                let n = stream.read(&mut tmp)?;
                if n == 0 {
                    break;
                }
                rest.extend_from_slice(&tmp[..n]);
            }
            let take = chunk_sz.min(rest.len());
            if body.len() + take <= 262_144 {
                body.extend_from_slice(&rest[..take]);
            }
            let drain_n = need.min(rest.len());
            rest.drain(0..drain_n);
        }
    } else if let Some(raw_cl) = content_length {
        let cl = raw_cl.min(1_048_576);
        while rest.len() < cl {
            let n = stream.read(&mut tmp)?;
            if n == 0 {
                break;
            }
            rest.extend_from_slice(&tmp[..n]);
        }
        let take = cl.min(rest.len());
        body = rest[..take].to_vec();
        rest.drain(0..take);
    }

    *carry = rest;
    Ok(Some(HttpRequest {
        method,
        target,
        host,
        if_none_match,
        sec_websocket_key,
        is_upgrade: false,
        body,
        keep_alive,
        leftover: Vec::new(),
    }))
}

fn status_line(code: u16) -> &'static [u8] {
    match code {
        200 => b"HTTP/1.1 200 OK\r\n",
        204 => b"HTTP/1.1 204 No Content\r\n",
        304 => b"HTTP/1.1 304 Not Modified\r\n",
        400 => b"HTTP/1.1 400 Bad Request\r\n",
        404 => b"HTTP/1.1 404 Not Found\r\n",
        405 => b"HTTP/1.1 405 Method Not Allowed\r\n",
        500 => b"HTTP/1.1 500 Internal Server Error\r\n",
        _ => b"HTTP/1.1 200 OK\r\n",
    }
}

fn write_http_response(
    stream: &mut TcpStream,
    status: u16,
    content_type: Option<&str>,
    extra_headers: &[(&str, &str)],
    body: &[u8],
    is_head: bool,
    keep_alive: bool,
) -> io::Result<()> {
    let send_body = !is_head && status != 204 && status != 304 && !body.is_empty();
    let inline_body = send_body && body.len() <= 8192;
    let cap = 320 + if inline_body { body.len() } else { 0 };
    let mut out = Vec::with_capacity(cap);
    out.extend_from_slice(status_line(status));
    out.extend_from_slice(
        b"Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\nAccess-Control-Allow-Headers: Content-Type\r\n",
    );
    if let Some(ct) = content_type {
        out.extend_from_slice(b"Content-Type: ");
        out.extend_from_slice(ct.as_bytes());
        out.extend_from_slice(b"\r\n");
    }
    for (k, v) in extra_headers {
        out.extend_from_slice(k.as_bytes());
        out.extend_from_slice(b": ");
        out.extend_from_slice(v.as_bytes());
        out.extend_from_slice(b"\r\n");
    }
    if status != 204 && status != 304 {
        let mut ib = itoa::Buffer::new();
        out.extend_from_slice(b"Content-Length: ");
        out.extend_from_slice(ib.format(body.len()).as_bytes());
        out.extend_from_slice(b"\r\n");
    }
    out.extend_from_slice(if keep_alive {
        b"Connection: keep-alive\r\n\r\n"
    } else {
        b"Connection: close\r\n\r\n"
    });
    if inline_body {
        out.extend_from_slice(body);
        stream.write_all(&out)
    } else {
        stream.write_all(&out)?;
        if send_body {
            stream.write_all(body)?;
        }
        Ok(())
    }
}

fn send_json_val(stream: &mut TcpStream, status: u16, val: &Value, is_head: bool, ka: bool) -> io::Result<()> {
    let text = serde_json::to_string(val).unwrap_or_else(|_| "{}".into());
    send_json_str(stream, status, &text, is_head, ka)
}

fn send_json_str(stream: &mut TcpStream, status: u16, text: &str, is_head: bool, ka: bool) -> io::Result<()> {
    write_http_response(
        stream,
        status,
        Some("application/json; charset=utf-8"),
        &[("Cache-Control", "no-store")],
        text.as_bytes(),
        is_head,
        ka,
    )
}

fn parse_body_json(body: &[u8]) -> Option<Value> {
    if body.is_empty() {
        return Some(json!({}));
    }
    serde_json::from_slice::<Value>(body).ok()
}

#[inline(always)]
fn split_target(target: &str) -> (&str, &str) {
    let no_frag = target.split_once('#').map(|(a, _)| a).unwrap_or(target);
    let (path, query) = no_frag.split_once('?').unwrap_or((no_frag, ""));
    let clean_path = if path.starts_with('/') { path } else { "/" };
    (clean_path, query)
}

#[inline(always)]
fn hex_val(b: u8) -> Option<u8> {
    match b {
        b'0'..=b'9' => Some(b - b'0'),
        b'a'..=b'f' => Some(b - b'a' + 10),
        b'A'..=b'F' => Some(b - b'A' + 10),
        _ => None,
    }
}

fn query_param<'a>(query: &'a str, key: &str) -> Option<Cow<'a, str>> {
    if query.is_empty() {
        return None;
    }
    for pair in query.split('&') {
        let (k, v) = pair.split_once('=').unwrap_or((pair, ""));
        if k == key {
            if !v.as_bytes().iter().any(|&b| b == b'%' || b == b'+') {
                return Some(Cow::Borrowed(v));
            }
            let bytes = v.as_bytes();
            let mut out = Vec::with_capacity(bytes.len());
            let mut i = 0;
            while i < bytes.len() {
                if bytes[i] == b'+' {
                    out.push(b' ');
                    i += 1;
                } else if bytes[i] == b'%' && i + 2 < bytes.len() {
                    if let (Some(h), Some(l)) = (hex_val(bytes[i + 1]), hex_val(bytes[i + 2])) {
                        out.push((h << 4) | l);
                        i += 3;
                        continue;
                    }
                    out.push(b'%');
                    i += 1;
                } else {
                    out.push(bytes[i]);
                    i += 1;
                }
            }
            return Some(Cow::Owned(String::from_utf8_lossy(&out).into_owned()));
        }
    }
    None
}

fn handle_websocket_upgrade(state: Arc<AppState>, mut stream: TcpStream, req: HttpRequest) {
    let Some(ws_key) = req.sec_websocket_key.as_deref() else {
        return;
    };
    let accept = ws_accept_key(ws_key);
    let resp = format!(
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n"
    );
    if stream.write_all(resp.as_bytes()).is_err() {
        return;
    }
    let _ = stream.set_nodelay(true);
    let _ = stream.set_read_timeout(None);
    let _ = stream.set_write_timeout(Some(Duration::from_secs(3)));

    let Ok(writer_clone) = stream.try_clone() else {
        return;
    };
    let mut reader = WsFrameReader::new(req.leftover);
    let (path, query) = split_target(&req.target);

    if path == "/ws-input" {
        state.input_hub.on_ws_agent_connect();
        let mut writer = writer_clone;
        loop {
            match reader.read_next(&mut stream) {
                Ok(Some(WsFrameEvent::Text(txt))) => {
                    if let Ok(v) = serde_json::from_str::<Value>(&txt) {
                        state.input_hub.handle_agent_payload(&v, "ws-agent");
                    }
                }
                Ok(Some(WsFrameEvent::Ping(p))) => {
                    let _ = writer.write_all(&encode_ws_frame(0xA, &p));
                }
                Ok(Some(WsFrameEvent::Pong)) => {}
                Ok(Some(WsFrameEvent::Close(_))) => {
                    let _ = writer.write_all(&encode_ws_frame(0x8, &[]));
                    break;
                }
                _ => break,
            }
        }
        state.input_hub.on_ws_agent_disconnect();
        return;
    }

    if path == "/ws-relay" {
        let _ = stream.set_read_timeout(Some(Duration::from_secs(10)));
        let id = state.broker.alloc_id();
        let conn = Arc::new(ViewerConn {
            id,
            role: "relay".into(),
            profile: "obs".into(),
            wants_cam_input_pulse: false,
            writer: Mutex::new(writer_clone),
        });
        state.broker.add_phone_relay(Arc::clone(&conn));
        let style_j = state.configs.get_style_json(Some("obs"));
        let init_style = format!("{{\"type\":\"style\",\"profile\":\"obs\",\"style\":{style_j}}}");
        let _ = conn.send_raw(&encode_ws_text(&init_style));

        let mut missed_heartbeats: u8 = 0;
        loop {
            match reader.read_next(&mut stream) {
                Ok(Some(WsFrameEvent::Text(txt))) => {
                    missed_heartbeats = 0;
                    if let Ok(msg) = serde_json::from_str::<Value>(&txt) {
                        let t = msg.get("type").and_then(|v| v.as_str()).unwrap_or("");
                        if t == "ping" {
                            if !conn.send_raw(&encode_ws_text("{\"type\":\"pong\"}")) {
                                break;
                            }
                        } else if t == "hello" {
                            let _ = conn.send_raw(&encode_ws_text("{\"type\":\"hello_ack\",\"ok\":true}"));
                        } else if t == "style" {
                            if let Some(st) = msg.get("style") {
                                if state.configs.update_style(Some("obs"), st, false).is_some() {
                                    state.broadcast_style("obs", Some(id));
                                    state.obs_sync.schedule_sync(Some("pulse"));
                                }
                            }
                        } else if t == "snapshot" {
                            if let Some(d) = msg.get("data") {
                                state.set_mock_enabled(false, None);
                                state.apply_incoming_snapshot(d);
                            }
                        } else if msg.get("bpm").and_then(|v| v.as_f64()).is_some()
                            || msg.get("heart_rate").and_then(|v| v.as_f64()).is_some()
                        {
                            state.set_mock_enabled(false, None);
                            state.apply_incoming_snapshot(&msg);
                        }
                    }
                }
                Ok(Some(WsFrameEvent::Ping(p))) => {
                    missed_heartbeats = 0;
                    if !conn.send_raw(&encode_ws_frame(0xA, &p)) {
                        break;
                    }
                }
                Ok(Some(WsFrameEvent::Pong)) => {
                    missed_heartbeats = 0;
                }
                Ok(Some(WsFrameEvent::Close(_))) => {
                    let _ = conn.send_raw(&encode_ws_frame(0x8, &[]));
                    break;
                }
                Err(ref e)
                    if matches!(
                        e.kind(),
                        io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock
                    ) =>
                {
                    missed_heartbeats = missed_heartbeats.saturating_add(1);
                    if missed_heartbeats >= 2 {
                        break;
                    }
                    if !conn.send_raw(&encode_ws_frame(0x9, b"hb")) {
                        break;
                    }
                }
                _ => break,
            }
        }
        state.broker.remove_phone_relay(id);
        return;
    }

    // Standard viewer (/ws)
    let role = query_param(query, "role")
        .map(|c| c.into_owned())
        .unwrap_or_else(|| "all".into());
    let ws_profile = match query_param(query, "profile") {
        Some(p) => sanitize_profile(Some(&p)).to_string(),
        None => {
            if role == "stage" || role == "overlay" {
                "companion".to_string()
            } else {
                "obs".to_string()
            }
        }
    };
    let wants_cam_input_pulse = query_param(query, "inputPulse").as_deref() == Some("1");
    let id = state.broker.alloc_id();
    let conn = Arc::new(ViewerConn {
        id,
        role: role.clone(),
        profile: ws_profile.clone(),
        wants_cam_input_pulse,
        writer: Mutex::new(writer_clone),
    });
    state.broker.add_viewer(Arc::clone(&conn));

    // Initial state burst (100% parity with server.mjs lines 742-762)
    let (snap_json, _) = state.current_snapshot_json();
    let _ = conn.send_raw(&encode_ws_text(&snap_json));
    let style_j = state.configs.get_style_json(Some(&ws_profile));
    let _ = conn.send_raw(&encode_ws_text(&format!(
        "{{\"type\":\"style\",\"profile\":\"{ws_profile}\",\"style\":{style_j}}}"
    )));
    if role == "cam" {
        let slot = sanitize_cam_slot(query_param(query, "slot").as_deref());
        let cj = state.configs.get_cam_json(Some(&slot), Some(&ws_profile));
        let _ = conn.send_raw(&encode_ws_text(&format!(
            "{{\"type\":\"cam_config\",\"profile\":\"{ws_profile}\",\"slot\":\"{slot}\",\"config\":{cj}}}"
        )));
    } else if matches!(role.as_str(), "stage" | "overlay" | "all") {
        for slot in ["main", "hand"] {
            let cj = state.configs.get_cam_json(Some(slot), Some(&ws_profile));
            let _ = conn.send_raw(&encode_ws_text(&format!(
                "{{\"type\":\"cam_config\",\"profile\":\"{ws_profile}\",\"slot\":\"{slot}\",\"config\":{cj}}}"
            )));
        }
    }
    if matches!(role.as_str(), "input" | "stage" | "overlay" | "all") {
        for obj in state.input_hub.get_initial_ws_frames(Some(&ws_profile)) {
            let _ = conn.send_raw(&encode_ws_text(&serde_json::to_string(&obj).unwrap_or_default()));
        }
    } else if role == "gear" {
        let _ = conn.send_raw(&encode_ws_text(
            &serde_json::to_string(&json!({
                "type": "input_status",
                "status": state.input_hub.get_status_snapshot()
            }))
            .unwrap_or_default(),
        ));
    }
    if matches!(role.as_str(), "gear" | "stage" | "overlay" | "all") {
        let gj = state.configs.get_gear_json(Some(&ws_profile));
        let _ = conn.send_raw(&encode_ws_text(&format!(
            "{{\"type\":\"gear_config\",\"profile\":\"{ws_profile}\",\"config\":{gj}}}"
        )));
    }
    if matches!(role.as_str(), "stage" | "overlay" | "all") {
        let sj = state.configs.get_stage_json();
        let _ = conn.send_raw(&encode_ws_text(&format!(
            "{{\"type\":\"stage_config\",\"config\":{sj}}}"
        )));
        let _ = conn.send_raw(&encode_ws_text(
            &serde_json::to_string(&json!({
                "type": "stage_presets",
                "store": state.configs.get_presets()
            }))
            .unwrap_or_default(),
        ));
        let _ = conn.send_raw(&encode_ws_text(
            &serde_json::to_string(&json!({
                "type": "native_overlay_status",
                "status": state.overlay_mgr.get_status()
            }))
            .unwrap_or_default(),
        ));
    }

    loop {
        match reader.read_next(&mut stream) {
            Ok(Some(WsFrameEvent::Text(txt))) => {
                if let Ok(m) = serde_json::from_str::<Value>(&txt) {
                    let target_prof = match m.get("profile").and_then(|v| v.as_str()) {
                        Some(p) => sanitize_profile(Some(p)),
                        None => sanitize_profile(Some(&ws_profile)),
                    };
                    let t = m.get("type").and_then(|v| v.as_str()).unwrap_or("");
                    match t {
                        "style" => {
                            if let Some(st) = m.get("style") {
                                if state.configs.update_style(Some(target_prof), st, true).is_some() {
                                    state.broadcast_style(target_prof, Some(id));
                                    if target_prof == "obs" {
                                        state.obs_sync.schedule_sync(Some("pulse"));
                                    }
                                }
                            }
                        }
                        "cam_config" => {
                            if let Some(cfg) = m.get("config") {
                                let slot_raw = m
                                    .get("slot")
                                    .or_else(|| cfg.get("slot"))
                                    .and_then(|v| v.as_str());
                                let slot = sanitize_cam_slot(slot_raw);
                                if state
                                    .configs
                                    .update_cam(Some(&slot), Some(target_prof), cfg, true)
                                    .is_some()
                                {
                                    state.broadcast_cam(&slot, target_prof, Some(id));
                                    if target_prof == "obs" {
                                        state.obs_sync.schedule_sync(Some(if slot == "hand" {
                                            "cam-hand"
                                        } else {
                                            "cam-main"
                                        }));
                                    }
                                }
                            }
                        }
                        "input_config" => {
                            if let Some(cfg) = m.get("config") {
                                state.input_hub.update_config(cfg, Some(id), Some(target_prof));
                                if target_prof == "obs" {
                                    state.obs_sync.schedule_sync(Some("input"));
                                }
                            }
                        }
                        "gear_config" => {
                            if let Some(cfg) = m.get("config") {
                                if state.configs.update_gear(Some(target_prof), cfg, true).is_some() {
                                    state.broadcast_gear(target_prof, Some(id));
                                    if target_prof == "obs" {
                                        state.obs_sync.schedule_sync(Some("gear"));
                                    }
                                }
                            }
                        }
                        "stage_config" => {
                            if let Some(cfg) = m.get("config") {
                                if state.configs.update_stage(cfg, true).is_some() {
                                    state.broadcast_stage(Some(id), Some("companion"));
                                }
                            }
                        }
                        "input_event" | "clear_all" => {
                            state.input_hub.handle_agent_payload(&m, "ws-test");
                        }
                        "music_state" | "danmaku_event" | "highlight_event" => {
                            state.broker.broadcast_viewer_json(t, None, &txt, Some(id));
                        }
                        "command" => {
                            state.broker.broadcast_phone_command(&txt);
                        }
                        _ => {}
                    }
                }
            }
            Ok(Some(WsFrameEvent::Ping(p))) => {
                let _ = conn.send_raw(&encode_ws_frame(0xA, &p));
            }
            Ok(Some(WsFrameEvent::Pong)) => {}
            Ok(Some(WsFrameEvent::Close(_))) => {
                let _ = conn.send_raw(&encode_ws_frame(0x8, &[]));
                break;
            }
            _ => break,
        }
    }
    state.broker.remove_viewer(id);
}

fn handle_client(state: Arc<AppState>, mut stream: TcpStream) {
    let _ = stream.set_nonblocking(false);
    let _ = stream.set_nodelay(true);
    let _ = stream.set_read_timeout(Some(Duration::from_secs(30)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(10)));
    let mut carry = Vec::with_capacity(2048);

    loop {
        let req = match read_http_request(&mut stream, &mut carry) {
            Ok(Some(r)) => r,
            _ => break,
        };

        if req.is_upgrade {
            handle_websocket_upgrade(state, stream, req);
            return;
        }

        let is_head = req.method == "HEAD";
        let ka = req.keep_alive;
        if req.method == "OPTIONS" {
            if write_http_response(&mut stream, 204, None, &[], &[], false, ka).is_err() || !ka {
                break;
            }
            continue;
        }

        let (p, query) = split_target(&req.target);

        // SSE stream takes over connection
        if p == "/events" {
            let hdr = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: text/event-stream; charset=utf-8\r\nCache-Control: no-cache, no-store\r\nConnection: keep-alive\r\n\r\n";
            if stream.write_all(hdr.as_bytes()).is_err() {
                return;
            }
            let (snap_json, _) = state.current_snapshot_json();
            let init_frame = format!("data: {snap_json}\n\n");
            if stream.write_all(init_frame.as_bytes()).is_err() {
                return;
            }
            let id = state.broker.alloc_id();
            let sse_conn = Arc::new(SseConn {
                id,
                writer: Mutex::new(stream),
            });
            state.broker.add_sse(Arc::clone(&sse_conn));
            while !state.stop.load(Ordering::Relaxed) {
                thread::sleep(Duration::from_secs(8));
                if !sse_conn.send_raw(b": keepalive\n\n") {
                    break;
                }
            }
            state.broker.remove_sse(id);
            return;
        }

        let default_host;
        let host: &str = match req.host.as_deref() {
            Some(h) if !h.is_empty() => h,
            _ => {
                default_host = format!("127.0.0.1:{}", state.server_port.load(Ordering::Relaxed));
                &default_host
            }
        };

        let res = route_http_request(&state, &mut stream, &req, p, query, host, is_head, ka);
        if res.is_err() || !ka {
            break;
        }
    }
}

fn serve_static(
    state: &AppState,
    stream: &mut TcpStream,
    req: &HttpRequest,
    dir: &Path,
    name: &str,
    ctype: &str,
    cache_hdr: &str,
    is_head: bool,
    ka: bool,
) -> io::Result<bool> {
    let Some(cached) = state.get_cached_file(dir, name, false) else {
        return Ok(false);
    };
    if req.if_none_match.as_deref() == Some(cached.etag.as_str()) {
        write_http_response(
            stream,
            304,
            None,
            &[("ETag", &cached.etag), ("Cache-Control", cache_hdr)],
            &[],
            is_head,
            ka,
        )?;
        return Ok(true);
    }
    write_http_response(
        stream,
        200,
        Some(ctype),
        &[("ETag", &cached.etag), ("Cache-Control", cache_hdr)],
        &cached.data,
        is_head,
        ka,
    )?;
    Ok(true)
}

#[inline]
fn render_split_html(cached: &CachedFile, marker: &str, inject: &str) -> String {
    if let Some((ref pre, ref post)) = cached.split_tpl {
        let mut out = String::with_capacity(pre.len() + inject.len() + post.len());
        out.push_str(pre);
        out.push_str(inject);
        out.push_str(post);
        out
    } else {
        cached.utf8.as_deref().unwrap_or("").replacen(marker, inject, 1)
    }
}

fn route_http_request(
    state: &AppState,
    stream: &mut TcpStream,
    req: &HttpRequest,
    p: &str,
    query: &str,
    host: &str,
    is_head: bool,
    ka: bool,
) -> io::Result<()> {

    // Favicons & static assets
    if p == "/favicon.ico" {
        if serve_static(state, stream, req, &state.assets_dir, "favicon.ico", "image/x-icon", "public, max-age=3600", is_head, ka)? {
            return Ok(());
        }
    }
    if p == "/favicon.svg" {
        if serve_static(state, stream, req, &state.assets_dir, "logo-stage.svg", "image/svg+xml; charset=utf-8", "public, max-age=3600", is_head, ka)? {
            return Ok(());
        }
    }
    if let Some(name) = p.strip_prefix("/assets/") {
        if is_valid_asset_name(name, &["png", "svg", "ico"]) {
            let ct = if name.to_ascii_lowercase().ends_with(".png") {
                "image/png"
            } else if name.to_ascii_lowercase().ends_with(".svg") {
                "image/svg+xml; charset=utf-8"
            } else {
                "image/x-icon"
            };
            if serve_static(state, stream, req, &state.assets_dir, name, ct, "public, max-age=3600", is_head, ka)? {
                return Ok(());
            }
        }
        return write_http_response(stream, 404, Some("text/plain"), &[], b"asset not found", is_head, ka);
    }
    if let Some(name) = p.strip_prefix("/shared/") {
        if is_valid_asset_name(name, &["js", "css"]) {
            let ct = if name.to_ascii_lowercase().ends_with(".css") {
                "text/css; charset=utf-8"
            } else {
                "application/javascript; charset=utf-8"
            };
            if serve_static(state, stream, req, &state.shared_dir, name, ct, "no-cache", is_head, ka)? {
                return Ok(());
            }
        }
        return write_http_response(stream, 404, Some("text/plain"), &[], b"shared asset not found", is_head, ka);
    }

    // HTML pages
    let html_file = match p {
        "/" | "/obs" | "/index.html" => Some("index.html"),
        "/cam" | "/cam.html" => Some("cam.html"),
        "/input" | "/input.html" => Some("input.html"),
        "/gear" | "/gear.html" => Some("gear.html"),
        "/stage" | "/stage.html" => Some("stage.html"),
        _ => None,
    };
    if let Some(file) = html_file {
        let Some(cached) = state.get_cached_file(&state.overlay_dir, file, true) else {
            return write_http_response(stream, 404, Some("text/plain"), &[], format!("{file} not found").as_bytes(), is_head, ka);
        };
        if is_head {
            return write_http_response(
                stream,
                200,
                Some("text/html; charset=utf-8"),
                &[("Cache-Control", "no-cache, no-store, must-revalidate")],
                &[],
                true,
                ka,
            );
        }
        let page_prof = sanitize_profile(query_param(query, "profile").as_deref());
        let snap_safe = state.current_snapshot_safe_json();
        let rendered = match file {
            "index.html" => {
                let st_j = state.configs.get_style_safe_json(Some(page_prof));
                let inject = format!(
                    "<script>window.__PULSE_CONFIG__={{host:\"{host}\",profile:\"{page_prof}\",wsUrl:\"ws://{host}/ws?role=pulse&profile={page_prof}\",sseUrl:\"/events\",pollUrl:\"/heartrate\",jsonpUrl:\"/heartrate.js\",camUrl:\"/cam\",inputUrl:\"/input\"}};window.__PULSE_STYLE__={st_j};</script>"
                );
                render_split_html(&cached, "<!--PULSE_CONFIG-->", &inject)
            }
            "cam.html" => {
                let slot = sanitize_cam_slot(query_param(query, "slot").as_deref());
                let cam_j = state.configs.get_cam_safe_json(Some(&slot), Some(page_prof));
                let st_j = state.configs.get_style_safe_json(Some(page_prof));
                let inject = format!(
                    "<script>window.__PROFILE__=\"{page_prof}\";window.__CAM_SLOT__=\"{slot}\";window.__CAM_CONFIG__={cam_j};window.__PULSE_SNAPSHOT__={snap_safe};window.__PULSE_STYLE__={st_j};</script>"
                );
                render_split_html(&cached, "<!--CAM_CONFIG-->", &inject)
            }
            "gear.html" => {
                let gear_j = state.configs.get_gear_safe_json(Some(page_prof));
                let st_j = state.configs.get_style_safe_json(Some(page_prof));
                let inp_st = safe_json(&state.input_hub.get_status_snapshot());
                let inject = format!(
                    "<script>window.__PROFILE__=\"{page_prof}\";window.__GEAR_CONFIG__={gear_j};window.__INPUT_STATUS__={inp_st};window.__PULSE_SNAPSHOT__={snap_safe};window.__PULSE_STYLE__={st_j};</script>"
                );
                render_split_html(&cached, "<!--GEAR_CONFIG-->", &inject)
            }
            "input.html" => {
                let inp_j = state.input_hub.get_config_safe_json(Some(page_prof));
                let st_j = state.configs.get_style_safe_json(Some(page_prof));
                let inp_st = safe_json(&state.input_hub.get_status_snapshot());
                let inject = format!(
                    "<script>window.__PROFILE__=\"{page_prof}\";window.__INPUT_CONFIG__={inp_j};window.__INPUT_STATUS__={inp_st};window.__PULSE_SNAPSHOT__={snap_safe};window.__PULSE_STYLE__={st_j};</script>"
                );
                render_split_html(&cached, "<!--INPUT_CONFIG-->", &inject)
            }
            _ => {
                let main_j = state.configs.get_cam_safe_json(Some("main"), Some("companion"));
                let hand_j = state.configs.get_cam_safe_json(Some("hand"), Some("companion"));
                let presets_j = state.configs.get_presets_safe_json();
                let stage_j = state.configs.get_stage_safe_json();
                let gear_j = state.configs.get_gear_safe_json(Some("companion"));
                let inp_j = state.input_hub.get_config_safe_json(Some("companion"));
                let ov_st = safe_json(&state.overlay_mgr.get_status());
                let st_j = state.configs.get_style_safe_json(Some("companion"));
                let inject = format!(
                    "<script>window.__PROFILE__=\"companion\";window.__STAGE_PRESETS__={presets_j};window.__STAGE_CONFIG__={stage_j};window.__GEAR_CONFIG__={gear_j};window.__CAM_SLOTS__={{\"main\":{main_j},\"hand\":{hand_j}}};window.__INPUT_CONFIG__={inp_j};window.__NATIVE_OVERLAY_STATUS__={ov_st};window.__PULSE_SNAPSHOT__={snap_safe};window.__PULSE_STYLE__={st_j};</script>"
                );
                render_split_html(&cached, "<!--STAGE_CONFIG-->", &inject)
            }
        };
        return write_http_response(
            stream,
            200,
            Some("text/html; charset=utf-8"),
            &[("Cache-Control", "no-cache, no-store, must-revalidate")],
            rendered.as_bytes(),
            false,
            ka,
        );
    }

    // Heart rate endpoints
    if p == "/heartrate" || p == "/api/hr" {
        let wait = query_param(query, "wait");
        if matches!(wait.as_deref(), Some("1") | Some("true")) {
            let after_seq = query_param(query, "after")
                .and_then(|s| s.parse::<u64>().ok())
                .unwrap_or_else(|| state.current_snapshot_json().1);
            state.broker.wait_hr_after(after_seq, Duration::from_secs(20));
        }
        let (snap_json, _) = state.current_snapshot_json();
        return send_json_str(stream, 200, &snap_json, is_head, ka);
    }
    if p == "/json" {
        let (cur, _, _) = state.current_snapshot();
        let bpm = cur.get("bpm").and_then(|v| v.as_i64()).unwrap_or(0);
        let ts = cur.get("ts").and_then(|v| v.as_i64()).unwrap_or_else(now_ms);
        let iso = DateTime::<Utc>::from_timestamp_millis(ts)
            .map(|dt| dt.to_rfc3339_opts(SecondsFormat::Millis, true))
            .unwrap_or_else(|| Utc::now().to_rfc3339_opts(SecondsFormat::Millis, true));
        return send_json_val(stream, 200, &json!({"bpm": bpm, "measured_at": iso}), is_head, ka);
    }
    if p == "/heartrate.js" {
        let raw_cb = query_param(query, "callback").unwrap_or(Cow::Borrowed(""));
        let cb: &str = if !raw_cb.is_empty()
            && raw_cb.len() <= 64
            && raw_cb
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'.')
        {
            raw_cb.as_ref()
        } else {
            "__pulseJsonp"
        };
        let (snap_json, _) = state.current_snapshot_json();
        let body = format!("window[\"{cb}\"]&&window[\"{cb}\"]({snap_json});");
        return write_http_response(
            stream,
            200,
            Some("application/javascript; charset=utf-8"),
            &[],
            body.as_bytes(),
            is_head,
            ka,
        );
    }

    if p == "/api/push" && req.method == "POST" {
        let Some(body) = parse_body_json(&req.body) else {
            return send_json_val(stream, 400, &json!({"ok": false, "error": "Invalid JSON"}), is_head, ka);
        };
        let snap = if body.get("type").and_then(|v| v.as_str()) == Some("snapshot") {
            body.get("data").unwrap_or(&body)
        } else {
            &body
        };
        state.set_mock_enabled(false, None);
        state.apply_incoming_snapshot(snap);
        let (_, seq) = state.current_snapshot_json();
        let st_j = state.configs.get_style_json(Some("obs"));
        let resp = format!("{{\"ok\":true,\"seq\":{seq},\"style\":{st_j}}}");
        return send_json_str(stream, 200, &resp, is_head, ka);
    }

    if p == "/api/style" {
        let mut prof = sanitize_profile(query_param(query, "profile").as_deref());
        if req.method == "POST" {
            if let Some(body) = parse_body_json(&req.body) {
                if let Some(bp) = body.get("profile").and_then(|v| v.as_str()) {
                    prof = sanitize_profile(Some(bp));
                }
                if state.configs.update_style(Some(prof), &body, false).is_some() {
                    state.broadcast_style(prof, None);
                    if prof == "obs" {
                        state.obs_sync.schedule_sync(Some("pulse"));
                    }
                }
            }
        }
        return send_json_str(stream, 200, &state.configs.get_style_json(Some(prof)), is_head, ka);
    }

    if p == "/api/cam-config" {
        let mut slot = sanitize_cam_slot(query_param(query, "slot").as_deref());
        let mut prof = sanitize_profile(query_param(query, "profile").as_deref());
        if req.method == "POST" {
            if let Some(body) = parse_body_json(&req.body) {
                if let Some(bs) = body.get("slot").and_then(|v| v.as_str()) {
                    slot = sanitize_cam_slot(Some(bs));
                }
                if let Some(bp) = body.get("profile").and_then(|v| v.as_str()) {
                    prof = sanitize_profile(Some(bp));
                }
                if state.configs.update_cam(Some(&slot), Some(prof), &body, false).is_some() {
                    state.broadcast_cam(&slot, prof, None);
                    if prof == "obs" {
                        state.obs_sync.schedule_sync(Some(if slot == "hand" {
                            "cam-hand"
                        } else {
                            "cam-main"
                        }));
                    }
                }
            }
        }
        return send_json_str(stream, 200, &state.configs.get_cam_json(Some(&slot), Some(prof)), is_head, ka);
    }

    if p == "/api/gear-config" {
        let mut prof = sanitize_profile(query_param(query, "profile").as_deref());
        if req.method == "POST" {
            if let Some(body) = parse_body_json(&req.body) {
                if let Some(bp) = body.get("profile").and_then(|v| v.as_str()) {
                    prof = sanitize_profile(Some(bp));
                }
                if state.configs.update_gear(Some(prof), &body, false).is_some() {
                    state.broadcast_gear(prof, None);
                    if prof == "obs" {
                        state.obs_sync.schedule_sync(Some("gear"));
                    }
                }
            }
        }
        return send_json_str(stream, 200, &state.configs.get_gear_json(Some(prof)), is_head, ka);
    }

    if p == "/api/stage-config" {
        if req.method == "POST" {
            if let Some(body) = parse_body_json(&req.body) {
                if state.configs.update_stage(&body, false).is_some() {
                    state.broadcast_stage(None, Some("companion"));
                }
            }
        }
        return send_json_str(stream, 200, &state.configs.get_stage_json(), is_head, ka);
    }

    if p == "/api/sync-profile" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let src = sanitize_profile(body.get("from").and_then(|v| v.as_str()).or(Some("obs")));
        let dst = sanitize_profile(body.get("to").and_then(|v| v.as_str()).or(Some("companion")));
        if src != dst {
            for slot in ["main", "hand"] {
                let mut c = state.configs.get_cam(Some(slot), Some(src));
                if let Some(o) = c.as_object_mut() {
                    o.insert("editorId".into(), json!(""));
                }
                if state.configs.update_cam(Some(slot), Some(dst), &c, false).is_some() {
                    state.broadcast_cam(slot, dst, None);
                }
            }
            let mut inp = state.input_hub.get_config(Some(src));
            if let Some(o) = inp.as_object_mut() {
                o.insert("editorId".into(), json!(""));
            }
            state.input_hub.update_config(&inp, None, Some(dst));
            let mut g = state.configs.get_gear(Some(src));
            if let Some(o) = g.as_object_mut() {
                o.insert("editorId".into(), json!(""));
            }
            if state.configs.update_gear(Some(dst), &g, false).is_some() {
                state.broadcast_gear(dst, None);
            }
            let mut s = state.configs.get_style(Some(src));
            if let Some(o) = s.as_object_mut() {
                o.insert("editorId".into(), json!(""));
            }
            if state.configs.update_style(Some(dst), &s, false).is_some() {
                state.broadcast_style(dst, None);
            }
            if dst == "obs" {
                state.obs_sync.schedule_sync(None);
            }
        }
        return send_json_val(
            stream,
            200,
            &json!({"ok": true, "from": src, "to": dst, "snapshot": state.capture_preset_snapshot(dst)}),
            is_head,
            ka,
        );
    }

    // Stage presets
    if p == "/api/stage-presets" && req.method == "GET" {
        let mut out = state.configs.get_presets();
        if let Some(o) = out.as_object_mut() {
            o.insert("ok".into(), json!(true));
        }
        return send_json_val(stream, 200, &out, is_head, ka);
    }
    if (p == "/api/stage-presets/save" || p == "/api/stage-presets") && req.method == "POST" {
        let Some(body) = parse_body_json(&req.body).filter(|v| v.is_object()) else {
            return send_json_val(stream, 400, &json!({"ok": false, "error": "Invalid JSON"}), is_head, ka);
        };
        let target_id = sanitize_preset_id(body.get("id").and_then(|v| v.as_str()));
        let now = now_ms();
        let raw_snap = body
            .get("snapshot")
            .filter(|v| v.is_object())
            .cloned()
            .unwrap_or_else(|| state.capture_preset_snapshot("companion"));
        let comp_style = state.configs.get_style(Some("companion"));
        let clean_wrapper = sanitize_stage_preset_store(
            &json!({"presets": [{"id": if target_id.is_empty() { "tmp" } else { &target_id }, "name": "tmp", "snapshot": raw_snap}]}),
            &comp_style,
        );
        let clean_snap = clean_wrapper["presets"]
            .get(0)
            .and_then(|p| p.get("snapshot"))
            .cloned()
            .unwrap_or_else(|| state.capture_preset_snapshot("companion"));

        let mut store = state.configs.get_presets();
        let presets = store["presets"].as_array_mut().unwrap();
        let existing_idx = if !target_id.is_empty() {
            presets
                .iter()
                .position(|x| x.get("id").and_then(|v| v.as_str()) == Some(target_id.as_str()))
        } else {
            None
        };
        let saved_entry = if let Some(idx) = existing_idx {
            let item = &mut presets[idx];
            if let Some(nm) = body.get("name").and_then(|v| v.as_str()).filter(|s| !s.trim().is_empty()) {
                let prev_nm = item.get("name").and_then(|v| v.as_str()).unwrap_or("未命名方案").to_string();
                item["name"] = json!(sanitize_preset_name(Some(nm), &prev_nm));
            }
            item["snapshot"] = clean_snap;
            item["updatedAt"] = json!(now);
            item.clone()
        } else {
            if presets.len() >= MAX_STAGE_PRESETS {
                return send_json_val(
                    stream,
                    400,
                    &json!({"ok": false, "error": format!("预设数量已达上限 ({MAX_STAGE_PRESETS})")}),
                    is_head,
                    ka,
                );
            }
            let seq_r = state.preset_rand_seq.fetch_add(1, Ordering::Relaxed);
            let mut new_id = if !target_id.is_empty() {
                target_id
            } else {
                format!("preset-{:x}-{:04x}", now, (now as u64 ^ (seq_r * 7919)) & 0xFFFF)
            };
            if presets.iter().any(|x| x.get("id").and_then(|v| v.as_str()) == Some(new_id.as_str())) {
                new_id = format!("preset-{:x}-{:04x}", now, ((now as u64) + seq_r + 13) & 0xFFFF);
            }
            let fb_name = format!("方案 {}", presets.len() + 1);
            let entry = json!({
                "id": new_id,
                "name": sanitize_preset_name(body.get("name").and_then(|v| v.as_str()), &fb_name),
                "createdAt": now,
                "updatedAt": now,
                "snapshot": clean_snap
            });
            presets.insert(0, entry.clone());
            entry
        };
        store["activePresetId"] = saved_entry["id"].clone();
        state.configs.set_presets(store.clone());
        state.broadcast_presets();
        let mut resp = store;
        if let Some(o) = resp.as_object_mut() {
            o.insert("ok".into(), json!(true));
            o.insert("preset".into(), saved_entry);
        }
        return send_json_val(stream, 200, &resp, is_head, ka);
    }
    if p == "/api/stage-presets/apply" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let id = sanitize_preset_id(body.get("id").and_then(|v| v.as_str()));
        let mut store = state.configs.get_presets();
        let preset_opt = store["presets"]
            .as_array()
            .and_then(|arr| arr.iter().find(|x| x.get("id").and_then(|v| v.as_str()) == Some(id.as_str())).cloned());
        let Some(preset) = preset_opt else {
            return send_json_val(stream, 404, &json!({"ok": false, "error": "预设不存在"}), is_head, ka);
        };
        let snap = preset.get("snapshot").unwrap_or(&Value::Null);
        let clear_ed = |v: &Value| -> Value {
            let mut c = v.clone();
            if let Some(o) = c.as_object_mut() {
                o.insert("editorId".into(), json!(""));
            }
            c
        };
        if let Some(st) = snap.get("stage").filter(|v| v.is_object()) {
            if state.configs.update_stage(&clear_ed(st), false).is_some() {
                state.broadcast_stage(None, Some("companion"));
            }
        }
        for (slot, key) in [("main", "camMain"), ("hand", "camHand")] {
            if let Some(cv) = snap.get(key).filter(|v| v.is_object()) {
                if state.configs.update_cam(Some(slot), Some("companion"), &clear_ed(cv), false).is_some() {
                    state.broadcast_cam(slot, "companion", None);
                }
            }
        }
        if let Some(iv) = snap.get("input").filter(|v| v.is_object()) {
            state.input_hub.update_config(&clear_ed(iv), None, Some("companion"));
        }
        if let Some(gv) = snap.get("gear").filter(|v| v.is_object()) {
            if state.configs.update_gear(Some("companion"), &clear_ed(gv), false).is_some() {
                state.broadcast_gear("companion", None);
            }
        }
        if let Some(sv) = snap.get("style").filter(|v| v.is_object()) {
            if state.configs.update_style(Some("companion"), &clear_ed(sv), false).is_some() {
                state.broadcast_style("companion", None);
            }
        }
        store["activePresetId"] = preset["id"].clone();
        state.configs.set_presets(store.clone());
        state.broadcast_presets();
        let mut resp = store;
        if let Some(o) = resp.as_object_mut() {
            o.insert("ok".into(), json!(true));
            o.insert("preset".into(), preset);
            o.insert("applied".into(), state.capture_preset_snapshot("companion"));
        }
        return send_json_val(stream, 200, &resp, is_head, ka);
    }
    if p == "/api/stage-presets/rename" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let id = sanitize_preset_id(body.get("id").and_then(|v| v.as_str()));
        let mut store = state.configs.get_presets();
        let presets = store["presets"].as_array_mut().unwrap();
        let Some(item) = presets
            .iter_mut()
            .find(|x| x.get("id").and_then(|v| v.as_str()) == Some(id.as_str()))
        else {
            return send_json_val(stream, 404, &json!({"ok": false, "error": "预设不存在"}), is_head, ka);
        };
        let prev = item.get("name").and_then(|v| v.as_str()).unwrap_or("未命名方案").to_string();
        item["name"] = json!(sanitize_preset_name(body.get("name").and_then(|v| v.as_str()), &prev));
        item["updatedAt"] = json!(now_ms());
        let updated = item.clone();
        state.configs.set_presets(store.clone());
        state.broadcast_presets();
        let mut resp = store;
        if let Some(o) = resp.as_object_mut() {
            o.insert("ok".into(), json!(true));
            o.insert("preset".into(), updated);
        }
        return send_json_val(stream, 200, &resp, is_head, ka);
    }
    if p == "/api/stage-presets/delete" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let id = sanitize_preset_id(body.get("id").and_then(|v| v.as_str()));
        let mut store = state.configs.get_presets();
        let presets = store["presets"].as_array_mut().unwrap();
        let before = presets.len();
        presets.retain(|x| x.get("id").and_then(|v| v.as_str()) != Some(id.as_str()));
        if presets.len() == before {
            return send_json_val(stream, 404, &json!({"ok": false, "error": "预设不存在"}), is_head, ka);
        }
        if store.get("activePresetId").and_then(|v| v.as_str()) == Some(id.as_str()) {
            store["activePresetId"] = json!("");
        }
        state.configs.set_presets(store.clone());
        state.broadcast_presets();
        let mut resp = store;
        if let Some(o) = resp.as_object_mut() {
            o.insert("ok".into(), json!(true));
        }
        return send_json_val(stream, 200, &resp, is_head, ka);
    }
    if p == "/api/stage-presets/import" && req.method == "POST" {
        let Some(body) = parse_body_json(&req.body).filter(|v| v.is_object()) else {
            return send_json_val(stream, 400, &json!({"ok": false, "error": "Invalid JSON"}), is_head, ka);
        };
        let comp_style = state.configs.get_style(Some("companion"));
        let clean = sanitize_stage_preset_store(&body, &comp_style);
        let mut store = state.configs.get_presets();
        let mut merged: Vec<Value> = store["presets"].as_array().cloned().unwrap_or_default();
        if let Some(incoming) = clean["presets"].as_array() {
            for item in incoming {
                let iid = item.get("id").and_then(|v| v.as_str()).unwrap_or("");
                if let Some(pos) = merged.iter().position(|x| x.get("id").and_then(|v| v.as_str()) == Some(iid)) {
                    merged[pos] = item.clone();
                } else {
                    merged.push(item.clone());
                }
            }
        }
        merged.truncate(MAX_STAGE_PRESETS);
        let next_active = clean.get("activePresetId").and_then(|v| v.as_str()).unwrap_or("");
        if !next_active.is_empty() && merged.iter().any(|x| x.get("id").and_then(|v| v.as_str()) == Some(next_active)) {
            store["activePresetId"] = json!(next_active);
        }
        store["presets"] = Value::Array(merged);
        state.configs.set_presets(store.clone());
        state.broadcast_presets();
        let mut resp = store;
        if let Some(o) = resp.as_object_mut() {
            o.insert("ok".into(), json!(true));
        }
        return send_json_val(stream, 200, &resp, is_head, ka);
    }

    // Native Overlay & Spout2 controls
    if p == "/api/native-overlay/status" {
        return send_json_val(stream, 200, &state.overlay_mgr.get_status(), is_head, ka);
    }
    if p == "/api/native-overlay/start" && req.method == "POST" {
        let b = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let st = state.configs.get_stage();
        let opts = OverlayStartOpts {
            module: b.get("module").and_then(|v| v.as_str()).unwrap_or("composite").to_string(),
            slot: b.get("slot").and_then(|v| v.as_str()).unwrap_or("main").to_string(),
            width: b.get("width").and_then(|v| v.as_i64())
                .unwrap_or_else(|| st.get("canvasW").and_then(|v| v.as_i64()).unwrap_or(1920)),
            height: b.get("height").and_then(|v| v.as_i64())
                .unwrap_or_else(|| st.get("canvasH").and_then(|v| v.as_i64()).unwrap_or(1080)),
            edit: b.get("edit").and_then(|v| v.as_bool())
                .unwrap_or_else(|| st.get("editMode").and_then(|v| v.as_bool()).unwrap_or(false)),
            spout: b.get("spout").and_then(|v| v.as_bool()).unwrap_or(false),
            headless: b.get("headless").and_then(|v| v.as_bool()).unwrap_or(false),
            spout_name: b.get("spoutName").and_then(|v| v.as_str()).unwrap_or("").to_string(),
        };
        return send_json_val(stream, 200, &state.overlay_mgr.start(opts), is_head, ka);
    }
    if p == "/api/native-overlay/stop" && req.method == "POST" {
        return send_json_val(stream, 200, &state.overlay_mgr.stop(), is_head, ka);
    }
    if p == "/api/native-overlay/toggle-edit" && req.method == "POST" {
        let b = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let mut cur = state.configs.get_stage();
        let cur_edit = cur.get("editMode").and_then(|v| v.as_bool()).unwrap_or(false);
        let next_edit = b.get("editMode").and_then(|v| v.as_bool()).unwrap_or(!cur_edit);
        if let Some(o) = cur.as_object_mut() {
            o.insert("editMode".into(), json!(next_edit));
        }
        state.configs.update_stage(&cur, false);
        state.broadcast_stage(None, None);
        let updated = state.configs.get_stage();
        return send_json_val(
            stream,
            200,
            &json!({
                "editMode": updated.get("editMode").and_then(|v| v.as_bool()).unwrap_or(next_edit),
                "stage": updated,
                "overlay": state.overlay_mgr.get_status()
            }),
            is_head,
            ka,
        );
    }

    if p == "/api/desktop-shortcut" && req.method == "POST" {
        #[cfg(not(windows))]
        {
            return send_json_val(stream, 400, &json!({"ok": false, "error": "仅支持 Windows 创建桌面快捷方式"}), is_head, ka);
        }
        #[cfg(windows)]
        {
            let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
            let script_path = state.repo_root.join("scripts").join("install-desktop-shortcuts.ps1");
            let mut cmd = Command::new("powershell.exe");
            cmd.arg("-NoProfile")
                .arg("-ExecutionPolicy")
                .arg("Bypass")
                .arg("-File")
                .arg(&script_path);
            if let Ok(desk_dir) = env::var("DESKTOP_SHORTCUT_DIR") {
                if !desk_dir.trim().is_empty() {
                    cmd.arg("-DesktopDir").arg(desk_dir);
                }
            }
            if body.get("includeConsole").and_then(|v| v.as_bool()) == Some(true) {
                cmd.arg("-IncludeConsole");
            }
            cmd.creation_flags(CREATE_NO_WINDOW)
                .stdin(Stdio::null())
                .stdout(Stdio::piped())
                .stderr(Stdio::piped());
            match cmd.output() {
                Ok(out) if out.status.success() => {
                    let stdout = String::from_utf8_lossy(&out.stdout).trim().to_string();
                    return send_json_val(
                        stream,
                        200,
                        &json!({
                            "ok": true,
                            "shortcutName": "启动直播伴侣透明屏.lnk",
                            "shortcuts": ["启动直播伴侣透明屏.lnk", "直播伴侣控制台.lnk"],
                            "output": stdout
                        }),
                        is_head,
                        ka,
                    );
                }
                Ok(out) => {
                    let stderr = String::from_utf8_lossy(&out.stderr).trim().to_string();
                    let err_msg = if stderr.is_empty() { "创建桌面快捷方式失败".to_string() } else { stderr };
                    return send_json_val(stream, 500, &json!({"ok": false, "error": err_msg}), is_head, ka);
                }
                Err(e) => {
                    return send_json_val(stream, 500, &json!({"ok": false, "error": e.to_string()}), is_head, ka);
                }
            }
        }
    }

    if p == "/api/input-config" {
        let mut prof = sanitize_profile(query_param(query, "profile").as_deref());
        if req.method == "POST" {
            if let Some(body) = parse_body_json(&req.body) {
                if let Some(bp) = body.get("profile").and_then(|v| v.as_str()) {
                    prof = sanitize_profile(Some(bp));
                }
                state.input_hub.update_config(&body, None, Some(prof));
                if prof == "obs" {
                    state.obs_sync.schedule_sync(Some("input"));
                }
            }
        }
        return send_json_str(stream, 200, &state.input_hub.get_config_json(Some(prof)), is_head, ka);
    }

    // Automatic OBS Spout2 plugin detection, installation & 1-click zero-copy setup
    if p == "/api/spout-plugin/status" {
        let info = spout_plugin::detect_obs_spout_status();
        return send_json_val(stream, 200, &spout_plugin::status_to_json(&info), is_head, ka);
    }
    if p == "/api/spout-plugin/install" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let force = body.get("force").and_then(|v| v.as_bool()).unwrap_or(false);
        return send_json_val(stream, 200, &spout_plugin::install_obs_spout_plugin(force), is_head, ka);
    }
    if p == "/api/obs-sync/setup-spout" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let spout_name = body
            .get("spoutName")
            .and_then(|v| v.as_str())
            .filter(|s| !s.trim().is_empty())
            .unwrap_or("OBS-Streamer-Suite");
        let source_name = body
            .get("sourceName")
            .and_then(|v| v.as_str())
            .filter(|s| !s.trim().is_empty())
            .unwrap_or("OBS Suite 零拷贝层");
        let hide_browsers = body
            .get("hideBrowserSources")
            .and_then(|v| v.as_bool())
            .unwrap_or(false);
        let auto_install = body
            .get("autoInstallPlugin")
            .and_then(|v| v.as_bool())
            .unwrap_or(true);

        // 1. Auto-detect & auto-install official obs-spout2-plugin if missing
        let before = spout_plugin::detect_obs_spout_status();
        let plugin_res = if !before.plugin_installed && auto_install {
            spout_plugin::install_obs_spout_plugin(false)
        } else {
            let mut st = spout_plugin::status_to_json(&before);
            if let Some(o) = st.as_object_mut() {
                o.insert("alreadyInstalled".into(), json!(before.plugin_installed));
                o.insert("restartObsRequired".into(), json!(false));
            }
            st
        };
        let plugin_newly_installed = plugin_res
            .get("installedVersion")
            .and_then(|v| v.as_str())
            .is_some();
        let plugin_ok = plugin_res.get("installed").and_then(|v| v.as_bool()).unwrap_or(false);

        // 2. Start headless D3D11 Spout2 zero-copy sender
        let st = state.configs.get_stage();
        let overlay_res = state.overlay_mgr.start(OverlayStartOpts {
            module: "composite".into(),
            slot: "main".into(),
            width: body
                .get("width")
                .and_then(|v| v.as_i64())
                .unwrap_or_else(|| st.get("canvasW").and_then(|v| v.as_i64()).unwrap_or(1920)),
            height: body
                .get("height")
                .and_then(|v| v.as_i64())
                .unwrap_or_else(|| st.get("canvasH").and_then(|v| v.as_i64()).unwrap_or(1080)),
            edit: false,
            spout: true,
            headless: true,
            spout_name: spout_name.to_string(),
        });
        let overlay_running = overlay_res.get("running").and_then(|v| v.as_bool()).unwrap_or(false);

        // 3. Auto-create/update OBS spout_capture source if OBS WebSocket is reachable
        let obs_res = state
            .obs_sync
            .setup_spout_source(spout_name, source_name, hide_browsers);
        let obs_ok = obs_res.get("ok").and_then(|v| v.as_bool()).unwrap_or(false);
        let restart_obs = plugin_res
            .get("restartObsRequired")
            .and_then(|v| v.as_bool())
            .unwrap_or(false)
            || obs_res
                .get("restartObsRequired")
                .and_then(|v| v.as_bool())
                .unwrap_or(false);

        let message = if !overlay_running {
            format!(
                "Spout2 渲染进程启动失败: {}",
                overlay_res
                    .get("lastError")
                    .and_then(|v| v.as_str())
                    .unwrap_or("未知错误")
            )
        } else if !plugin_ok {
            format!(
                "Spout2 零拷贝渲染已启动（{}），但自动安装 OBS Spout2 插件失败：{}",
                spout_name,
                plugin_res
                    .get("error")
                    .and_then(|v| v.as_str())
                    .unwrap_or("网络异常")
            )
        } else if obs_ok {
            let sc = obs_res.get("sceneName").and_then(|v| v.as_str()).unwrap_or("当前场景");
            format!("⚡ Spout2 零拷贝已全自动接入！已在 OBS 场景「{sc}」就绪「{source_name}」（Premultiplied 透明）")
        } else if restart_obs || plugin_newly_installed {
            format!(
                "⚡ 已自动安装 OBS Spout2 插件并启动零拷贝渲染（{spout_name}）！请重启一次 OBS，之后再点一次即可自动建源。"
            )
        } else {
            format!(
                "⚡ Spout2 零拷贝已启动（{spout_name}，OBS 插件已就绪）。在 OBS 点「+ → Spout2 Capture」选 {spout_name}（合成模式 Premultiplied），或在控制页启用 OBS WebSocket 可自动建源。"
            )
        };

        return send_json_val(
            stream,
            200,
            &json!({
                "ok": overlay_running,
                "plugin": plugin_res,
                "overlay": overlay_res,
                "obs": obs_res,
                "restartObsRequired": restart_obs,
                "message": message
            }),
            is_head,
            ka,
        );
    }

    if p == "/api/obs-sync/status" {
        return send_json_val(stream, 200, &state.obs_sync.get_status(), is_head, ka);
    }
    if p == "/api/obs-sync/config" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or(Value::Null);
        return send_json_val(stream, 200, &state.obs_sync.update_config(&body), is_head, ka);
    }
    if p == "/api/obs-sync/sync" && req.method == "POST" {
        let body = parse_body_json(&req.body).unwrap_or_else(|| json!({}));
        let widget = body.get("widget").and_then(|v| v.as_str());
        let reset_transform = body.get("resetTransform").and_then(|v| v.as_bool()).unwrap_or(false);
        let auto_connect = body.get("autoConnect").and_then(|v| v.as_bool()).unwrap_or(true);
        return send_json_val(
            stream,
            200,
            &state.obs_sync.sync_now(widget, reset_transform, auto_connect),
            is_head,
            ka,
        );
    }
    if p == "/api/obs-sync/disconnect" && req.method == "POST" {
        return send_json_val(
            stream,
            200,
            &json!({"ok": true, "status": state.obs_sync.disconnect()}),
            is_head,
            ka,
        );
    }

    if p == "/api/input-status" {
        return send_json_val(stream, 200, &state.input_hub.get_status_snapshot(), is_head, ka);
    }
    if p == "/api/input-event" {
        if req.method != "POST" {
            return send_json_val(stream, 405, &json!({"ok": false, "error": "Method Not Allowed"}), is_head, ka);
        }
        let b = parse_body_json(&req.body).unwrap_or(Value::Null);
        let handled = if let Some(arr) = b.get("events").and_then(|v| v.as_array()) {
            let mut any = false;
            for ev in arr {
                if state.input_hub.handle_agent_payload(ev, "http") {
                    any = true;
                }
            }
            any
        } else {
            state.input_hub.handle_agent_payload(&b, "http")
        };
        let status = if handled { 200 } else { 400 };
        return send_json_val(
            stream,
            status,
            &json!({"ok": handled, "status": state.input_hub.get_status_snapshot()}),
            is_head,
            ka,
        );
    }

    if p == "/api/history" {
        if req.method == "DELETE" {
            state.history.clear();
        }
        let range = query_param(query, "range").unwrap_or(Cow::Borrowed("all"));
        let end_ms = query_param(query, "end").and_then(|s| s.parse::<i64>().ok());
        let (mid_th, high_th) = state.configs.obs_bpm_thresholds();
        let payload = state.history.query_json_cached(&range, 420, end_ms, mid_th, high_th);
        return send_json_str(stream, 200, &payload, is_head, ka);
    }
    if p == "/api/history/clear" {
        if req.method == "POST" || req.method == "DELETE" {
            state.history.clear();
        }
        return send_json_val(stream, 200, &json!({"ok": true}), is_head, ka);
    }

    if p == "/api/mock" {
        let en = query_param(query, "enable");
        let bpm = query_param(query, "bpm").and_then(|s| s.parse::<i64>().ok());
        if matches!(en.as_deref(), Some("1") | Some("true")) {
            state.set_mock_enabled(true, bpm);
        } else if matches!(en.as_deref(), Some("0") | Some("false")) {
            state.set_mock_enabled(false, None);
        } else if bpm.is_some() {
            state.set_mock_enabled(true, bpm);
        }
        let (snap_json, _) = state.current_snapshot_json();
        return send_json_str(stream, 200, &snap_json, is_head, ka);
    }

    if p == "/api/health" {
        let snap = state.input_hub.get_status_snapshot();
        let (bpm, connected, mock) = state.current_health_fields();
        let (viewers, phone_relays) = state.broker.counts();
        let lan_ips = list_physical_ips(false);
        return send_json_val(
            stream,
            200,
            &json!({
                "ok": true,
                "engine": "rust-native",
                "port": state.server_port.load(Ordering::Relaxed),
                "lanIps": lan_ips,
                "viewers": viewers,
                "phoneRelays": phone_relays,
                "bpm": bpm,
                "connected": connected,
                "mock": mock,
                "input": {
                    "agentConnected": snap.get("agentConnected").and_then(|v| v.as_bool()).unwrap_or(false),
                    "mode": snap.get("mode").and_then(|v| v.as_str()).unwrap_or("none"),
                    "desktop": snap.get("desktop").and_then(|v| v.as_str()).unwrap_or(""),
                    "eventCount": snap.get("eventCount").and_then(|v| v.as_u64()).unwrap_or(0),
                    "kps": snap.get("kps").and_then(|v| v.as_u64()).unwrap_or(0),
                    "apm": snap.get("apm").and_then(|v| v.as_u64()).unwrap_or(0)
                },
                "nativeOverlay": state.overlay_mgr.get_status(),
                "obsSync": state.obs_sync.get_status()
            }),
            is_head,
            ka,
        );
    }

    if matches!(p, "/app-debug.apk" | "/download" | "/release.apk") {
        let rel = state.repo_root.join("android/app/build/outputs/apk/release/app-release.apk");
        let dbg = state.repo_root.join("android/app/build/outputs/apk/debug/app-debug.apk");
        let chosen = if rel.is_file() && p != "/app-debug.apk" {
            rel
        } else if rel.is_file() {
            rel
        } else {
            dbg
        };
        if !chosen.is_file() {
            return write_http_response(stream, 404, Some("text/plain"), &[], b"APK not built", is_head, ka);
        }
        let Ok(bytes) = fs::read(&chosen) else {
            return write_http_response(stream, 404, Some("text/plain"), &[], b"APK not built", is_head, ka);
        };
        let fname = if chosen.to_string_lossy().contains("release") {
            "MiBandPulse-v1.3.0-release.apk"
        } else {
            "MiBandPulse-v1.3.0-debug.apk"
        };
        let disp = format!("attachment; filename=\"{fname}\"");
        return write_http_response(
            stream,
            200,
            Some("application/vnd.android.package-archive"),
            &[("Content-Disposition", &disp), ("Cache-Control", "no-store")],
            &bytes,
            is_head,
            ka,
        );
    }

    write_http_response(stream, 404, Some("text/plain"), &[], b"Not Found", is_head, ka)
}

fn run_self_test() -> i32 {
    let cases = match run_codec_self_test() {
        Ok(n) => n,
        Err(e) => {
            eprintln!("{{\"ok\":false,\"error\":\"{e}\"}}");
            return 1;
        }
    };
    let acc = ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==");
    if acc != "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=" {
        eprintln!("{{\"ok\":false,\"error\":\"ws accept key mismatch\"}}");
        return 2;
    }
    let cls = classify_obs_browser_url("http://127.0.0.1:3030/input?part=kbd&obs=1", 3030);
    if cls.as_ref().map(|c| (c.widget, c.part)) != Some(("input", "kbd")) {
        eprintln!("{{\"ok\":false,\"error\":\"obs url classify failed\"}}");
        return 3;
    }
    let sz = compute_widget_obs_size(
        "pulse",
        &configs::default_style(),
        &configs::default_cam_config("main"),
        &configs::default_cam_config("hand"),
        &configs::default_input_config(),
        &configs::default_gear_config(),
        "all",
    );
    if !matches!(sz, Some((w, h)) if (500..=600).contains(&w) && h > 100) {
        eprintln!("{{\"ok\":false,\"error\":\"obs widget size calc failed\"}}");
        return 4;
    }
    println!(
        "{}",
        json!({
            "ok": true,
            "selfTest": "passed",
            "engine": "rust-native",
            "rawInputCases": cases
        })
    );
    0
}

#[cfg(windows)]
static CTRL_STOP: Mutex<Option<Arc<AtomicBool>>> = Mutex::new(None);

#[cfg(windows)]
unsafe extern "system" fn console_ctrl_handler(_ctrl_type: u32) -> i32 {
    if let Ok(g) = CTRL_STOP.lock() {
        if let Some(ref flag) = *g {
            flag.store(true, Ordering::Relaxed);
            return 1;
        }
    }
    0
}

#[cfg(windows)]
fn install_ctrl_handler(stop: Arc<AtomicBool>) {
    #[link(name = "kernel32")]
    extern "system" {
        fn SetConsoleCtrlHandler(
            handler: Option<unsafe extern "system" fn(u32) -> i32>,
            add: i32,
        ) -> i32;
    }
    if let Ok(mut g) = CTRL_STOP.lock() {
        *g = Some(stop);
    }
    unsafe {
        SetConsoleCtrlHandler(Some(console_ctrl_handler), 1);
    }
}

fn main() {
    let args: Vec<String> = env::args().skip(1).collect();
    if args.iter().any(|a| a == "--self-test") {
        process::exit(run_self_test());
    }
    if args.iter().any(|a| a == "--check-obs-spout") {
        let info = spout_plugin::detect_obs_spout_status();
        println!("{}", spout_plugin::status_to_json(&info));
        process::exit(0);
    }
    if args.iter().any(|a| a == "--install-obs-spout") {
        let force = args.iter().any(|a| a == "--force");
        let res = spout_plugin::install_obs_spout_plugin(force);
        println!("{res}");
        let ok = res.get("ok").and_then(|v| v.as_bool()).unwrap_or(false);
        process::exit(if ok { 0 } else { 1 });
    }
    if args.iter().any(|a| a == "--bench-core") {
        let (overlay_dir, _) = resolve_overlay_and_repo();
        let hist_dir = env::var("HISTORY_DIR")
            .ok()
            .filter(|s| !s.trim().is_empty())
            .map(PathBuf::from)
            .unwrap_or_else(|| overlay_dir.join("data"));
        let t0 = Instant::now();
        let store = HistoryStore::new(hist_dir, 30_000);
        let load_ms = t0.elapsed().as_secs_f64() * 1000.0;

        let t1 = Instant::now();
        let mut total_bytes = 0usize;
        let base_now = now_ms();
        for i in 0..200i64 {
            let s = store.query_json_cached("6h", 420, Some(base_now - i * 1000), 92, 105);
            total_bytes += std::hint::black_box(s.len());
        }
        let hist_query_6h_ms = t1.elapsed().as_secs_f64() * 1000.0 / 200.0;

        let t1b = Instant::now();
        let mut total_all_bytes = 0usize;
        for _ in 0..200 {
            let n = store.bench_query_uncached("all", None, 92, 105);
            total_all_bytes += std::hint::black_box(n);
        }
        let hist_query_all_ms = t1b.elapsed().as_secs_f64() * 1000.0 / 200.0;

        let t2 = Instant::now();
        let mut dec = rawinput::InputDecoder::default();
        let mut decoded = 0usize;
        for i in 0..100_000u32 {
            let pkt = std::hint::black_box(rawinput::RawKeyPacket {
                make_code: 0x11,
                flags: if (i & 1) == 0 { 0 } else { rawinput::RI_KEY_BREAK },
                v_key: b'W' as u16,
            });
            if let Some(ev) = dec.decode_keyboard(pkt, true) {
                decoded += std::hint::black_box(ev.code.len());
            }
        }
        let codec_100k_ms = t2.elapsed().as_secs_f64() * 1000.0;

        let sample = std::hint::black_box(
            br#"{"type":"input_event","kind":"key","code":"W","down":true,"delta":0,"kps":12,"apm":240,"ts":1796734400000}"#,
        );
        let t3 = Instant::now();
        let mut ws_stack_bytes = 0usize;
        let mut stack_buf = [0u8; 256];
        for _ in 0..100_000 {
            if let Some(n) = encode_ws_text_stack(std::hint::black_box(sample), &mut stack_buf) {
                ws_stack_bytes += std::hint::black_box(stack_buf[n - 1] as usize + n);
            }
        }
        let ws_stack_100k_ms = t3.elapsed().as_secs_f64() * 1000.0;

        let t3b = Instant::now();
        let mut ws_reuse_bytes = 0usize;
        let mut reuse_buf = Vec::with_capacity(256);
        for _ in 0..100_000 {
            encode_ws_text_into(&mut reuse_buf, std::hint::black_box(sample));
            ws_reuse_bytes += std::hint::black_box(reuse_buf.len());
        }
        let ws_reuse_100k_ms = t3b.elapsed().as_secs_f64() * 1000.0;

        println!(
            "{}",
            json!({
                "ok": true,
                "csvLoadMs": (load_ms * 1000.0).round() / 1000.0,
                "histQuery6hAvgMs": (hist_query_6h_ms * 1000.0).round() / 1000.0,
                "histQueryAllUncachedAvgMs": (hist_query_all_ms * 1000.0).round() / 1000.0,
                "codec100kMs": (codec_100k_ms * 1000.0).round() / 1000.0,
                "wsEncodeStack100kMs": (ws_stack_100k_ms * 1000.0).round() / 1000.0,
                "wsEncodeReuse100kMs": (ws_reuse_100k_ms * 1000.0).round() / 1000.0,
                "decoded": decoded,
                "sink": total_bytes + total_all_bytes + ws_stack_bytes + ws_reuse_bytes
            })
        );
        process::exit(0);
    }

    let demo_on_start = args.iter().any(|a| a == "--demo")
        || env::var("DEMO").ok().as_deref() == Some("1");
    let port: u16 = env::var("PORT")
        .ok()
        .and_then(|s| s.trim().parse::<u16>().ok())
        .unwrap_or(3030);
    let discovery_port: u16 = env::var("DISCOVERY_PORT")
        .ok()
        .and_then(|s| s.trim().parse::<u16>().ok())
        .unwrap_or(3031);
    let auto_spawn_input = env::var("AUTO_SPAWN_INPUT_AGENT").ok().as_deref() != Some("0");
    let disable_udp = env::var("DISABLE_UDP_DISCOVERY").ok().as_deref() == Some("1");
    let disable_obs_sync = env::var("DISABLE_OBS_SYNC").ok().as_deref() == Some("1");

    let (overlay_dir, repo_root) = resolve_overlay_and_repo();
    let history_dir = env::var("HISTORY_DIR")
        .ok()
        .filter(|s| !s.trim().is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| overlay_dir.join("data"));

    let listener = match TcpListener::bind(("0.0.0.0", port)) {
        Ok(l) => l,
        Err(e) if e.kind() == io::ErrorKind::AddrInUse => {
            eprintln!(
                "[SERVER] Port {port} is already in use (EADDRINUSE); assuming OBS Streamer Suite is already running."
            );
            process::exit(0);
        }
        Err(e) => {
            eprintln!("[SERVER ERROR] {e}");
            process::exit(1);
        }
    };
    let actual_port = listener.local_addr().map(|a| a.port()).unwrap_or(port);

    let server_port = Arc::new(AtomicU16::new(actual_port));
    let stop = Arc::new(AtomicBool::new(false));
    #[cfg(windows)]
    install_ctrl_handler(Arc::clone(&stop));

    let broker = HubBroker::new();
    let configs = ConfigManager::new(history_dir.clone());
    let history = Arc::new(HistoryStore::new(history_dir.clone(), 30_000));
    let rawinput_bin = overlay_dir.join("bin").join("rawinput-agent.exe");
    let overlay_bin = overlay_dir.join("bin").join("suite-overlay.exe");
    let input_hub = InputHub::new(history_dir.clone(), rawinput_bin, Arc::clone(&broker));
    let overlay_mgr = NativeOverlayManager::new(overlay_bin, Arc::clone(&server_port), Arc::clone(&broker));
    let obs_sync = ObsSyncManager::new(
        history_dir,
        Arc::clone(&server_port),
        Arc::clone(&configs),
        Arc::clone(&input_hub),
        disable_obs_sync,
    );

    let init_hr = json!({
        "bpm": 0,
        "heart_rate": 0,
        "sensor_contact": Value::Null,
        "connected": false,
        "stale": true,
        "mock": false,
        "ble_state": "IDLE",
        "device": "等待手机反向推流...",
        "address": Value::Null,
        "rr_ms": [],
        "seq": 1,
        "ts": now_ms()
    });
    let init_hr_raw = serde_json::to_string(&init_hr).unwrap_or_else(|_| "{}".into());
    let (init_hr_json, init_hr_safe_json) = make_safe_arc(&init_hr_raw);

    let state = Arc::new(AppState {
        assets_dir: overlay_dir.join("assets"),
        shared_dir: overlay_dir.join("shared"),
        overlay_dir,
        repo_root,
        server_port: Arc::clone(&server_port),
        stop: Arc::clone(&stop),
        broker,
        configs,
        history,
        input_hub,
        overlay_mgr,
        obs_sync,
        hr: RwLock::new(HrSnapshotState {
            current: init_hr,
            current_json: init_hr_json,
            current_safe_json: init_hr_safe_json,
            seq: 1,
            mock_enabled: false,
            mock_fixed_bpm: None,
            mock_tick: 0,
        }),
        file_cache: RwLock::new(AHashMap::new()),
        preset_rand_seq: AtomicU64::new(1),
    });

    if demo_on_start {
        state.set_mock_enabled(true, None);
    }

    if !disable_udp {
        spawn_udp_discovery(discovery_port, Arc::clone(&server_port), Arc::clone(&stop));
    }

    // Start in-process embedded Win32 Raw Input capture (zero child process!)
    state.input_hub.start_embedded_rawinput_if_enabled(auto_spawn_input);

    // Auto-launch native overlay if configured
    let st_cfg = state.configs.get_stage();
    if st_cfg.get("autoLaunchNative").and_then(|v| v.as_bool()) == Some(true)
        && env::var("DISABLE_NATIVE_OVERLAY").ok().as_deref() != Some("1")
    {
        state.overlay_mgr.start(OverlayStartOpts {
            module: "composite".into(),
            slot: "main".into(),
            width: st_cfg.get("canvasW").and_then(|v| v.as_i64()).unwrap_or(1920),
            height: st_cfg.get("canvasH").and_then(|v| v.as_i64()).unwrap_or(1080),
            edit: false,
            spout: false,
            headless: false,
            spout_name: String::new(),
        });
    }

    // Background maintenance thread (16ms move flush + 180ms debounced config saves + 1s mock tick + 3s history flush)
    let st_maint = Arc::clone(&state);
    let _ = thread::Builder::new()
        .name("suite-maint".into())
        .spawn(move || {
            let mut last_hist_flush = Instant::now();
            let mut last_mock = Instant::now();
            while !st_maint.stop.load(Ordering::Relaxed) {
                st_maint.configs.flush_due_saves(false);
                st_maint.input_hub.tick_maintenance(false);
                if last_mock.elapsed() >= Duration::from_secs(1) {
                    last_mock = Instant::now();
                    st_maint.emit_mock_tick();
                }
                if last_hist_flush.elapsed() >= Duration::from_secs(3) {
                    last_hist_flush = Instant::now();
                    st_maint.history.flush();
                }
                thread::sleep(Duration::from_millis(16));
            }
        });

    println!("OBS Streamer Suite Server running on port {actual_port}");
    let ips = list_physical_ips(true);
    println!(
        "Local LAN IPs (enter in Phone App): {}",
        if ips.is_empty() {
            "127.0.0.1".to_string()
        } else {
            ips.join(" | ")
        }
    );
    let _ = io::stdout().flush();

    let st_accept = Arc::clone(&state);
    let stop_accept = Arc::clone(&stop);
    let _ = thread::Builder::new()
        .name("http-accept".into())
        .spawn(move || {
            for incoming in listener.incoming() {
                if stop_accept.load(Ordering::Relaxed) {
                    break;
                }
                if let Ok(stream) = incoming {
                    let st_conn = Arc::clone(&st_accept);
                    let _ = thread::Builder::new().spawn(move || handle_client(st_conn, stream));
                }
            }
        });

    while !stop.load(Ordering::Relaxed) {
        thread::sleep(Duration::from_millis(50));
    }

    state.shutdown_cleanup();
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::configs::*;

    #[test]
    fn test_config_sanitizers_match_node_spec() {
        let inp = sanitize_input_config(
            &json!({
                "layout": "ow-combat",
                "theme": "neon-purple",
                "accent": "#abc123",
                "pressBg": "not-a-color",
                "scale": 999,
                "keyboardScale": 10,
                "mouseScale": 500,
                "slant": -10,
                "mouseGap": 300,
                "borderWidth": 2.4,
                "glow": 150,
                "overallOpacity": 8,
                "idleOpacity": -12,
                "idleDelayMs": 25000,
                "idleFill": 99,
                "mouseBodyOpacity": 100,
                "fadeMs": 900,
                "showMouse": false,
                "moveSensitivity": 999,
                "bpmSync": true,
                "editorId": "inp-test-client"
            }),
            &default_input_config(),
        )
        .unwrap();
        assert_eq!(inp["layout"], "ow-combat");
        assert_eq!(inp["pressBg"], "#ffffff");
        assert_eq!(inp["scale"], 200);
        assert_eq!(inp["keyboardScale"], 50);
        assert_eq!(inp["mouseScale"], 200);
        assert_eq!(inp["borderWidth"], 2.5);
        assert_eq!(inp["mouseBodyOpacity"], 50);
        assert_eq!(inp["fadeMs"], 350);

        let migrated = sanitize_stage_config(
            &json!({"widgets": {"input": {"x": 500, "y": 720, "scale": 1.2}}}),
            &default_stage_config(),
        )
        .unwrap();
        assert_eq!(migrated["widgets"]["input-kbd"]["x"], 500);
        assert_eq!(migrated["widgets"]["input-mouse"]["x"], 780);
    }

    #[test]
    fn test_rawinput_codec_self_test() {
        assert_eq!(run_codec_self_test().unwrap(), 8);
    }

    #[test]
    fn test_obs_url_and_size() {
        assert_eq!(
            classify_obs_browser_url("http://192.168.1.50:3030/input?part=kbd&obs=1", 3030),
            Some(obs_sync::ObsSourceClass { widget: "input", part: "kbd" })
        );
        assert_eq!(classify_obs_browser_url("https://example.com/alerts", 3030), None);
        let cam_fill = compute_widget_obs_size(
            "cam-main",
            &default_style(),
            &json!({"w": 640, "h": 360, "obsFit": "fill"}),
            &default_cam_config("hand"),
            &default_input_config(),
            &default_gear_config(),
            "all",
        );
        assert_eq!(cam_fill, None);
    }

    #[test]
    fn test_net_ifaces_filters_vpn_and_prefers_matching_subnet() {
        use std::net::{IpAddr, Ipv4Addr};
        let peer = IpAddr::V4(Ipv4Addr::new(192, 168, 5, 66));
        let sorted = net_ifaces::sort_ips_for_peer(
            vec!["10.0.0.8".into(), "192.168.1.50".into(), "192.168.5.72".into()],
            peer,
        );
        assert_eq!(sorted, vec!["192.168.5.72", "192.168.1.50", "10.0.0.8"]);
    }
}
