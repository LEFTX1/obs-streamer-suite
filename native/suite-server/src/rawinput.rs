use crate::configs::{
    atomic_write_file, clamp_num, default_input_config, now_ms, sanitize_input_config,
    sanitize_profile,
};
use crate::ws::{encode_ws_text_stack, HubBroker};
use ahash::AHashMap;
use serde_json::{json, Value};
use std::collections::VecDeque;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

// Win32 RAWKEYBOARD / RAWMOUSE constants (portable for unit tests & self-test)
pub const RI_KEY_BREAK: u16 = 0x0001;
pub const RI_KEY_E0: u16 = 0x0002;
pub const RI_KEY_E1: u16 = 0x0004;

pub const RI_MOUSE_LEFT_DOWN: u16 = 0x0001;
pub const RI_MOUSE_LEFT_UP: u16 = 0x0002;
pub const RI_MOUSE_RIGHT_DOWN: u16 = 0x0004;
pub const RI_MOUSE_RIGHT_UP: u16 = 0x0008;
pub const RI_MOUSE_MIDDLE_DOWN: u16 = 0x0010;
pub const RI_MOUSE_MIDDLE_UP: u16 = 0x0020;
pub const RI_MOUSE_BUTTON_4_DOWN: u16 = 0x0040;
pub const RI_MOUSE_BUTTON_4_UP: u16 = 0x0080;
pub const RI_MOUSE_BUTTON_5_DOWN: u16 = 0x0100;
pub const RI_MOUSE_BUTTON_5_UP: u16 = 0x0200;
pub const RI_MOUSE_WHEEL: u16 = 0x0400;
pub const MOUSE_MOVE_ABSOLUTE: u16 = 0x0001;

#[derive(Clone, Copy, Debug, Default)]
pub struct RawKeyPacket {
    pub make_code: u16,
    pub flags: u16,
    pub v_key: u16,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct RawMousePacket {
    pub us_flags: u16,
    pub button_flags: u16,
    pub button_data: i16,
    pub last_x: i32,
    pub last_y: i32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct FastInputEvent {
    pub kind: &'static str,
    pub code: &'static str,
    pub id: u8,
    pub down: bool,
    pub delta: i32,
}

const KEY_NONE: u8 = 0xFF;

// Dense key IDs 0..=108 fit inside a single u128 CPU register bitmask!
const KEY_NAMES: [&str; 109] = [
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", // 0..12
    "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", // 13..25
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", // 26..35
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", // 36..47
    "ESC", "MINUS", "EQUALS", "BACKSPACE", "TAB", // 48..52
    "LBRACKET", "RBRACKET", "ENTER", "LCTRL", "RCTRL", // 53..57
    "SEMICOLON", "APOSTROPHE", "GRAVE", "LSHIFT", "RSHIFT", // 58..62
    "BACKSLASH", "COMMA", "PERIOD", "SLASH", "LALT", "RALT", // 63..68
    "SPACE", "CAPS", "NUMLOCK", "SCROLL", "PAUSE", // 69..73
    "PRINTSCREEN", "INSERT", "DELETE", "HOME", "END", // 74..78
    "PGUP", "PGDN", "UP", "DOWN", "LEFT", "RIGHT", // 79..84
    "LWIN", "RWIN", "APPS", // 85..87
    "NUM_0", "NUM_1", "NUM_2", "NUM_3", "NUM_4", "NUM_5", "NUM_6", "NUM_7", "NUM_8", "NUM_9", // 88..97
    "NUM_MUL", "NUM_DIV", "NUM_SUB", "NUM_ADD", "NUM_DOT", "NUM_ENTER", // 98..103
    "MOUSE1", "MOUSE2", "MOUSE3", "MOUSE4", "MOUSE5", // 104..108
];

// O(1) L1-resident LUT for non-extended PS/2 Set-1 make codes 0x00..=0x58
const MAKE_CODE_LUT: [u8; 89] = [
    KEY_NONE, // 0x00
    48, // 0x01 ESC
    27, 28, 29, 30, 31, 32, 33, 34, 35, 26, // 0x02..=0x0B: 1..9, 0
    49, 50, 51, 52, // 0x0C..=0x0F: MINUS, EQUALS, BACKSPACE, TAB
    16, 22, 4, 17, 19, 24, 20, 8, 14, 15, // 0x10..=0x19: Q W E R T Y U I O P
    53, 54, 55, 56, // 0x1A..=0x1D: LBRACKET, RBRACKET, ENTER, LCTRL
    0, 18, 3, 5, 6, 7, 9, 10, 11, // 0x1E..=0x26: A S D F G H J K L
    58, 59, 60, 61, 63, // 0x27..=0x2B: SEMICOLON, APOSTROPHE, GRAVE, LSHIFT, BACKSLASH
    25, 23, 2, 21, 1, 13, 12, // 0x2C..=0x32: Z X C V B N M
    64, 65, 66, 62, 98, 67, 69, 70, // 0x33..=0x3A: COMMA, PERIOD, SLASH, RSHIFT, NUM_MUL, LALT, SPACE, CAPS
    36, 37, 38, 39, 40, 41, 42, 43, 44, 45, // 0x3B..=0x44: F1..F10
    71, 72, // 0x45..=0x46: NUMLOCK, SCROLL
    95, 96, 97, 100, // 0x47..=0x4A: NUM_7, NUM_8, NUM_9, NUM_SUB
    92, 93, 94, 101, // 0x4B..=0x4E: NUM_4, NUM_5, NUM_6, NUM_ADD
    89, 90, 91, 88, 102, // 0x4F..=0x53: NUM_1, NUM_2, NUM_3, NUM_0, NUM_DOT
    KEY_NONE, KEY_NONE, KEY_NONE, // 0x54..=0x56
    46, 47, // 0x57..=0x58: F11, F12
];

#[inline(always)]
fn map_vkey_fallback_id(vk: u16) -> Option<u8> {
    if (b'A' as u16..=b'Z' as u16).contains(&vk) {
        return Some((vk - b'A' as u16) as u8);
    }
    if (b'0' as u16..=b'9' as u16).contains(&vk) {
        return Some(26 + (vk - b'0' as u16) as u8);
    }
    if (0x70..=0x7B).contains(&vk) {
        return Some(36 + (vk - 0x70) as u8);
    }
    match vk {
        0x08 => Some(51), // BACKSPACE
        0x09 => Some(52), // TAB
        0x0D => Some(55), // ENTER
        0x10 | 0xA0 => Some(61), // LSHIFT
        0xA1 => Some(62), // RSHIFT
        0x11 | 0xA2 => Some(56), // LCTRL
        0xA3 => Some(57), // RCTRL
        0x12 | 0xA4 => Some(67), // LALT
        0xA5 => Some(68), // RALT
        0x13 => Some(73), // PAUSE
        0x14 => Some(70), // CAPS
        0x1B => Some(48), // ESC
        0x20 => Some(69), // SPACE
        0x21 => Some(79), // PGUP
        0x22 => Some(80), // PGDN
        0x23 => Some(78), // END
        0x24 => Some(77), // HOME
        0x25 => Some(83), // LEFT
        0x26 => Some(81), // UP
        0x27 => Some(84), // RIGHT
        0x28 => Some(82), // DOWN
        0x2C => Some(74), // PRINTSCREEN
        0x2D => Some(75), // INSERT
        0x2E => Some(76), // DELETE
        0x5B => Some(85), // LWIN
        0x5C => Some(86), // RWIN
        _ => None,
    }
}

#[inline(always)]
pub fn normalize_key_id(pkt: RawKeyPacket) -> Option<u8> {
    if pkt.v_key == 0xFF || pkt.make_code == 0xFF {
        return None;
    }
    let ext = pkt.flags & (RI_KEY_E0 | RI_KEY_E1);
    if ext == 0 {
        let mc = pkt.make_code as usize;
        if mc < MAKE_CODE_LUT.len() {
            let id = MAKE_CODE_LUT[mc];
            if id != KEY_NONE {
                return Some(id);
            }
        }
        return map_vkey_fallback_id(pkt.v_key);
    }
    if (ext & RI_KEY_E1) != 0 {
        return if pkt.make_code == 0x1D || pkt.v_key == 0x13 {
            Some(73) // PAUSE
        } else {
            None
        };
    }
    if pkt.make_code == 0x2A || pkt.make_code == 0x36 {
        return None;
    }
    match pkt.make_code {
        0x1C => Some(103), // NUM_ENTER
        0x1D => Some(57),  // RCTRL
        0x35 => Some(99),  // NUM_DIV
        0x37 => Some(74),  // PRINTSCREEN
        0x38 => Some(68),  // RALT
        0x47 => Some(77),  // HOME
        0x48 => Some(81),  // UP
        0x49 => Some(79),  // PGUP
        0x4B => Some(83),  // LEFT
        0x4D => Some(84),  // RIGHT
        0x4F => Some(78),  // END
        0x50 => Some(82),  // DOWN
        0x51 => Some(80),  // PGDN
        0x52 => Some(75),  // INSERT
        0x53 => Some(76),  // DELETE
        0x5B => Some(85),  // LWIN
        0x5C => Some(86),  // RWIN
        0x5D => Some(87),  // APPS
        _ => map_vkey_fallback_id(pkt.v_key),
    }
}

#[allow(dead_code)]
pub fn normalize_key_code(pkt: RawKeyPacket) -> Option<&'static str> {
    normalize_key_id(pkt).map(|id| KEY_NAMES[id as usize])
}

#[derive(Default)]
pub struct InputDecoder {
    pressed_mask: u128,
}

impl InputDecoder {
    #[inline(always)]
    pub fn decode_keyboard(&mut self, pkt: RawKeyPacket, dedup: bool) -> Option<FastInputEvent> {
        let id = normalize_key_id(pkt)?;
        let down = (pkt.flags & RI_KEY_BREAK) == 0;
        if dedup {
            let bit = 1u128 << id;
            if down {
                if (self.pressed_mask & bit) != 0 {
                    return None;
                }
                self.pressed_mask |= bit;
            } else {
                self.pressed_mask &= !bit;
            }
        }
        Some(FastInputEvent {
            kind: "key",
            code: KEY_NAMES[id as usize],
            id,
            down,
            delta: 0,
        })
    }

    #[inline(always)]
    pub fn decode_mouse_buttons(
        &mut self,
        pkt: RawMousePacket,
        out: &mut [FastInputEvent; 6],
    ) -> usize {
        const RULES: [(u16, u8, bool); 10] = [
            (RI_MOUSE_LEFT_DOWN, 104, true),
            (RI_MOUSE_LEFT_UP, 104, false),
            (RI_MOUSE_RIGHT_DOWN, 105, true),
            (RI_MOUSE_RIGHT_UP, 105, false),
            (RI_MOUSE_MIDDLE_DOWN, 106, true),
            (RI_MOUSE_MIDDLE_UP, 106, false),
            (RI_MOUSE_BUTTON_4_DOWN, 107, true),
            (RI_MOUSE_BUTTON_4_UP, 107, false),
            (RI_MOUSE_BUTTON_5_DOWN, 108, true),
            (RI_MOUSE_BUTTON_5_UP, 108, false),
        ];
        let mut count = 0usize;
        if (pkt.button_flags & 0x03FF) != 0 {
            for (mask, id, down) in RULES {
                if (pkt.button_flags & mask) != 0 && count < 5 {
                    let bit = 1u128 << id;
                    if down {
                        self.pressed_mask |= bit;
                    } else {
                        self.pressed_mask &= !bit;
                    }
                    out[count] = FastInputEvent {
                        kind: "mouse",
                        code: KEY_NAMES[id as usize],
                        id,
                        down,
                        delta: 0,
                    };
                    count += 1;
                }
            }
        }
        if (pkt.button_flags & RI_MOUSE_WHEEL) != 0 && pkt.button_data != 0 && count < 6 {
            let code = if pkt.button_data > 0 {
                "WHEEL_UP"
            } else {
                "WHEEL_DOWN"
            };
            out[count] = FastInputEvent {
                kind: "wheel",
                code,
                id: KEY_NONE,
                down: true,
                delta: pkt.button_data as i32,
            };
            count += 1;
        }
        count
    }
}

pub fn run_codec_self_test() -> Result<usize, String> {
    let mut dec = InputDecoder::default();
    let e1 = dec.decode_keyboard(RawKeyPacket { make_code: 0x11, flags: 0, v_key: b'W' as u16 }, true);
    if e1.map(|e| (e.code, e.down)) != Some(("W", true)) {
        return Err("W down failed".into());
    }
    if dec.decode_keyboard(RawKeyPacket { make_code: 0x11, flags: 0, v_key: b'W' as u16 }, true).is_some() {
        return Err("W repeat dedup failed".into());
    }
    let e2 = dec.decode_keyboard(RawKeyPacket { make_code: 0x11, flags: RI_KEY_BREAK, v_key: b'W' as u16 }, true);
    if e2.map(|e| (e.code, e.down)) != Some(("W", false)) {
        return Err("W up failed".into());
    }
    let ls = dec.decode_keyboard(RawKeyPacket { make_code: 0x2A, flags: 0, v_key: 0x10 }, true);
    let rc = dec.decode_keyboard(RawKeyPacket { make_code: 0x1D, flags: RI_KEY_E0, v_key: 0x11 }, true);
    let up = dec.decode_keyboard(RawKeyPacket { make_code: 0x48, flags: RI_KEY_E0, v_key: 0x26 }, true);
    if ls.map(|e| e.code) != Some("LSHIFT") || rc.map(|e| e.code) != Some("RCTRL") || up.map(|e| e.code) != Some("UP") {
        return Err("LSHIFT/RCTRL/UP failed".into());
    }
    if dec.decode_keyboard(RawKeyPacket { make_code: 0x2A, flags: RI_KEY_E0, v_key: 0xFF }, true).is_some() {
        return Err("Fake VK 0xFF not ignored".into());
    }
    if dec.decode_keyboard(RawKeyPacket { make_code: 0x2A, flags: RI_KEY_E0, v_key: 0x10 }, true).is_some() {
        return Err("Fake E0 2A not ignored".into());
    }
    let mut buf = [FastInputEvent { kind: "key", code: "", id: KEY_NONE, down: false, delta: 0 }; 6];
    let n = dec.decode_mouse_buttons(
        RawMousePacket {
            us_flags: 0,
            button_flags: RI_MOUSE_LEFT_DOWN | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_WHEEL,
            button_data: 120,
            last_x: 0,
            last_y: 0,
        },
        &mut buf,
    );
    if n != 3 || buf[0].code != "MOUSE1" || buf[1].code != "MOUSE4" || buf[2].code != "WHEEL_UP" || buf[2].delta != 120 {
        return Err("Mouse multi-flag decode failed".into());
    }
    Ok(8)
}

#[derive(Clone)]
struct InputStatus {
    agent_connected: bool,
    mode: String,
    pid: Option<u64>,
    winsta: String,
    desktop: String,
    elevated: bool,
    registered: bool,
    reg_err: u32,
    event_count: u64,
    last_event_ts: i64,
    last_hello_ts: i64,
    last_move_ts: i64,
    desktop_warning: String,
    kps: usize,
    apm: usize,
}

impl Default for InputStatus {
    fn default() -> Self {
        Self {
            agent_connected: false,
            mode: "none".into(),
            pid: None,
            winsta: String::new(),
            desktop: String::new(),
            elevated: false,
            registered: false,
            reg_err: 0,
            event_count: 0,
            last_event_ts: 0,
            last_hello_ts: 0,
            last_move_ts: 0,
            desktop_warning: String::new(),
            kps: 0,
            apm: 0,
        }
    }
}

struct InputHubInner {
    obs_cfg: Value,
    obs_cfg_json: Arc<str>,
    obs_cfg_safe_json: Arc<str>,
    comp_cfg: Value,
    comp_cfg_json: Arc<str>,
    comp_cfg_safe_json: Arc<str>,
    pending_save_obs: Option<Instant>,
    pending_save_comp: Option<Instant>,
    status: InputStatus,
    active_native_mask: u128,
    active_keys: AHashMap<String, i64>,
    sim_expires: AHashMap<String, (String, Instant)>,
    press_ts: VecDeque<i64>,
    pending_dx: i32,
    pending_dy: i32,
    pending_move_due: Option<Instant>,
    embedded_active: bool,
    bin_present_cache: Option<(Instant, bool)>,
}

fn cache_json_pair(val: &Value) -> (Arc<str>, Arc<str>) {
    let raw = serde_json::to_string(val).unwrap_or_else(|_| "{}".into());
    let arc_raw: Arc<str> = Arc::from(raw.as_str());
    if raw.contains('<') {
        let safe = raw.replace('<', "\\u003c");
        (arc_raw, Arc::from(safe))
    } else {
        (Arc::clone(&arc_raw), arc_raw)
    }
}

fn collect_active_codes(g: &InputHubInner) -> Vec<String> {
    let mut out = Vec::with_capacity(g.active_keys.len() + g.active_native_mask.count_ones() as usize);
    let mut mask = g.active_native_mask;
    while mask != 0 {
        let bit = mask.trailing_zeros() as usize;
        mask &= mask - 1;
        if bit < KEY_NAMES.len() {
            out.push(KEY_NAMES[bit].to_string());
        }
    }
    for k in g.active_keys.keys() {
        if !out.iter().any(|x| x == k) {
            out.push(k.clone());
        }
    }
    out
}

#[inline(always)]
fn push_bytes(buf: &mut [u8], pos: &mut usize, src: &[u8]) {
    let end = *pos + src.len();
    if end <= buf.len() {
        buf[*pos..end].copy_from_slice(src);
        *pos = end;
    }
}

pub struct InputHub {
    history_dir: PathBuf,
    agent_binary_path: String,
    broker: Arc<HubBroker>,
    ws_agent_count: AtomicUsize,
    stop_flag: AtomicBool,
    inner: Mutex<InputHubInner>,
}

impl InputHub {
    pub fn new(history_dir: PathBuf, agent_binary_path: PathBuf, broker: Arc<HubBroker>) -> Arc<Self> {
        let obs_path = history_dir.join("input-config.json");
        let comp_path = history_dir.join("input-config-companion.json");
        let obs_cfg = load_input_cfg(&obs_path, default_input_config());
        let comp_cfg = load_input_cfg(&comp_path, obs_cfg.clone());
        let (obs_cfg_json, obs_cfg_safe_json) = cache_json_pair(&obs_cfg);
        let (comp_cfg_json, comp_cfg_safe_json) = cache_json_pair(&comp_cfg);
        Arc::new(Self {
            history_dir,
            agent_binary_path: agent_binary_path.to_string_lossy().into_owned(),
            broker,
            ws_agent_count: AtomicUsize::new(0),
            stop_flag: AtomicBool::new(false),
            inner: Mutex::new(InputHubInner {
                obs_cfg,
                obs_cfg_json,
                obs_cfg_safe_json,
                comp_cfg,
                comp_cfg_json,
                comp_cfg_safe_json,
                pending_save_obs: None,
                pending_save_comp: None,
                status: InputStatus::default(),
                active_native_mask: 0,
                active_keys: AHashMap::new(),
                sim_expires: AHashMap::new(),
                press_ts: VecDeque::with_capacity(256),
                pending_dx: 0,
                pending_dy: 0,
                pending_move_due: None,
                embedded_active: false,
                bin_present_cache: None,
            }),
        })
    }

    pub fn get_config(&self, prof_raw: Option<&str>) -> Value {
        let prof = sanitize_profile(prof_raw);
        let g = self.inner.lock().unwrap();
        if prof == "companion" {
            g.comp_cfg.clone()
        } else {
            g.obs_cfg.clone()
        }
    }

    pub fn get_config_json(&self, prof_raw: Option<&str>) -> Arc<str> {
        let prof = sanitize_profile(prof_raw);
        let g = self.inner.lock().unwrap();
        if prof == "companion" {
            Arc::clone(&g.comp_cfg_json)
        } else {
            Arc::clone(&g.obs_cfg_json)
        }
    }

    pub fn get_config_safe_json(&self, prof_raw: Option<&str>) -> Arc<str> {
        let prof = sanitize_profile(prof_raw);
        let g = self.inner.lock().unwrap();
        if prof == "companion" {
            Arc::clone(&g.comp_cfg_safe_json)
        } else {
            Arc::clone(&g.obs_cfg_safe_json)
        }
    }

    pub fn update_config(
        &self,
        raw: &Value,
        exclude_id: Option<u64>,
        prof_raw: Option<&str>,
    ) -> Option<Value> {
        let prof_str = prof_raw.or_else(|| raw.get("profile").and_then(|v| v.as_str()));
        let prof = sanitize_profile(prof_str);
        let async_save = exclude_id.is_some();
        let (next, next_json) = {
            let mut g = self.inner.lock().unwrap();
            let cur = if prof == "companion" { &g.comp_cfg } else { &g.obs_cfg };
            let clean = sanitize_input_config(raw, cur)?;
            let (raw_j, safe_j) = cache_json_pair(&clean);
            if prof == "companion" {
                g.comp_cfg = clean.clone();
                g.comp_cfg_json = Arc::clone(&raw_j);
                g.comp_cfg_safe_json = safe_j;
                if async_save {
                    g.pending_save_comp = Some(Instant::now() + Duration::from_millis(180));
                } else {
                    g.pending_save_comp = None;
                }
            } else {
                g.obs_cfg = clean.clone();
                g.obs_cfg_json = Arc::clone(&raw_j);
                g.obs_cfg_safe_json = safe_j;
                if async_save {
                    g.pending_save_obs = Some(Instant::now() + Duration::from_millis(180));
                } else {
                    g.pending_save_obs = None;
                }
            }
            (clean, raw_j)
        };
        if !async_save {
            self.save_cfg_file(prof, &next);
        }
        let mut msg = String::with_capacity(next_json.len() + 56);
        msg.push_str("{\"type\":\"input_config\",\"profile\":\"");
        msg.push_str(prof);
        msg.push_str("\",\"config\":");
        msg.push_str(&next_json);
        msg.push('}');
        self.broker
            .broadcast_viewer_json("input_config", Some(prof), &msg, exclude_id);
        Some(next)
    }

    fn save_cfg_file(&self, prof: &str, val: &Value) {
        let fname = if prof == "companion" {
            "input-config-companion.json"
        } else {
            "input-config.json"
        };
        let path = self.history_dir.join(fname);
        let payload = serde_json::to_string_pretty(val).unwrap_or_else(|_| "{}".into());
        atomic_write_file(&self.history_dir, &path, &payload);
    }

    pub fn tick_maintenance(&self, force_save: bool) {
        let now = Instant::now();
        let mut save_obs: Option<Value> = None;
        let mut save_comp: Option<Value> = None;
        let mut move_broadcast: Option<String> = None;
        let mut expired_msgs: Vec<String> = Vec::new();

        {
            let mut g = self.inner.lock().unwrap();
            if g.pending_save_obs.is_some_and(|d| force_save || d <= now) {
                g.pending_save_obs = None;
                save_obs = Some(g.obs_cfg.clone());
            }
            if g.pending_save_comp.is_some_and(|d| force_save || d <= now) {
                g.pending_save_comp = None;
                save_comp = Some(g.comp_cfg.clone());
            }
            if g.pending_move_due.is_some_and(|d| d <= now) {
                g.pending_move_due = None;
                let dx = g.pending_dx;
                let dy = g.pending_dy;
                g.pending_dx = 0;
                g.pending_dy = 0;
                if dx != 0 || dy != 0 {
                    move_broadcast = Some(format!(
                        "{{\"type\":\"input_move\",\"dx\":{dx},\"dy\":{dy},\"ts\":{}}}",
                        now_ms()
                    ));
                }
            }
            if !g.sim_expires.is_empty() {
                let due: Vec<(String, String)> = g
                    .sim_expires
                    .iter()
                    .filter(|(_, (_, exp))| *exp <= now)
                    .map(|(k, (kind, _))| (k.clone(), kind.clone()))
                    .collect();
                let ts = now_ms();
                for (code, kind) in due {
                    g.sim_expires.remove(&code);
                    if g.active_keys.remove(&code).is_some() {
                        expired_msgs.push(
                            serde_json::to_string(&json!({
                                "type": "input_event",
                                "kind": kind,
                                "code": code,
                                "down": false,
                                "ts": ts
                            }))
                            .unwrap_or_default(),
                        );
                    }
                }
            }
        }

        if let Some(v) = save_obs {
            self.save_cfg_file("obs", &v);
        }
        if let Some(v) = save_comp {
            self.save_cfg_file("companion", &v);
        }
        if let Some(msg) = move_broadcast {
            self.broker.broadcast_viewer_json("input_move", None, &msg, None);
        }
        for msg in expired_msgs {
            self.broker.broadcast_viewer_json("input_event", None, &msg, None);
        }
    }

    fn cached_bin_present(&self, g: &mut InputHubInner) -> bool {
        let now = Instant::now();
        if let Some((ts, val)) = g.bin_present_cache {
            if now.duration_since(ts) < Duration::from_secs(3) {
                return val;
            }
        }
        let val = !self.agent_binary_path.is_empty() && Path::new(&self.agent_binary_path).is_file();
        g.bin_present_cache = Some((now, val));
        val
    }

    pub fn get_status_snapshot(&self) -> Value {
        let now = now_ms();
        let mut g = self.inner.lock().unwrap();
        prune_metrics(&mut g, now);
        let active_codes = collect_active_codes(&g);
        let bin_present = self.cached_bin_present(&mut g);
        status_to_json(&g.status, active_codes, bin_present, &self.agent_binary_path)
    }

    pub fn get_initial_ws_frames(&self, prof_raw: Option<&str>) -> [Value; 2] {
        let prof = sanitize_profile(prof_raw);
        let cfg = self.get_config(Some(prof));
        let st = self.get_status_snapshot();
        [
            json!({"type": "input_config", "profile": prof, "config": cfg}),
            json!({"type": "input_status", "status": st}),
        ]
    }

    /// Zero-allocation in-process hot path called directly from embedded Win32 WM_INPUT thread!
    pub fn push_native_event(&self, ev: FastInputEvent) {
        let now = now_ms();
        let (kps, apm) = {
            let mut g = self.inner.lock().unwrap();
            if ev.kind == "wheel" {
                g.press_ts.push_back(now);
            } else if ev.id < 109 {
                let bit = 1u128 << ev.id;
                if ev.down {
                    if (g.active_native_mask & bit) == 0 {
                        g.press_ts.push_back(now);
                    }
                    g.active_native_mask |= bit;
                } else {
                    g.active_native_mask &= !bit;
                }
            } else if ev.down {
                if !g.active_keys.contains_key(ev.code) {
                    g.press_ts.push_back(now);
                }
                g.active_keys.insert(ev.code.to_string(), now);
            } else {
                g.active_keys.remove(ev.code);
            }
            g.status.event_count += 1;
            g.status.last_event_ts = now;
            if !g.status.agent_connected {
                g.status.agent_connected = true;
                g.status.mode = "embedded-rawinput".into();
            }
            prune_metrics(&mut g, now);
            (g.status.kps, g.status.apm)
        };
        let mut json_buf = [0u8; 256];
        let mut pos = 0usize;
        let mut ib = itoa::Buffer::new();
        push_bytes(&mut json_buf, &mut pos, br#"{"type":"input_event","kind":""#);
        push_bytes(&mut json_buf, &mut pos, ev.kind.as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#"","code":""#);
        push_bytes(&mut json_buf, &mut pos, ev.code.as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#"","down":"#);
        push_bytes(&mut json_buf, &mut pos, if ev.down { b"true" } else { b"false" });
        push_bytes(&mut json_buf, &mut pos, br#","delta":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(ev.delta).as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#","kps":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(kps).as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#","apm":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(apm).as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#","ts":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(now).as_bytes());
        push_bytes(&mut json_buf, &mut pos, b"}");

        let mut ws_buf = [0u8; 288];
        if let Some(n) = encode_ws_text_stack(&json_buf[..pos], &mut ws_buf) {
            self.broker.broadcast_input_preencoded("input_event", &ws_buf[..n]);
        }
    }

    pub fn push_native_move(&self, dx: i32, dy: i32) {
        let dx = dx.clamp(-2000, 2000);
        let dy = dy.clamp(-2000, 2000);
        if dx == 0 && dy == 0 {
            return;
        }
        let now = now_ms();
        {
            let mut g = self.inner.lock().unwrap();
            g.status.last_move_ts = now;
            g.status.event_count += 1;
            g.status.last_event_ts = now;
        }
        let mut json_buf = [0u8; 128];
        let mut pos = 0usize;
        let mut ib = itoa::Buffer::new();
        push_bytes(&mut json_buf, &mut pos, br#"{"type":"input_move","dx":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(dx).as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#","dy":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(dy).as_bytes());
        push_bytes(&mut json_buf, &mut pos, br#","ts":"#);
        push_bytes(&mut json_buf, &mut pos, ib.format(now).as_bytes());
        push_bytes(&mut json_buf, &mut pos, b"}");

        let mut ws_buf = [0u8; 160];
        if let Some(n) = encode_ws_text_stack(&json_buf[..pos], &mut ws_buf) {
            self.broker.broadcast_input_preencoded("input_move", &ws_buf[..n]);
        }
    }

    pub fn push_native_hello(
        &self,
        pid: u64,
        winsta: String,
        desktop: String,
        elevated: bool,
        registered: bool,
        reg_err: u32,
    ) {
        let now = now_ms();
        let snap = {
            let mut g = self.inner.lock().unwrap();
            g.embedded_active = true;
            g.status.agent_connected = true;
            g.status.mode = "embedded-rawinput".into();
            g.status.pid = Some(pid);
            g.status.winsta = winsta;
            g.status.desktop = desktop;
            g.status.elevated = elevated;
            g.status.registered = registered;
            g.status.reg_err = reg_err;
            g.status.last_hello_ts = now;
            refresh_desktop_warning(&mut g.status);
            prune_metrics(&mut g, now);
            let active_codes = collect_active_codes(&g);
            let bin_present = !self.agent_binary_path.is_empty() && Path::new(&self.agent_binary_path).is_file();
            status_to_json(&g.status, active_codes, bin_present, &self.agent_binary_path)
        };
        let msg = serde_json::to_string(&json!({"type": "input_status", "status": snap})).unwrap_or_default();
        self.broker.broadcast_viewer_json("input_status", None, &msg, None);
    }

    pub fn handle_agent_payload(&self, msg: &Value, mode_label: &str) -> bool {
        let Some(obj) = msg.as_object() else {
            return false;
        };
        let msg_type = obj.get("type").and_then(|v| v.as_str()).unwrap_or("");
        let now = now_ms();
        match msg_type {
            "agent_hello" => {
                let snap = {
                    let mut g = self.inner.lock().unwrap();
                    g.status.agent_connected = true;
                    g.status.mode = mode_label.to_string();
                    g.status.pid = obj.get("pid").and_then(|v| v.as_u64());
                    g.status.winsta = obj.get("winsta").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    g.status.desktop = obj.get("desktop").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    g.status.elevated = obj.get("elevated").and_then(|v| v.as_bool()).unwrap_or(false);
                    g.status.registered = obj.get("registered").and_then(|v| v.as_bool()).unwrap_or(false);
                    g.status.reg_err = obj.get("regErr").and_then(|v| v.as_u64()).unwrap_or(0) as u32;
                    g.status.last_hello_ts = now;
                    refresh_desktop_warning(&mut g.status);
                    prune_metrics(&mut g, now);
                    let active_codes = collect_active_codes(&g);
                    let bin_present = !self.agent_binary_path.is_empty()
                        && Path::new(&self.agent_binary_path).is_file();
                    status_to_json(&g.status, active_codes, bin_present, &self.agent_binary_path)
                };
                let out = serde_json::to_string(&json!({"type": "input_status", "status": snap}))
                    .unwrap_or_default();
                self.broker.broadcast_viewer_json("input_status", None, &out, None);
                true
            }
            "input_event" => {
                let Some(raw_code) = obj.get("code").and_then(|v| v.as_str()).filter(|s| !s.is_empty()) else {
                    return false;
                };
                let code: String = raw_code.chars().take(24).collect();
                let kind = obj.get("kind").and_then(|v| v.as_str()).unwrap_or("key");
                let down = obj.get("down").and_then(|v| v.as_bool()).unwrap_or(false);
                let delta = obj.get("delta").and_then(|v| v.as_i64()).unwrap_or(0) as i32;

                let (kps, apm) = {
                    let mut g = self.inner.lock().unwrap();
                    if kind == "wheel" {
                        g.press_ts.push_back(now);
                    } else if down {
                        if !g.active_keys.contains_key(&code) {
                            g.press_ts.push_back(now);
                        }
                        g.active_keys.insert(code.clone(), now);
                        g.sim_expires.remove(&code);
                        if mode_label == "ws-test" {
                            g.sim_expires.insert(
                                code.clone(),
                                (kind.to_string(), Instant::now() + Duration::from_millis(2500)),
                            );
                        }
                    } else {
                        g.sim_expires.remove(&code);
                        g.active_keys.remove(&code);
                    }
                    g.status.event_count += 1;
                    g.status.last_event_ts = now;
                    if mode_label != "http-test" && !g.status.agent_connected {
                        g.status.agent_connected = true;
                        g.status.mode = mode_label.to_string();
                    }
                    prune_metrics(&mut g, now);
                    (g.status.kps, g.status.apm)
                };
                let out = serde_json::to_string(&json!({
                    "type": "input_event",
                    "kind": kind,
                    "code": code,
                    "down": down,
                    "delta": delta,
                    "kps": kps,
                    "apm": apm,
                    "ts": now
                }))
                .unwrap_or_default();
                self.broker.broadcast_viewer_json("input_event", None, &out, None);
                true
            }
            "input_move" => {
                let dx = clamp_num(obj.get("dx"), -2000.0, 2000.0, 0.0).round() as i32;
                let dy = clamp_num(obj.get("dy"), -2000.0, 2000.0, 0.0).round() as i32;
                if dx == 0 && dy == 0 {
                    return false;
                }
                let mut g = self.inner.lock().unwrap();
                g.status.last_move_ts = now;
                g.status.event_count += 1;
                g.status.last_event_ts = now;
                g.pending_dx = g.pending_dx.saturating_add(dx);
                g.pending_dy = g.pending_dy.saturating_add(dy);
                if g.pending_move_due.is_none() {
                    g.pending_move_due = Some(Instant::now() + Duration::from_millis(16));
                }
                true
            }
            "clear_all" => {
                {
                    let mut g = self.inner.lock().unwrap();
                    g.sim_expires.clear();
                    g.pending_dx = 0;
                    g.pending_dy = 0;
                    g.pending_move_due = None;
                    g.active_native_mask = 0;
                    g.active_keys.clear();
                }
                let out = format!("{{\"type\":\"input_clear\",\"ts\":{now}}}");
                self.broker.broadcast_viewer_json("input_clear", None, &out, None);
                true
            }
            _ => false,
        }
    }

    pub fn on_ws_agent_connect(&self) {
        self.ws_agent_count.fetch_add(1, Ordering::Relaxed);
        let mut g = self.inner.lock().unwrap();
        g.status.agent_connected = true;
        g.status.mode = "ws-agent".into();
    }

    pub fn on_ws_agent_disconnect(&self) {
        let prev = self.ws_agent_count.fetch_sub(1, Ordering::Relaxed);
        if prev <= 1 {
            let snap_opt = {
                let mut g = self.inner.lock().unwrap();
                if g.embedded_active {
                    None
                } else {
                    g.status.agent_connected = false;
                    g.status.mode = "none".into();
                    g.active_native_mask = 0;
                    g.active_keys.clear();
                    let bin_present = !self.agent_binary_path.is_empty()
                        && Path::new(&self.agent_binary_path).is_file();
                    Some(status_to_json(
                        &g.status,
                        Vec::new(),
                        bin_present,
                        &self.agent_binary_path,
                    ))
                }
            };
            if let Some(snap) = snap_opt {
                let clear_msg = format!("{{\"type\":\"input_clear\",\"ts\":{}}}", now_ms());
                self.broker.broadcast_viewer_json("input_clear", None, &clear_msg, None);
                let st_msg = serde_json::to_string(&json!({"type": "input_status", "status": snap}))
                    .unwrap_or_default();
                self.broker.broadcast_viewer_json("input_status", None, &st_msg, None);
            }
        }
    }

    pub fn start_embedded_rawinput_if_enabled(self: &Arc<Self>, enabled: bool) {
        if !enabled {
            return;
        }
        #[cfg(windows)]
        {
            let hub = Arc::clone(self);
            let _ = thread::Builder::new()
                .name("embedded-rawinput".into())
                .spawn(move || win32_rawinput::run_embedded_loop(hub));
        }
    }

    pub fn stop(&self) {
        self.stop_flag.store(true, Ordering::Relaxed);
        self.tick_maintenance(true);
    }

    pub fn is_stopped(&self) -> bool {
        self.stop_flag.load(Ordering::Relaxed)
    }
}

fn load_input_cfg(path: &Path, seed: Value) -> Value {
    if let Ok(raw_text) = fs::read_to_string(path) {
        if let Ok(raw_val) = serde_json::from_str::<Value>(&raw_text) {
            if let Some(mut clean) = sanitize_input_config(&raw_val, &seed) {
                if let Some(co) = clean.as_object_mut() {
                    let ue = raw_val.get("userEdited").and_then(|v| v.as_bool()) != Some(false);
                    let ua = raw_val
                        .get("updatedAt")
                        .and_then(|v| v.as_i64().or_else(|| v.as_f64().map(|f| f as i64)))
                        .unwrap_or_else(now_ms);
                    co.insert("userEdited".into(), json!(ue));
                    co.insert("updatedAt".into(), json!(ua));
                }
                return clean;
            }
        }
    }
    seed
}

fn prune_metrics(g: &mut InputHubInner, now: i64) {
    let one_sec_ago = now - 1000;
    let one_min_ago = now - 60_000;
    while let Some(&front) = g.press_ts.front() {
        if front < one_min_ago {
            g.press_ts.pop_front();
        } else {
            break;
        }
    }
    let mut recent = 0usize;
    for &ts in g.press_ts.iter().rev() {
        if ts >= one_sec_ago {
            recent += 1;
        } else {
            break;
        }
    }
    g.status.kps = recent;
    g.status.apm = g.press_ts.len();
}

fn refresh_desktop_warning(status: &mut InputStatus) {
    if !status.desktop.is_empty() && !status.desktop.eq_ignore_ascii_case("default") {
        status.desktop_warning = format!(
            "当前代理运行在隔离桌面 ({}\\{})，无法直接接收主桌面键鼠。请从常规桌面双击 start-suite.bat 启动桌面代理。",
            status.winsta, status.desktop
        );
    } else if status.agent_connected && !status.registered {
        status.desktop_warning = format!("Raw Input 注册失败 (Win32 err={})", status.reg_err);
    } else {
        status.desktop_warning.clear();
    }
}

fn status_to_json(
    st: &InputStatus,
    active_codes: Vec<String>,
    bin_present: bool,
    bin_path: &str,
) -> Value {
    json!({
        "agentConnected": st.agent_connected,
        "mode": st.mode,
        "pid": st.pid,
        "winsta": st.winsta,
        "desktop": st.desktop,
        "elevated": st.elevated,
        "registered": st.registered,
        "regErr": st.reg_err,
        "eventCount": st.event_count,
        "lastEventTs": st.last_event_ts,
        "lastHelloTs": st.last_hello_ts,
        "lastMoveTs": st.last_move_ts,
        "desktopWarning": st.desktop_warning,
        "kps": st.kps,
        "apm": st.apm,
        "activeCodes": active_codes,
        "binaryPresent": bin_present,
        "agentBinaryPath": bin_path
    })
}

#[cfg(windows)]
mod win32_rawinput {
    use super::*;
    use std::ffi::c_void;
    use std::mem::{size_of, zeroed};
    use std::ptr::{null, null_mut};

    const HWND_MESSAGE: isize = -3;
    const WM_INPUT: u32 = 0x00FF;
    const WM_TIMER: u32 = 0x0113;
    const WM_DESTROY: u32 = 0x0002;
    const RID_INPUT: u32 = 0x1000_0003;
    const RIDEV_INPUTSINK: u32 = 0x0000_0100;
    const RIM_TYPEMOUSE: u32 = 0;
    const RIM_TYPEKEYBOARD: u32 = 1;
    const GWLP_USERDATA: i32 = -21;
    const UOI_NAME: i32 = 2;
    const TOKEN_QUERY: u32 = 0x0008;
    const TOKEN_ELEVATION_CLASS: u32 = 20;
    const ERROR_INSUFFICIENT_BUFFER: u32 = 122;

    #[repr(C)]
    struct WNDCLASSEXW {
        cb_size: u32,
        style: u32,
        lpfn_wnd_proc: Option<unsafe extern "system" fn(isize, u32, usize, isize) -> isize>,
        cb_cls_extra: i32,
        cb_wnd_extra: i32,
        h_instance: isize,
        h_icon: isize,
        h_cursor: isize,
        hbr_background: isize,
        lpsz_menu_name: *const u16,
        lpsz_class_name: *const u16,
        h_icon_sm: isize,
    }

    #[repr(C)]
    struct RAWINPUTDEVICE {
        us_usage_page: u16,
        us_usage: u16,
        dw_flags: u32,
        hwnd_target: isize,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct RAWINPUTHEADER {
        dw_type: u32,
        dw_size: u32,
        h_device: isize,
        w_param: usize,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct RAWMOUSE {
        us_flags: u16,
        _pad: u16,
        us_button_flags: u16,
        us_button_data: i16,
        ul_raw_buttons: u32,
        l_last_x: i32,
        l_last_y: i32,
        ul_extra_information: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct RAWKEYBOARD {
        make_code: u16,
        flags: u16,
        reserved: u16,
        v_key: u16,
        message: u32,
        extra_information: u32,
    }

    #[repr(C)]
    union RAWINPUTDATA {
        mouse: RAWMOUSE,
        keyboard: RAWKEYBOARD,
    }

    #[repr(C)]
    struct RAWINPUT {
        header: RAWINPUTHEADER,
        data: RAWINPUTDATA,
    }

    #[repr(C)]
    struct MSG {
        hwnd: isize,
        message: u32,
        w_param: usize,
        l_param: isize,
        time: u32,
        pt_x: i32,
        pt_y: i32,
    }

    #[link(name = "user32")]
    extern "system" {
        fn RegisterClassExW(lpwcx: *const WNDCLASSEXW) -> u16;
        fn CreateWindowExW(
            dw_ex_style: u32,
            lp_class_name: *const u16,
            lp_window_name: *const u16,
            dw_style: u32,
            x: i32,
            y: i32,
            n_width: i32,
            n_height: i32,
            h_wnd_parent: isize,
            h_menu: isize,
            h_instance: isize,
            lp_param: *mut c_void,
        ) -> isize;
        fn DestroyWindow(hwnd: isize) -> i32;
        fn DefWindowProcW(hwnd: isize, msg: u32, wp: usize, lp: isize) -> isize;
        fn SetWindowLongPtrW(hwnd: isize, n_index: i32, dw_new_long: isize) -> isize;
        fn GetWindowLongPtrW(hwnd: isize, n_index: i32) -> isize;
        fn RegisterRawInputDevices(p_raw: *const RAWINPUTDEVICE, ui_num: u32, cb_size: u32) -> i32;
        fn GetRawInputData(
            h_raw_input: isize,
            ui_command: u32,
            p_data: *mut c_void,
            pcb_size: *mut u32,
            cb_size_header: u32,
        ) -> u32;
        fn SetTimer(hwnd: isize, n_id_event: usize, u_elapse: u32, lp_timer_func: *const c_void) -> usize;
        fn KillTimer(hwnd: isize, u_id_event: usize) -> i32;
        fn PeekMessageW(lp_msg: *mut MSG, hwnd: isize, min: u32, max: u32, remove: u32) -> i32;
        fn MsgWaitForMultipleObjectsEx(
            n_count: u32,
            p_handles: *const isize,
            dw_ms: u32,
            dw_wake_mask: u32,
            dw_flags: u32,
        ) -> u32;
        fn TranslateMessage(lp_msg: *const MSG) -> i32;
        fn DispatchMessageW(lp_msg: *const MSG) -> isize;
        fn GetThreadDesktop(dw_thread_id: u32) -> isize;
        fn GetProcessWindowStation() -> isize;
        fn GetUserObjectInformationW(
            h_obj: isize,
            n_index: i32,
            pv_info: *mut c_void,
            n_length: u32,
            lpn_length_needed: *mut u32,
        ) -> i32;
    }

    #[link(name = "kernel32")]
    extern "system" {
        fn GetModuleHandleW(lp_module_name: *const u16) -> isize;
        fn GetCurrentThreadId() -> u32;
        fn GetCurrentProcess() -> isize;
        fn GetLastError() -> u32;
        fn CloseHandle(h: isize) -> i32;
    }

    #[link(name = "advapi32")]
    extern "system" {
        fn OpenProcessToken(proc_h: isize, access: u32, tok: *mut isize) -> i32;
        fn GetTokenInformation(
            tok: isize,
            info_class: u32,
            info: *mut c_void,
            len: u32,
            ret_len: *mut u32,
        ) -> i32;
    }

    struct EmbeddedState {
        hub: Arc<InputHub>,
        decoder: InputDecoder,
        accum_dx: i32,
        accum_dy: i32,
        last_move_emit_ms: i64,
        timer_armed: bool,
        raw_buf: Vec<u8>,
    }

    fn query_obj_name(handle: isize) -> String {
        if handle == 0 {
            return "unknown".into();
        }
        let mut buf = [0u16; 256];
        let mut needed: u32 = 0;
        let ok = unsafe {
            GetUserObjectInformationW(
                handle,
                UOI_NAME,
                buf.as_mut_ptr().cast::<c_void>(),
                (buf.len() * 2) as u32,
                &mut needed,
            )
        };
        if ok == 0 {
            return "unknown".into();
        }
        let len = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
        String::from_utf16_lossy(&buf[..len])
    }

    fn is_elevated() -> bool {
        unsafe {
            let mut tok: isize = 0;
            if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut tok) == 0 {
                return false;
            }
            let mut elev: u32 = 0;
            let mut ret: u32 = 0;
            let ok = GetTokenInformation(
                tok,
                TOKEN_ELEVATION_CLASS,
                (&mut elev as *mut u32).cast::<c_void>(),
                size_of::<u32>() as u32,
                &mut ret,
            );
            CloseHandle(tok);
            ok != 0 && elev != 0
        }
    }

    unsafe fn flush_moves(hwnd: isize, st: &mut EmbeddedState, now: i64, force: bool) {
        if st.accum_dx == 0 && st.accum_dy == 0 {
            if st.timer_armed {
                KillTimer(hwnd, 1);
                st.timer_armed = false;
            }
            return;
        }
        if !force && now - st.last_move_emit_ms < 8 {
            if !st.timer_armed {
                SetTimer(hwnd, 1, 8, null());
                st.timer_armed = true;
            }
            return;
        }
        let dx = st.accum_dx;
        let dy = st.accum_dy;
        st.accum_dx = 0;
        st.accum_dy = 0;
        st.last_move_emit_ms = now;
        st.hub.push_native_move(dx, dy);
        if st.timer_armed && force {
            KillTimer(hwnd, 1);
            st.timer_armed = false;
        }
    }

    unsafe extern "system" fn raw_wnd_proc(
        hwnd: isize,
        msg: u32,
        w_param: usize,
        l_param: isize,
    ) -> isize {
        let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *mut EmbeddedState;
        if ptr.is_null() {
            return DefWindowProcW(hwnd, msg, w_param, l_param);
        }
        let st = &mut *ptr;
        if msg == WM_INPUT {
            let mut stack_buf = [0u64; 16]; // 128-byte 8-byte-aligned stack buffer
            let mut size = size_of::<[u64; 16]>() as u32;
            let mut got = GetRawInputData(
                l_param,
                RID_INPUT,
                stack_buf.as_mut_ptr().cast::<c_void>(),
                &mut size,
                size_of::<RAWINPUTHEADER>() as u32,
            );
            let raw_ptr: *const RAWINPUT = if got != u32::MAX {
                stack_buf.as_ptr().cast::<RAWINPUT>()
            } else if GetLastError() == ERROR_INSUFFICIENT_BUFFER && size > 0 && size <= 4096 {
                st.raw_buf.resize(size as usize, 0);
                got = GetRawInputData(
                    l_param,
                    RID_INPUT,
                    st.raw_buf.as_mut_ptr().cast::<c_void>(),
                    &mut size,
                    size_of::<RAWINPUTHEADER>() as u32,
                );
                if got != u32::MAX {
                    st.raw_buf.as_ptr().cast::<RAWINPUT>()
                } else {
                    null()
                }
            } else {
                null()
            };

            if !raw_ptr.is_null() {
                let raw = &*raw_ptr;
                if raw.header.dw_type == RIM_TYPEKEYBOARD {
                    let kb = raw.data.keyboard;
                    let pkt = RawKeyPacket {
                        make_code: kb.make_code,
                        flags: kb.flags,
                        v_key: kb.v_key,
                    };
                    if let Some(ev) = st.decoder.decode_keyboard(pkt, true) {
                        st.hub.push_native_event(ev);
                    }
                } else if raw.header.dw_type == RIM_TYPEMOUSE {
                    let ms = raw.data.mouse;
                    let pkt = RawMousePacket {
                        us_flags: ms.us_flags,
                        button_flags: ms.us_button_flags,
                        button_data: ms.us_button_data,
                        last_x: ms.l_last_x,
                        last_y: ms.l_last_y,
                    };
                    if pkt.button_flags != 0 {
                        let mut evs = [FastInputEvent {
                            kind: "mouse",
                            code: "",
                            id: KEY_NONE,
                            down: false,
                            delta: 0,
                        }; 6];
                        let n = st.decoder.decode_mouse_buttons(pkt, &mut evs);
                        for &ev in &evs[..n] {
                            st.hub.push_native_event(ev);
                        }
                    }
                    if (pkt.us_flags & MOUSE_MOVE_ABSOLUTE) == 0 && (pkt.last_x != 0 || pkt.last_y != 0) {
                        st.accum_dx = st.accum_dx.saturating_add(pkt.last_x);
                        st.accum_dy = st.accum_dy.saturating_add(pkt.last_y);
                        let now = now_ms();
                        flush_moves(hwnd, st, now, false);
                    }
                }
            }
            return 0;
        }
        if msg == WM_TIMER && w_param == 1 {
            flush_moves(hwnd, st, now_ms(), true);
            return 0;
        }
        if msg == WM_DESTROY {
            if st.timer_armed {
                KillTimer(hwnd, 1);
                st.timer_armed = false;
            }
            return 0;
        }
        DefWindowProcW(hwnd, msg, w_param, l_param)
    }

    pub fn run_embedded_loop(hub: Arc<InputHub>) {
        unsafe {
            let hinst = GetModuleHandleW(null());
            let class_name: Vec<u16> = "ObsSuiteEmbeddedRawInputClass\0".encode_utf16().collect();
            let wnd_name: Vec<u16> = "ObsSuiteRawInput\0".encode_utf16().collect();

            let mut wc: WNDCLASSEXW = zeroed();
            wc.cb_size = size_of::<WNDCLASSEXW>() as u32;
            wc.lpfn_wnd_proc = Some(raw_wnd_proc);
            wc.h_instance = hinst;
            wc.lpsz_class_name = class_name.as_ptr();
            RegisterClassExW(&wc);

            let hwnd = CreateWindowExW(
                0,
                class_name.as_ptr(),
                wnd_name.as_ptr(),
                0,
                0,
                0,
                0,
                0,
                HWND_MESSAGE,
                0,
                hinst,
                null_mut(),
            );
            if hwnd == 0 {
                return;
            }

            let mut state = Box::new(EmbeddedState {
                hub: Arc::clone(&hub),
                decoder: InputDecoder::default(),
                accum_dx: 0,
                accum_dy: 0,
                last_move_emit_ms: 0,
                timer_armed: false,
                raw_buf: Vec::new(),
            });
            let state_ptr = Box::into_raw(state);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, state_ptr as isize);

            let devices = [
                RAWINPUTDEVICE {
                    us_usage_page: 0x01,
                    us_usage: 0x06, // Keyboard
                    dw_flags: RIDEV_INPUTSINK,
                    hwnd_target: hwnd,
                },
                RAWINPUTDEVICE {
                    us_usage_page: 0x01,
                    us_usage: 0x02, // Mouse
                    dw_flags: RIDEV_INPUTSINK,
                    hwnd_target: hwnd,
                },
            ];
            let reg_ok = RegisterRawInputDevices(
                devices.as_ptr(),
                devices.len() as u32,
                size_of::<RAWINPUTDEVICE>() as u32,
            ) != 0;
            let reg_err = if reg_ok { 0 } else { GetLastError() };

            let winsta = query_obj_name(GetProcessWindowStation());
            let desktop = query_obj_name(GetThreadDesktop(GetCurrentThreadId()));
            let elevated = is_elevated();
            hub.push_native_hello(
                std::process::id() as u64,
                winsta,
                desktop,
                elevated,
                reg_ok,
                reg_err,
            );

            let mut msg: MSG = zeroed();
            while !hub.is_stopped() {
                while PeekMessageW(&mut msg, 0, 0, 0, 1) != 0 {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                MsgWaitForMultipleObjectsEx(0, null(), 100, 0x04FF, 0x0004);
            }

            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
            state = Box::from_raw(state_ptr);
            drop(state);
        }
    }
}
