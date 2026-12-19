use base64::Engine;
use ring::digest;
use std::io::{self, Read, Write};
use std::net::TcpStream;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, RwLock};

const WS_MAGIC: &str = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

pub fn ws_accept_key(client_key: &str) -> String {
    let mut ctx = digest::Context::new(&digest::SHA1_FOR_LEGACY_USE_ONLY);
    ctx.update(client_key.trim().as_bytes());
    ctx.update(WS_MAGIC.as_bytes());
    let d = ctx.finish();
    base64::engine::general_purpose::STANDARD.encode(d.as_ref())
}

#[inline(always)]
pub fn encode_ws_text_into(out: &mut Vec<u8>, payload: &[u8]) {
    out.clear();
    let len = payload.len();
    out.reserve(len + 10);
    out.push(0x81);
    if len <= 125 {
        out.push(len as u8);
    } else if len <= 65535 {
        out.push(126);
        out.extend_from_slice(&(len as u16).to_be_bytes());
    } else {
        out.push(127);
        out.extend_from_slice(&(len as u64).to_be_bytes());
    }
    out.extend_from_slice(payload);
}

#[inline(always)]
pub fn encode_ws_text_stack<const N: usize>(payload: &[u8], out: &mut [u8; N]) -> Option<usize> {
    let len = payload.len();
    let hdr_len = if len <= 125 { 2 } else if len <= 65535 { 4 } else { return None };
    if hdr_len + len > N {
        return None;
    }
    out[0] = 0x81;
    if len <= 125 {
        out[1] = len as u8;
    } else {
        out[1] = 126;
        let b = (len as u16).to_be_bytes();
        out[2] = b[0];
        out[3] = b[1];
    }
    out[hdr_len..hdr_len + len].copy_from_slice(payload);
    Some(hdr_len + len)
}

pub fn encode_ws_frame(opcode: u8, payload: &[u8]) -> Vec<u8> {
    let len = payload.len();
    let hdr_len = if len <= 125 {
        2
    } else if len <= 65535 {
        4
    } else {
        10
    };
    let mut out = Vec::with_capacity(hdr_len + len);
    out.push(0x80 | (opcode & 0x0f));
    if len <= 125 {
        out.push(len as u8);
    } else if len <= 65535 {
        out.push(126);
        out.extend_from_slice(&(len as u16).to_be_bytes());
    } else {
        out.push(127);
        out.extend_from_slice(&(len as u64).to_be_bytes());
    }
    out.extend_from_slice(payload);
    out
}

pub fn encode_ws_text(text: &str) -> Vec<u8> {
    encode_ws_frame(0x1, text.as_bytes())
}

pub fn encode_masked_ws_frame(opcode: u8, payload: &[u8], mask: [u8; 4]) -> Vec<u8> {
    let len = payload.len();
    let hdr_len = if len <= 125 {
        2
    } else if len <= 65535 {
        4
    } else {
        10
    };
    let mut out = Vec::with_capacity(hdr_len + 4 + len);
    out.push(0x80 | (opcode & 0x0f));
    if len <= 125 {
        out.push(0x80 | (len as u8));
    } else if len <= 65535 {
        out.push(0x80 | 126);
        out.extend_from_slice(&(len as u16).to_be_bytes());
    } else {
        out.push(0x80 | 127);
        out.extend_from_slice(&(len as u64).to_be_bytes());
    }
    out.extend_from_slice(&mask);
    for (i, &b) in payload.iter().enumerate() {
        out.push(b ^ mask[i & 3]);
    }
    out
}

pub enum WsFrameEvent {
    Text(String),
    Ping(Vec<u8>),
    Pong,
    Close(Option<u16>),
}

pub struct WsFrameReader {
    buf: Vec<u8>,
    frag_buf: Vec<u8>,
    frag_opcode: u8,
}

impl WsFrameReader {
    pub fn new(initial: Vec<u8>) -> Self {
        Self {
            buf: initial,
            frag_buf: Vec::new(),
            frag_opcode: 0,
        }
    }

    pub fn read_next<R: Read>(&mut self, reader: &mut R) -> io::Result<Option<WsFrameEvent>> {
        let mut tmp = [0u8; 4096];
        loop {
            if let Some(ev) = self.try_parse_one()? {
                return Ok(Some(ev));
            }
            match reader.read(&mut tmp) {
                Ok(0) => return Ok(None),
                Ok(n) => self.buf.extend_from_slice(&tmp[..n]),
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(e),
            }
        }
    }

    fn try_parse_one(&mut self) -> io::Result<Option<WsFrameEvent>> {
        loop {
            if self.buf.len() < 2 {
                return Ok(None);
            }
            let b0 = self.buf[0];
            let b1 = self.buf[1];
            let fin = (b0 & 0x80) != 0;
            let opcode = b0 & 0x0f;
            let masked = (b1 & 0x80) != 0;
            let mut len = (b1 & 0x7f) as usize;
            let mut offset = 2usize;
            if len == 126 {
                if self.buf.len() < 4 {
                    return Ok(None);
                }
                len = u16::from_be_bytes([self.buf[2], self.buf[3]]) as usize;
                offset = 4;
            } else if len == 127 {
                if self.buf.len() < 10 {
                    return Ok(None);
                }
                len = u64::from_be_bytes([
                    self.buf[2],
                    self.buf[3],
                    self.buf[4],
                    self.buf[5],
                    self.buf[6],
                    self.buf[7],
                    self.buf[8],
                    self.buf[9],
                ]) as usize;
                offset = 10;
            }
            if len > 4 * 1024 * 1024 {
                return Err(io::Error::new(io::ErrorKind::InvalidData, "ws frame too large"));
            }
            let mask_len = if masked { 4 } else { 0 };
            let total_frame = offset + mask_len + len;
            if self.buf.len() < total_frame {
                return Ok(None);
            }

            let mut payload = vec![0u8; len];
            let data_start = offset + mask_len;
            if masked {
                let m = [
                    self.buf[offset],
                    self.buf[offset + 1],
                    self.buf[offset + 2],
                    self.buf[offset + 3],
                ];
                for i in 0..len {
                    payload[i] = self.buf[data_start + i] ^ m[i & 3];
                }
            } else {
                payload.copy_from_slice(&self.buf[data_start..data_start + len]);
            }
            self.buf.drain(0..total_frame);

            match opcode {
                0x8 => {
                    let code = if payload.len() >= 2 {
                        Some(u16::from_be_bytes([payload[0], payload[1]]))
                    } else {
                        None
                    };
                    return Ok(Some(WsFrameEvent::Close(code)));
                }
                0x9 => return Ok(Some(WsFrameEvent::Ping(payload))),
                0xA => return Ok(Some(WsFrameEvent::Pong)),
                0x1 | 0x2 => {
                    if fin {
                        self.frag_buf.clear();
                        self.frag_opcode = 0;
                        let s = String::from_utf8_lossy(&payload).into_owned();
                        return Ok(Some(WsFrameEvent::Text(s)));
                    } else {
                        self.frag_opcode = opcode;
                        self.frag_buf = payload;
                    }
                }
                0x0 if self.frag_opcode != 0 => {
                    self.frag_buf.extend_from_slice(&payload);
                    if fin {
                        let full = std::mem::take(&mut self.frag_buf);
                        self.frag_opcode = 0;
                        let s = String::from_utf8_lossy(&full).into_owned();
                        return Ok(Some(WsFrameEvent::Text(s)));
                    }
                }
                _ => {}
            }
        }
    }
}

pub struct ViewerConn {
    pub id: u64,
    pub role: String,
    pub profile: String,
    pub wants_cam_input_pulse: bool,
    pub writer: Mutex<TcpStream>,
}

impl ViewerConn {
    #[inline(always)]
    pub fn send_raw(&self, frame: &[u8]) -> bool {
        if let Ok(mut w) = self.writer.lock() {
            w.write_all(frame).is_ok()
        } else {
            false
        }
    }
}

pub struct SseConn {
    pub id: u64,
    pub writer: Mutex<TcpStream>,
}

impl SseConn {
    pub fn send_raw(&self, data: &[u8]) -> bool {
        if let Ok(mut w) = self.writer.lock() {
            w.write_all(data).is_ok() && w.flush().is_ok()
        } else {
            false
        }
    }
}

pub struct HubBroker {
    next_id: AtomicU64,
    viewers: RwLock<Vec<Arc<ViewerConn>>>,
    phone_relays: RwLock<Vec<Arc<ViewerConn>>>,
    sse_clients: RwLock<Vec<Arc<SseConn>>>,
    hr_wait: (Mutex<u64>, Condvar),
}

impl HubBroker {
    pub fn new() -> Arc<Self> {
        Arc::new(Self {
            next_id: AtomicU64::new(1),
            viewers: RwLock::new(Vec::new()),
            phone_relays: RwLock::new(Vec::new()),
            sse_clients: RwLock::new(Vec::new()),
            hr_wait: (Mutex::new(1), Condvar::new()),
        })
    }

    pub fn alloc_id(&self) -> u64 {
        self.next_id.fetch_add(1, Ordering::Relaxed)
    }

    pub fn add_viewer(&self, conn: Arc<ViewerConn>) {
        self.viewers.write().unwrap().push(conn);
    }

    pub fn remove_viewer(&self, id: u64) {
        self.viewers.write().unwrap().retain(|c| c.id != id);
    }

    pub fn add_phone_relay(&self, conn: Arc<ViewerConn>) {
        self.phone_relays.write().unwrap().push(conn);
    }

    pub fn remove_phone_relay(&self, id: u64) {
        self.phone_relays.write().unwrap().retain(|c| c.id != id);
    }

    pub fn add_sse(&self, conn: Arc<SseConn>) {
        self.sse_clients.write().unwrap().push(conn);
    }

    pub fn remove_sse(&self, id: u64) {
        self.sse_clients.write().unwrap().retain(|c| c.id != id);
    }

    pub fn counts(&self) -> (usize, usize) {
        let v = self.viewers.read().unwrap().len() + self.sse_clients.read().unwrap().len();
        let p = self.phone_relays.read().unwrap().len();
        (v, p)
    }

    pub fn broadcast_all_viewers_and_sse(&self, snapshot_json: &str, new_seq: u64) {
        let mut dead_v = Vec::new();
        {
            let viewers = self.viewers.read().unwrap();
            if !viewers.is_empty() {
                let mut stack_buf = [0u8; 512];
                let heap_buf;
                let frame: &[u8] = if let Some(n) = encode_ws_text_stack(snapshot_json.as_bytes(), &mut stack_buf) {
                    &stack_buf[..n]
                } else {
                    heap_buf = encode_ws_text(snapshot_json);
                    &heap_buf
                };
                for v in viewers.iter() {
                    if !v.send_raw(frame) {
                        dead_v.push(v.id);
                    }
                }
            }
        }
        if !dead_v.is_empty() {
            self.viewers.write().unwrap().retain(|c| !dead_v.contains(&c.id));
        }

        let mut dead_s = Vec::new();
        {
            let sses = self.sse_clients.read().unwrap();
            if !sses.is_empty() {
                let sse_data = format!("data: {snapshot_json}\n\n");
                let bytes = sse_data.as_bytes();
                for s in sses.iter() {
                    if !s.send_raw(bytes) {
                        dead_s.push(s.id);
                    }
                }
            }
        }
        if !dead_s.is_empty() {
            self.sse_clients.write().unwrap().retain(|c| !dead_s.contains(&c.id));
        }

        let (lock, cvar) = &self.hr_wait;
        if let Ok(mut seq_g) = lock.lock() {
            *seq_g = new_seq;
            cvar.notify_all();
        }
    }

    pub fn wait_hr_after(&self, after_seq: u64, timeout: std::time::Duration) {
        let (lock, cvar) = &self.hr_wait;
        if let Ok(g) = lock.lock() {
            if *g > after_seq {
                return;
            }
            let _ = cvar.wait_timeout_while(g, timeout, |s| *s <= after_seq);
        }
    }

    pub fn broadcast_role(
        &self,
        roles: Option<&[&str]>,
        json_text: &str,
        exclude_id: Option<u64>,
        target_profile: Option<&str>,
    ) {
        let mut dead = Vec::new();
        {
            let viewers = self.viewers.read().unwrap();
            if viewers.is_empty() {
                return;
            }
            let mut frame: Option<Vec<u8>> = None;
            for v in viewers.iter() {
                if Some(v.id) == exclude_id {
                    continue;
                }
                if let Some(rs) = roles {
                    if !rs.is_empty()
                        && !rs.contains(&v.role.as_str())
                        && !matches!(v.role.as_str(), "stage" | "overlay" | "all")
                    {
                        continue;
                    }
                }
                if let Some(tp) = target_profile {
                    if v.profile != tp {
                        continue;
                    }
                }
                let f = frame.get_or_insert_with(|| encode_ws_text(json_text));
                if !v.send_raw(f) {
                    dead.push(v.id);
                }
            }
        }
        if !dead.is_empty() {
            self.viewers.write().unwrap().retain(|c| !dead.contains(&c.id));
        }
    }

    pub fn broadcast_style(&self, profile: &str, json_text: &str, exclude_id: Option<u64>) {
        let frame = encode_ws_text(json_text);
        let mut dead_v = Vec::new();
        {
            let viewers = self.viewers.read().unwrap();
            for v in viewers.iter() {
                if Some(v.id) != exclude_id && v.profile == profile && !v.send_raw(&frame) {
                    dead_v.push(v.id);
                }
            }
        }
        if !dead_v.is_empty() {
            self.viewers.write().unwrap().retain(|c| !dead_v.contains(&c.id));
        }
        if profile == "obs" {
            let mut dead_p = Vec::new();
            {
                let phones = self.phone_relays.read().unwrap();
                for p in phones.iter() {
                    if Some(p.id) != exclude_id && !p.send_raw(&frame) {
                        dead_p.push(p.id);
                    }
                }
            }
            if !dead_p.is_empty() {
                self.phone_relays.write().unwrap().retain(|c| !dead_p.contains(&c.id));
            }
        }
    }

    pub fn broadcast_phone_command(&self, json_text: &str) {
        let mut dead = Vec::new();
        {
            let phones = self.phone_relays.read().unwrap();
            if phones.is_empty() {
                return;
            }
            let frame = encode_ws_text(json_text);
            for p in phones.iter() {
                if !p.send_raw(&frame) {
                    dead.push(p.id);
                }
            }
        }
        if !dead.is_empty() {
            self.phone_relays.write().unwrap().retain(|c| !dead.contains(&c.id));
        }
    }

    /// Zero-allocation hot broadcast path for pre-encoded input WS frames (no Vec clone, no heap frame).
    pub fn broadcast_input_preencoded(&self, msg_type: &str, frame: &[u8]) {
        let mut dead = Vec::new();
        {
            let viewers = self.viewers.read().unwrap();
            if viewers.is_empty() {
                return;
            }
            for v in viewers.iter() {
                if v.role == "pulse" {
                    continue;
                }
                let matched = if v.role == "cam" {
                    v.wants_cam_input_pulse
                } else if v.role == "gear" {
                    msg_type == "input_status" || msg_type == "input_event"
                } else {
                    true
                };
                if matched && !v.send_raw(frame) {
                    dead.push(v.id);
                }
            }
        }
        if !dead.is_empty() {
            self.viewers.write().unwrap().retain(|c| !dead.contains(&c.id));
        }
    }

    pub fn broadcast_viewer_json(
        &self,
        msg_type: &str,
        cfg_profile: Option<&str>,
        json_text: &str,
        exclude_id: Option<u64>,
    ) {
        let mut dead = Vec::new();
        {
            let viewers = self.viewers.read().unwrap();
            if viewers.is_empty() {
                return;
            }
            let is_input = msg_type.starts_with("input_");
            let mut stack_buf = [0u8; 512];
            let mut stack_len = 0usize;
            let mut heap_frame: Option<Vec<u8>> = None;

            for v in viewers.iter() {
                if Some(v.id) == exclude_id {
                    continue;
                }
                if let Some(cp) = cfg_profile {
                    if v.profile != cp {
                        continue;
                    }
                }
                if v.role == "pulse" {
                    continue;
                }
                let matched = if is_input {
                    if v.role == "cam" {
                        v.wants_cam_input_pulse
                    } else if v.role == "gear" {
                        msg_type == "input_status" || msg_type == "input_event"
                    } else {
                        true
                    }
                } else {
                    matches!(v.role.as_str(), "stage" | "overlay" | "all")
                };
                if !matched {
                    continue;
                }
                let f: &[u8] = if stack_len > 0 {
                    &stack_buf[..stack_len]
                } else if let Some(ref hf) = heap_frame {
                    hf
                } else if let Some(n) = encode_ws_text_stack(json_text.as_bytes(), &mut stack_buf) {
                    stack_len = n;
                    &stack_buf[..n]
                } else {
                    heap_frame = Some(encode_ws_text(json_text));
                    heap_frame.as_deref().unwrap()
                };
                if !v.send_raw(f) {
                    dead.push(v.id);
                }
            }
        }
        if !dead.is_empty() {
            self.viewers.write().unwrap().retain(|c| !dead.contains(&c.id));
        }
    }
}
