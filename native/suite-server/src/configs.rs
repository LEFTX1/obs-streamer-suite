use serde_json::{json, Map, Value};
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

pub const MAX_STAGE_PRESETS: usize = 40;
pub const STAGE_WIDGET_IDS: [&str; 6] = [
    "pulse",
    "input-kbd",
    "input-mouse",
    "cam-main",
    "cam-hand",
    "gear",
];

pub fn now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64
}

pub fn clamp_num(v: Option<&Value>, min: f64, max: f64, fallback: f64) -> f64 {
    let n = match v {
        Some(Value::Number(num)) => num.as_f64(),
        Some(Value::String(s)) => {
            let t = s.trim();
            if t.is_empty() {
                None
            } else {
                t.parse::<f64>().ok()
            }
        }
        Some(Value::Bool(b)) => Some(if *b { 1.0 } else { 0.0 }),
        _ => None,
    };
    match n {
        Some(x) if x.is_finite() => x.clamp(min, max),
        _ => fallback,
    }
}

pub fn is_hex6(s: &str) -> bool {
    let b = s.as_bytes();
    b.len() == 7 && b[0] == b'#' && b[1..].iter().all(|c| c.is_ascii_hexdigit())
}

pub fn clean_str(v: Option<&Value>, max_chars: usize, fallback: &str) -> String {
    match v.and_then(|x| x.as_str()) {
        Some(s) => s.chars().take(max_chars).collect(),
        None => fallback.to_string(),
    }
}

pub fn sanitize_profile(raw: Option<&str>) -> &'static str {
    match raw.map(|s| s.trim().to_ascii_lowercase()).as_deref() {
        Some("companion") => "companion",
        _ => "obs",
    }
}

pub fn sanitize_cam_slot(raw: Option<&str>) -> String {
    let s = raw.unwrap_or("main").trim().to_ascii_lowercase();
    if s.is_empty()
        || s.len() > 20
        || !s
            .bytes()
            .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_' || b == b'-')
    {
        return "main".to_string();
    }
    s
}

pub fn sanitize_preset_id(raw: Option<&str>) -> String {
    let s = raw.unwrap_or("").trim().to_ascii_lowercase();
    if s.is_empty()
        || s.len() > 40
        || !s
            .bytes()
            .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_' || b == b'-')
    {
        return String::new();
    }
    s
}

pub fn sanitize_preset_name(raw: Option<&str>, fallback: &str) -> String {
    let Some(s) = raw else {
        return fallback.to_string();
    };
    let mut cleaned = String::with_capacity(s.len());
    let mut prev_ctrl = false;
    for ch in s.chars() {
        let cp = ch as u32;
        if cp <= 0x1F || cp == 0x7F {
            if !prev_ctrl {
                cleaned.push(' ');
                prev_ctrl = true;
            }
        } else {
            prev_ctrl = false;
            cleaned.push(ch);
        }
    }
    let trimmed: String = cleaned.trim().chars().take(32).collect();
    let final_s = trimmed.trim();
    if final_s.is_empty() {
        fallback.to_string()
    } else {
        final_s.to_string()
    }
}

pub fn default_style() -> Value {
    json!({
        "theme": "neon",
        "scale": 100,
        "fontSize": 68,
        "bgAlpha": -1,
        "fit": true,
        "zoneColor": true,
        "customColor": "#ff3b6b",
        "midBpm": 92,
        "highBpm": 105,
        "showHeart": true,
        "showEcg": true,
        "showUnit": true,
        "showMeta": true,
        "editorId": ""
    })
}

pub fn sanitize_style(raw: &Value, cur: &Value) -> Option<Value> {
    let obj = raw.as_object()?;
    let src = if obj.get("type").and_then(|v| v.as_str()) == Some("style") {
        obj.get("style").and_then(|v| v.as_object()).unwrap_or(obj)
    } else {
        obj
    };
    let cur_obj = cur.as_object();
    let cur_str = |k: &str, d: &str| -> String {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_str())
            .unwrap_or(d)
            .to_string()
    };
    let cur_num = |k: &str, d: f64| -> f64 {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_f64())
            .unwrap_or(d)
    };
    let cur_bool = |k: &str, d: bool| -> bool {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_bool())
            .unwrap_or(d)
    };

    let theme_in = src.get("theme").and_then(|v| v.as_str()).unwrap_or("");
    let theme = if matches!(theme_in, "neon" | "ecg" | "cyber" | "glass" | "ring" | "pixel") {
        theme_in.to_string()
    } else {
        cur_str("theme", "neon")
    };
    let mid_bpm = clamp_num(src.get("midBpm"), 70.0, 135.0, cur_num("midBpm", 92.0)).round() as i64;
    let raw_high = clamp_num(src.get("highBpm"), 80.0, 180.0, cur_num("highBpm", 105.0)).round() as i64;
    let high_bpm = (mid_bpm + 5).max(raw_high);

    let custom_color = src
        .get("customColor")
        .and_then(|v| v.as_str())
        .filter(|s| is_hex6(s))
        .map(String::from)
        .unwrap_or_else(|| cur_str("customColor", "#ff3b6b"));

    Some(json!({
        "theme": theme,
        "scale": clamp_num(src.get("scale"), 50.0, 250.0, cur_num("scale", 100.0)).round() as i64,
        "fontSize": clamp_num(src.get("fontSize"), 36.0, 220.0, cur_num("fontSize", 68.0)).round() as i64,
        "bgAlpha": clamp_num(src.get("bgAlpha"), -1.0, 95.0, cur_num("bgAlpha", -1.0)).round() as i64,
        "fit": src.get("fit").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("fit", true)),
        "zoneColor": src.get("zoneColor").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("zoneColor", true)),
        "customColor": custom_color,
        "midBpm": mid_bpm,
        "highBpm": high_bpm,
        "showHeart": src.get("showHeart").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showHeart", true)),
        "showEcg": src.get("showEcg").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showEcg", true)),
        "showUnit": src.get("showUnit").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showUnit", true)),
        "showMeta": src.get("showMeta").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showMeta", true)),
        "editorId": clean_str(src.get("editorId"), 32, "")
    }))
}

pub fn default_cam_config(slot: &str) -> Value {
    if sanitize_cam_slot(Some(slot)) == "hand" {
        json!({
            "preset": "val-clove",
            "w": 380,
            "h": 285,
            "corner": "chamfer",
            "thick": 4.5,
            "cornerSize": 14,
            "glow": 60,
            "c1": "#38bdf8",
            "c2": "#e879f9",
            "showLive": true,
            "showBar": false,
            "showBrackets": true,
            "bpmSync": false,
            "lockRatio": false,
            "obsFit": "ratio",
            "tag": "HANDCAM",
            "badgePos": "tl",
            "inputPulse": true,
            "editorId": "",
            "userEdited": false,
            "updatedAt": 0
        })
    } else {
        json!({
            "preset": "yt-red",
            "w": 640,
            "h": 360,
            "corner": "chamfer",
            "thick": 6,
            "cornerSize": 18,
            "glow": 70,
            "c1": "#ff0033",
            "c2": "#ff4d6d",
            "showLive": true,
            "showBar": true,
            "showBrackets": true,
            "bpmSync": false,
            "lockRatio": false,
            "obsFit": "ratio",
            "tag": "GAMING LIVE",
            "badgePos": "tl",
            "inputPulse": false,
            "editorId": "",
            "userEdited": false,
            "updatedAt": 0
        })
    }
}

pub fn sanitize_cam_config(raw: &Value, cur: &Value) -> Option<Value> {
    let obj = raw.as_object()?;
    let src = if obj.get("type").and_then(|v| v.as_str()) == Some("cam_config") {
        obj.get("config").and_then(|v| v.as_object()).unwrap_or(obj)
    } else {
        obj
    };
    let cur_obj = cur.as_object();
    let cur_str = |k: &str, d: &str| -> String {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_str())
            .unwrap_or(d)
            .to_string()
    };
    let cur_num = |k: &str, d: f64| -> f64 {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_f64())
            .unwrap_or(d)
    };
    let cur_bool = |k: &str, d: bool| -> bool {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_bool())
            .unwrap_or(d)
    };

    let preset_in = src.get("preset").and_then(|v| v.as_str()).unwrap_or("");
    let preset = if matches!(preset_in, "yt-red" | "yt-gold" | "val-clove" | "minimal") {
        preset_in.to_string()
    } else {
        cur_str("preset", "yt-red")
    };
    let corner_in = src.get("corner").and_then(|v| v.as_str()).unwrap_or("");
    let corner = if matches!(corner_in, "chamfer" | "round" | "sharp") {
        corner_in.to_string()
    } else {
        cur_str("corner", "chamfer")
    };
    let bp_in = src.get("badgePos").and_then(|v| v.as_str()).unwrap_or("");
    let badge_pos = if matches!(bp_in, "tl" | "tr" | "bl" | "br") {
        bp_in.to_string()
    } else {
        cur_str("badgePos", "tl")
    };
    let obs_fit = match src.get("obsFit").and_then(|v| v.as_str()) {
        Some("fill") => "fill".to_string(),
        Some("ratio") => "ratio".to_string(),
        _ => cur_str("obsFit", "ratio"),
    };
    let thick_raw = (clamp_num(src.get("thick"), 2.0, 36.0, cur_num("thick", 6.0)) * 2.0).round() / 2.0;
    let thick_val = if (thick_raw.fract()).abs() < 1e-9 {
        json!(thick_raw as i64)
    } else {
        json!(thick_raw)
    };
    let c1 = src
        .get("c1")
        .and_then(|v| v.as_str())
        .filter(|s| is_hex6(s))
        .map(String::from)
        .unwrap_or_else(|| cur_str("c1", "#ff0033"));
    let c2 = src
        .get("c2")
        .and_then(|v| v.as_str())
        .filter(|s| is_hex6(s))
        .map(String::from)
        .unwrap_or_else(|| cur_str("c2", "#ff4d6d"));
    let tag = src
        .get("tag")
        .and_then(|v| v.as_str())
        .map(|s| s.chars().take(24).collect::<String>())
        .unwrap_or_else(|| cur_str("tag", "GAMING LIVE"));

    Some(json!({
        "preset": preset,
        "w": clamp_num(src.get("w"), 120.0, 1920.0, cur_num("w", 640.0)).round() as i64,
        "h": clamp_num(src.get("h"), 90.0, 1080.0, cur_num("h", 360.0)).round() as i64,
        "corner": corner,
        "thick": thick_val,
        "cornerSize": clamp_num(src.get("cornerSize"), 4.0, 60.0, cur_num("cornerSize", 18.0)).round() as i64,
        "glow": clamp_num(src.get("glow"), 0.0, 100.0, cur_num("glow", 70.0)).round() as i64,
        "c1": c1,
        "c2": c2,
        "showLive": src.get("showLive").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showLive", true)),
        "showBar": src.get("showBar").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showBar", true)),
        "showBrackets": src.get("showBrackets").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showBrackets", true)),
        "bpmSync": src.get("bpmSync").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("bpmSync", false)),
        "lockRatio": src.get("lockRatio").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("lockRatio", false)),
        "obsFit": obs_fit,
        "tag": tag,
        "badgePos": badge_pos,
        "inputPulse": src.get("inputPulse").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("inputPulse", false)),
        "editorId": clean_str(src.get("editorId"), 32, ""),
        "userEdited": true,
        "updatedAt": now_ms()
    }))
}

pub fn default_input_config() -> Value {
    json!({
        "layout": "wasd-minimal",
        "theme": "cyber-outline",
        "accent": "#38bdf8",
        "pressColor": "#07101d",
        "pressBg": "#ffffff",
        "scale": 90,
        "keyboardScale": 100,
        "mouseScale": 100,
        "slant": 10,
        "mouseGap": 20,
        "borderWidth": 1.5,
        "glow": 70,
        "overallOpacity": 100,
        "idleOpacity": 25,
        "idleDelayMs": 3000,
        "idleFill": 8,
        "mouseBodyOpacity": 50,
        "showMouse": true,
        "showMove": false,
        "moveSensitivity": 100,
        "showApm": false,
        "bpmSync": false,
        "holdDeepen": true,
        "obsFit": false,
        "fadeMs": 75,
        "editorId": "",
        "userEdited": false,
        "updatedAt": 0
    })
}

pub fn sanitize_input_config(raw: &Value, cur: &Value) -> Option<Value> {
    let obj = raw.as_object()?;
    let src = if obj.get("type").and_then(|v| v.as_str()) == Some("input_config") {
        obj.get("config").and_then(|v| v.as_object()).unwrap_or(obj)
    } else {
        obj
    };
    let cur_obj = cur.as_object();
    let cur_str = |k: &str, d: &str| -> String {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_str())
            .unwrap_or(d)
            .to_string()
    };
    let cur_num = |k: &str, d: f64| -> f64 {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_f64())
            .unwrap_or(d)
    };
    let cur_bool = |k: &str, d: bool| -> bool {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_bool())
            .unwrap_or(d)
    };

    let layout_in = src.get("layout").and_then(|v| v.as_str()).unwrap_or("");
    let layout = if matches!(
        layout_in,
        "wasd-minimal" | "ultra-slim" | "ow-combat" | "moba-skill" | "compact-keys"
    ) {
        layout_in.to_string()
    } else {
        cur_str("layout", "wasd-minimal")
    };
    let theme_in = src.get("theme").and_then(|v| v.as_str()).unwrap_or("");
    let theme = if matches!(
        theme_in,
        "cyber-outline" | "neon-purple" | "yt-red" | "val-cyan" | "glass-dark"
    ) {
        theme_in.to_string()
    } else {
        cur_str("theme", "cyber-outline")
    };
    let bw_raw = (clamp_num(src.get("borderWidth"), 1.0, 6.0, cur_num("borderWidth", 1.5)) * 2.0)
        .round()
        / 2.0;
    let bw_val = if bw_raw.fract().abs() < 1e-9 {
        json!(bw_raw as i64)
    } else {
        json!(bw_raw)
    };
    let hex_or = |k: &str, d: &str| -> String {
        src.get(k)
            .and_then(|v| v.as_str())
            .filter(|s| is_hex6(s))
            .map(String::from)
            .unwrap_or_else(|| cur_str(k, d))
    };

    Some(json!({
        "layout": layout,
        "theme": theme,
        "accent": hex_or("accent", "#38bdf8"),
        "pressColor": hex_or("pressColor", "#07101d"),
        "pressBg": hex_or("pressBg", "#ffffff"),
        "scale": clamp_num(src.get("scale"), 20.0, 200.0, cur_num("scale", 90.0)).round() as i64,
        "keyboardScale": clamp_num(src.get("keyboardScale"), 50.0, 200.0, cur_num("keyboardScale", 100.0)).round() as i64,
        "mouseScale": clamp_num(src.get("mouseScale"), 50.0, 200.0, cur_num("mouseScale", 100.0)).round() as i64,
        "slant": clamp_num(src.get("slant"), 0.0, 18.0, cur_num("slant", 10.0)).round() as i64,
        "mouseGap": clamp_num(src.get("mouseGap"), 0.0, 180.0, cur_num("mouseGap", 20.0)).round() as i64,
        "borderWidth": bw_val,
        "glow": clamp_num(src.get("glow"), 0.0, 100.0, cur_num("glow", 70.0)).round() as i64,
        "overallOpacity": clamp_num(src.get("overallOpacity"), 15.0, 100.0, cur_num("overallOpacity", 100.0)).round() as i64,
        "idleOpacity": clamp_num(src.get("idleOpacity"), 0.0, 100.0, cur_num("idleOpacity", 25.0)).round() as i64,
        "idleDelayMs": clamp_num(src.get("idleDelayMs"), 0.0, 15000.0, cur_num("idleDelayMs", 3000.0)).round() as i64,
        "idleFill": clamp_num(src.get("idleFill"), 0.0, 85.0, cur_num("idleFill", 8.0)).round() as i64,
        "mouseBodyOpacity": clamp_num(src.get("mouseBodyOpacity"), 0.0, 50.0, cur_num("mouseBodyOpacity", 50.0)).round() as i64,
        "showMouse": src.get("showMouse").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showMouse", true)),
        "showMove": src.get("showMove").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showMove", false)),
        "moveSensitivity": clamp_num(src.get("moveSensitivity"), 20.0, 300.0, cur_num("moveSensitivity", 100.0)).round() as i64,
        "showApm": src.get("showApm").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showApm", false)),
        "bpmSync": src.get("bpmSync").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("bpmSync", false)),
        "holdDeepen": src.get("holdDeepen").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("holdDeepen", true)),
        "obsFit": src.get("obsFit").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("obsFit", false)),
        "fadeMs": clamp_num(src.get("fadeMs"), 0.0, 350.0, cur_num("fadeMs", 75.0)).round() as i64,
        "editorId": clean_str(src.get("editorId"), 32, ""),
        "userEdited": true,
        "updatedAt": now_ms()
    }))
}

pub fn default_gear_config() -> Value {
    json!({
        "displayMode": "ticker",
        "activeGameId": "valorant",
        "games": [
            {
                "id": "valorant",
                "name": "VALORANT",
                "dpi": 800,
                "sens": 0.3,
                "yaw": 0.07,
                "scopeNote": "800 × 0.30",
                "crosshair": ""
            },
            {
                "id": "ow2",
                "name": "OVERWATCH 2",
                "dpi": 800,
                "sens": 4.5,
                "yaw": 0.0066,
                "scopeNote": "全英雄通用",
                "crosshair": ""
            },
            {
                "id": "cs2",
                "name": "CS2",
                "dpi": 800,
                "sens": 0.95,
                "yaw": 0.022,
                "scopeNote": "",
                "crosshair": ""
            }
        ],
        "peripherals": {
            "mouse": "毒蝰 Mini 有线",
            "keyboard": "醉鹿 G60",
            "mousepad": "国产剑匠零 20r",
            "headset": "",
            "monitor": "",
            "extra": ""
        },
        "stats": {
            "showStats": false,
            "wins": 0,
            "losses": 0,
            "showPeakHr": true,
            "showPeakKps": true
        },
        "pages": ["sens", "gear"],
        "intervalSec": 5,
        "theme": "cyber-outline",
        "accent": "#38bdf8",
        "bpmSync": true,
        "opacity": 92,
        "solidBg": false,
        "width": 360,
        "scale": 100,
        "obsFit": false,
        "editorId": "",
        "userEdited": false,
        "updatedAt": 0
    })
}

pub fn sanitize_gear_config(raw: &Value, cur: &Value) -> Option<Value> {
    let obj = raw.as_object()?;
    let src = if obj.get("type").and_then(|v| v.as_str()) == Some("gear_config") {
        obj.get("config").and_then(|v| v.as_object()).unwrap_or(obj)
    } else {
        obj
    };
    let def = default_gear_config();
    let cur_obj = cur.as_object();
    let cur_str = |k: &str, d: &str| -> String {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_str())
            .unwrap_or(d)
            .to_string()
    };
    let cur_num = |k: &str, d: f64| -> f64 {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_f64())
            .unwrap_or(d)
    };
    let cur_bool = |k: &str, d: bool| -> bool {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_bool())
            .unwrap_or(d)
    };

    let mut games: Vec<Value> = cur_obj
        .and_then(|o| o.get("games"))
        .and_then(|v| v.as_array())
        .cloned()
        .unwrap_or_else(|| def["games"].as_array().cloned().unwrap_or_default());

    if let Some(arr) = src.get("games").and_then(|v| v.as_array()) {
        if !arr.is_empty() {
            let mut cleaned = Vec::new();
            for (i, g) in arr.iter().take(12).enumerate() {
                let Some(go) = g.as_object() else { continue };
                let fallback_id = format!("game-{}", i + 1);
                let raw_id: String = clean_str(go.get("id"), 24, &fallback_id)
                    .to_ascii_lowercase()
                    .chars()
                    .filter(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || *c == '_' || *c == '-')
                    .collect();
                let id = if raw_id.is_empty() { fallback_id } else { raw_id };
                let nm_raw = clean_str(go.get("name"), 28, "GAME");
                let nm = if nm_raw.trim().is_empty() {
                    "GAME".to_string()
                } else {
                    nm_raw.trim().to_string()
                };
                let dpi = clamp_num(go.get("dpi"), 100.0, 32000.0, 800.0).round() as i64;
                let sens = (clamp_num(go.get("sens"), 0.01, 200.0, 1.0) * 1000.0).round() / 1000.0;
                let yaw = (clamp_num(go.get("yaw"), 0.001, 1.0, 0.022) * 100000.0).round() / 100000.0;
                cleaned.push(json!({
                    "id": id,
                    "name": nm,
                    "dpi": dpi,
                    "sens": sens,
                    "yaw": yaw,
                    "scopeNote": clean_str(go.get("scopeNote"), 48, ""),
                    "crosshair": clean_str(go.get("crosshair"), 64, "")
                }));
            }
            if !cleaned.is_empty() {
                games = cleaned;
            }
        }
    }

    let first_gid = games
        .first()
        .and_then(|g| g.get("id"))
        .and_then(|v| v.as_str())
        .unwrap_or("valorant")
        .to_string();
    let cur_aid = cur_str("activeGameId", &first_gid);
    let mut active_game_id = clean_str(src.get("activeGameId"), 24, &cur_aid);
    if !games
        .iter()
        .any(|g| g.get("id").and_then(|v| v.as_str()) == Some(active_game_id.as_str()))
    {
        active_game_id = first_gid;
    }

    let cur_p = cur_obj
        .and_then(|o| o.get("peripherals"))
        .and_then(|v| v.as_object())
        .unwrap_or_else(|| def["peripherals"].as_object().unwrap());
    let src_p = src.get("peripherals").and_then(|v| v.as_object());
    let p_str = |k: &str, max_l: usize| -> String {
        let fb = cur_p.get(k).and_then(|v| v.as_str()).unwrap_or("");
        clean_str(src_p.and_then(|m| m.get(k)), max_l, fb)
    };
    let peripherals = json!({
        "mouse": p_str("mouse", 48),
        "keyboard": p_str("keyboard", 48),
        "mousepad": p_str("mousepad", 48),
        "headset": p_str("headset", 48),
        "monitor": p_str("monitor", 48),
        "extra": p_str("extra", 64)
    });

    let cur_s = cur_obj
        .and_then(|o| o.get("stats"))
        .and_then(|v| v.as_object())
        .unwrap_or_else(|| def["stats"].as_object().unwrap());
    let src_s = src.get("stats").and_then(|v| v.as_object());
    let stats = json!({
        "showStats": src_s.and_then(|m| m.get("showStats")).and_then(|v| v.as_bool())
            .unwrap_or_else(|| cur_s.get("showStats").and_then(|v| v.as_bool()).unwrap_or(false)),
        "wins": clamp_num(src_s.and_then(|m| m.get("wins")), 0.0, 999.0,
            cur_s.get("wins").and_then(|v| v.as_f64()).unwrap_or(0.0)).round() as i64,
        "losses": clamp_num(src_s.and_then(|m| m.get("losses")), 0.0, 999.0,
            cur_s.get("losses").and_then(|v| v.as_f64()).unwrap_or(0.0)).round() as i64,
        "showPeakHr": src_s.and_then(|m| m.get("showPeakHr")).and_then(|v| v.as_bool())
            .unwrap_or_else(|| cur_s.get("showPeakHr").and_then(|v| v.as_bool()).unwrap_or(true)),
        "showPeakKps": src_s.and_then(|m| m.get("showPeakKps")).and_then(|v| v.as_bool())
            .unwrap_or_else(|| cur_s.get("showPeakKps").and_then(|v| v.as_bool()).unwrap_or(true))
    });

    let mut pages: Vec<String> = cur_obj
        .and_then(|o| o.get("pages"))
        .and_then(|v| v.as_array())
        .map(|arr| {
            arr.iter()
                .filter_map(|x| x.as_str().map(String::from))
                .collect()
        })
        .filter(|v: &Vec<String>| !v.is_empty())
        .unwrap_or_else(|| vec!["sens".to_string(), "gear".to_string()]);
    if let Some(arr) = src.get("pages").and_then(|v| v.as_array()) {
        let mut filtered = Vec::new();
        for p in arr {
            if let Some(s) = p.as_str() {
                if matches!(s, "sens" | "gear" | "stats") && !filtered.iter().any(|x| x == s) {
                    filtered.push(s.to_string());
                }
            }
        }
        if !filtered.is_empty() {
            pages = filtered;
        }
    }

    let dm_in = src.get("displayMode").and_then(|v| v.as_str()).unwrap_or("");
    let display_mode = if matches!(dm_in, "ticker" | "bare" | "card") {
        dm_in.to_string()
    } else {
        cur_str("displayMode", "ticker")
    };
    let th_in = src.get("theme").and_then(|v| v.as_str()).unwrap_or("");
    let theme = if matches!(
        th_in,
        "cyber-outline" | "neon-purple" | "yt-red" | "val-cyan" | "glass-dark"
    ) {
        th_in.to_string()
    } else {
        cur_str("theme", "cyber-outline")
    };
    let accent = src
        .get("accent")
        .and_then(|v| v.as_str())
        .filter(|s| is_hex6(s))
        .map(String::from)
        .unwrap_or_else(|| cur_str("accent", "#38bdf8"));

    Some(json!({
        "displayMode": display_mode,
        "activeGameId": active_game_id,
        "games": games,
        "peripherals": peripherals,
        "stats": stats,
        "pages": pages,
        "intervalSec": clamp_num(src.get("intervalSec"), 2.0, 60.0, cur_num("intervalSec", 5.0)).round() as i64,
        "theme": theme,
        "accent": accent,
        "bpmSync": src.get("bpmSync").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("bpmSync", true)),
        "opacity": clamp_num(src.get("opacity"), 20.0, 100.0, cur_num("opacity", 92.0)).round() as i64,
        "solidBg": src.get("solidBg").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("solidBg", false)),
        "width": clamp_num(src.get("width"), 220.0, 560.0, cur_num("width", 360.0)).round() as i64,
        "scale": clamp_num(src.get("scale"), 25.0, 200.0, cur_num("scale", 100.0)).round() as i64,
        "obsFit": src.get("obsFit").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("obsFit", false)),
        "editorId": clean_str(src.get("editorId"), 32, ""),
        "userEdited": true,
        "updatedAt": now_ms()
    }))
}

pub fn default_stage_config() -> Value {
    json!({
        "canvasW": 1920,
        "canvasH": 1080,
        "editMode": false,
        "showSafeZones": false,
        "autoLaunchNative": false,
        "widgets": {
            "pulse": { "enabled": true, "x": 40, "y": 820, "scale": 1, "scaleX": 1, "scaleY": 1, "zIndex": 20, "locked": false },
            "input-kbd": { "enabled": true, "x": 560, "y": 830, "scale": 1, "scaleX": 1, "scaleY": 1, "zIndex": 30, "locked": false },
            "input-mouse": { "enabled": true, "x": 830, "y": 830, "scale": 1, "scaleX": 1, "scaleY": 1, "zIndex": 31, "locked": false },
            "cam-main": { "enabled": false, "x": 0, "y": 40, "scale": 1, "scaleX": 1, "scaleY": 1, "zIndex": 10, "locked": false },
            "cam-hand": { "enabled": true, "x": 1480, "y": 670, "scale": 1, "scaleX": 1, "scaleY": 1, "zIndex": 15, "locked": false },
            "gear": { "enabled": true, "x": 1520, "y": 40, "scale": 1, "scaleX": 1, "scaleY": 1, "zIndex": 25, "locked": false }
        },
        "editorId": "",
        "userEdited": false,
        "updatedAt": 0
    })
}

fn round2_json(v: f64) -> Value {
    let r = (v * 100.0).round() / 100.0;
    if r.fract().abs() < 1e-9 {
        json!(r as i64)
    } else {
        json!(r)
    }
}

pub fn sanitize_stage_config(raw: &Value, cur: &Value) -> Option<Value> {
    let obj = raw.as_object()?;
    let src = if obj.get("type").and_then(|v| v.as_str()) == Some("stage_config") {
        obj.get("config").and_then(|v| v.as_object()).unwrap_or(obj)
    } else {
        obj
    };
    let def = default_stage_config();
    let cur_obj = cur.as_object();
    let cur_num = |k: &str, d: f64| -> f64 {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_f64())
            .unwrap_or(d)
    };
    let cur_bool = |k: &str, d: bool| -> bool {
        cur_obj
            .and_then(|o| o.get(k))
            .and_then(|v| v.as_bool())
            .unwrap_or(d)
    };

    let canvas_w = clamp_num(src.get("canvasW"), 640.0, 3840.0, cur_num("canvasW", 1920.0)).round() as i64;
    let canvas_h = clamp_num(src.get("canvasH"), 360.0, 2160.0, cur_num("canvasH", 1080.0)).round() as i64;
    let min_x = -120.0;
    let min_y = -120.0;
    let max_x = (canvas_w - 24).max(0) as f64;
    let max_y = (canvas_h - 24).max(0) as f64;

    let src_w = src.get("widgets").and_then(|v| v.as_object());
    let legacy_input = src_w.and_then(|m| m.get("input")).and_then(|v| v.as_object());
    let mut widgets = Map::new();

    for id in STAGE_WIDGET_IDS {
        let cur_slot = cur_obj
            .and_then(|o| o.get("widgets"))
            .and_then(|w| w.get(id))
            .and_then(|v| v.as_object())
            .unwrap_or_else(|| def["widgets"][id].as_object().unwrap());

        let mut in_slot = src_w.and_then(|m| m.get(id)).and_then(|v| v.as_object());
        let mut dx = 0.0;
        let mut dz = 0.0;
        if in_slot.is_none() {
            if let Some(leg) = legacy_input {
                if id == "input-kbd" {
                    in_slot = Some(leg);
                } else if id == "input-mouse" {
                    in_slot = Some(leg);
                    dx = 280.0;
                    dz = 1.0;
                }
            }
        }

        let cur_scale = clamp_num(cur_slot.get("scale"), 0.25, 3.0, 1.0);
        let cur_sx = clamp_num(cur_slot.get("scaleX").or_else(|| cur_slot.get("scale")), 0.25, 3.0, cur_scale);
        let cur_sy = clamp_num(cur_slot.get("scaleY").or_else(|| cur_slot.get("scale")), 0.25, 3.0, cur_scale);

        let mut scale_x = cur_sx;
        let mut scale_y = cur_sy;
        let mut scale = cur_scale;

        if let Some(ins) = in_slot {
            if ins.contains_key("scaleX") || ins.contains_key("scaleY") {
                let base_in = ins
                    .get("scale")
                    .map(|v| clamp_num(Some(v), 0.25, 3.0, cur_scale));
                scale_x = (clamp_num(ins.get("scaleX"), 0.25, 3.0, base_in.unwrap_or(cur_sx)) * 100.0).round() / 100.0;
                scale_y = (clamp_num(ins.get("scaleY"), 0.25, 3.0, base_in.unwrap_or(cur_sy)) * 100.0).round() / 100.0;
                scale = (((scale_x + scale_y) / 2.0) * 100.0).round() / 100.0;
            } else if ins.contains_key("scale") {
                scale = (clamp_num(ins.get("scale"), 0.25, 3.0, cur_scale) * 100.0).round() / 100.0;
                scale_x = scale;
                scale_y = scale;
            }
        }

        let cur_x = cur_slot.get("x").and_then(|v| v.as_f64()).unwrap_or(0.0);
        let cur_y = cur_slot.get("y").and_then(|v| v.as_f64()).unwrap_or(0.0);
        let cur_z = cur_slot.get("zIndex").and_then(|v| v.as_f64()).unwrap_or(10.0);

        let x_val = match in_slot.and_then(|ins| ins.get("x")) {
            Some(v) => {
                let raw_n = clamp_num(Some(v), f64::NEG_INFINITY, f64::INFINITY, f64::NAN);
                if raw_n.is_finite() {
                    (raw_n + dx).clamp(min_x, max_x).round() as i64
                } else {
                    cur_x.clamp(min_x, max_x).round() as i64
                }
            }
            None => cur_x.clamp(min_x, max_x).round() as i64,
        };
        let y_val = clamp_num(in_slot.and_then(|ins| ins.get("y")), min_y, max_y, cur_y).round() as i64;
        let z_val = match in_slot.and_then(|ins| ins.get("zIndex")) {
            Some(v) => {
                let raw_n = clamp_num(Some(v), f64::NEG_INFINITY, f64::INFINITY, f64::NAN);
                if raw_n.is_finite() {
                    (raw_n + dz).clamp(0.0, 100.0).round() as i64
                } else {
                    cur_z.clamp(0.0, 100.0).round() as i64
                }
            }
            None => cur_z.clamp(0.0, 100.0).round() as i64,
        };

        let enabled = in_slot
            .and_then(|ins| ins.get("enabled"))
            .and_then(|v| v.as_bool())
            .unwrap_or_else(|| cur_slot.get("enabled").and_then(|v| v.as_bool()).unwrap_or(false));
        let locked = in_slot
            .and_then(|ins| ins.get("locked"))
            .and_then(|v| v.as_bool())
            .unwrap_or_else(|| cur_slot.get("locked").and_then(|v| v.as_bool()).unwrap_or(false));

        widgets.insert(
            id.to_string(),
            json!({
                "enabled": enabled,
                "x": x_val,
                "y": y_val,
                "scale": round2_json(scale),
                "scaleX": round2_json(scale_x),
                "scaleY": round2_json(scale_y),
                "zIndex": z_val,
                "locked": locked
            }),
        );
    }

    Some(json!({
        "canvasW": canvas_w,
        "canvasH": canvas_h,
        "editMode": src.get("editMode").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("editMode", false)),
        "showSafeZones": src.get("showSafeZones").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("showSafeZones", false)),
        "autoLaunchNative": src.get("autoLaunchNative").and_then(|v| v.as_bool()).unwrap_or_else(|| cur_bool("autoLaunchNative", false)),
        "widgets": Value::Object(widgets),
        "editorId": clean_str(src.get("editorId"), 32, ""),
        "userEdited": true,
        "updatedAt": now_ms()
    }))
}

pub fn sanitize_stage_preset_store(raw: &Value, companion_style: &Value) -> Value {
    let list_in = raw
        .get("presets")
        .and_then(|v| v.as_array())
        .cloned()
        .unwrap_or_default();
    let mut seen: HashSet<String> = HashSet::new();
    let mut presets: Vec<Value> = Vec::new();
    let now = now_ms();
    let def_stage = default_stage_config();
    let def_cam_main = default_cam_config("main");
    let def_cam_hand = default_cam_config("hand");
    let def_inp = default_input_config();
    let def_gear = default_gear_config();

    for item in list_in {
        if presets.len() >= MAX_STAGE_PRESETS {
            break;
        }
        let Some(io) = item.as_object() else { continue };
        let id = sanitize_preset_id(io.get("id").and_then(|v| v.as_str()));
        if id.is_empty() || !seen.insert(id.clone()) {
            continue;
        }
        let raw_snap = io.get("snapshot").and_then(|v| v.as_object());
        let snap_stage = raw_snap
            .and_then(|s| s.get("stage"))
            .and_then(|v| sanitize_stage_config(v, &def_stage))
            .unwrap_or(Value::Null);
        let snap_cam_main = raw_snap
            .and_then(|s| s.get("camMain"))
            .and_then(|v| sanitize_cam_config(v, &def_cam_main))
            .unwrap_or(Value::Null);
        let snap_cam_hand = raw_snap
            .and_then(|s| s.get("camHand"))
            .and_then(|v| sanitize_cam_config(v, &def_cam_hand))
            .unwrap_or(Value::Null);
        let snap_input = raw_snap
            .and_then(|s| s.get("input"))
            .and_then(|v| sanitize_input_config(v, &def_inp))
            .unwrap_or(Value::Null);
        let snap_gear = raw_snap
            .and_then(|s| s.get("gear"))
            .and_then(|v| sanitize_gear_config(v, &def_gear))
            .unwrap_or(Value::Null);
        let snap_style = raw_snap
            .and_then(|s| s.get("style"))
            .and_then(|v| sanitize_style(v, companion_style))
            .unwrap_or(Value::Null);

        let created_at = io
            .get("createdAt")
            .and_then(|v| v.as_i64().or_else(|| v.as_f64().map(|f| f as i64)))
            .filter(|&n| n > 0)
            .unwrap_or(now);
        let updated_at = io
            .get("updatedAt")
            .and_then(|v| v.as_i64().or_else(|| v.as_f64().map(|f| f as i64)))
            .filter(|&n| n > 0)
            .unwrap_or(now);

        presets.push(json!({
            "id": id,
            "name": sanitize_preset_name(io.get("name").and_then(|v| v.as_str()), "未命名方案"),
            "createdAt": created_at,
            "updatedAt": updated_at,
            "snapshot": {
                "stage": snap_stage,
                "camMain": snap_cam_main,
                "camHand": snap_cam_hand,
                "input": snap_input,
                "gear": snap_gear,
                "style": snap_style
            }
        }));
    }

    let mut active_id = sanitize_preset_id(raw.get("activePresetId").and_then(|v| v.as_str()));
    if !active_id.is_empty() && !seen.contains(&active_id) {
        active_id.clear();
    }

    json!({
        "version": 1,
        "activePresetId": active_id,
        "presets": presets
    })
}

pub fn atomic_write_file(dir: &Path, path: &Path, content: &str) {
    let _ = fs::create_dir_all(dir);
    let tmp = PathBuf::from(format!("{}.tmp", path.display()));
    if fs::write(&tmp, content.as_bytes()).is_ok() {
        if fs::rename(&tmp, path).is_err() {
            let _ = fs::copy(&tmp, path);
            let _ = fs::remove_file(&tmp);
        }
    } else {
        let _ = fs::remove_file(&tmp);
    }
}

struct PendingSave {
    path: PathBuf,
    payload: String,
    due: Instant,
}

#[derive(Clone)]
struct CachedVal {
    val: Value,
    json: Arc<str>,
    safe_json: Arc<str>,
}

impl CachedVal {
    fn new(val: Value) -> Self {
        let raw = serde_json::to_string(&val).unwrap_or_else(|_| "{}".into());
        let json: Arc<str> = Arc::from(raw.as_str());
        let safe_json = if raw.contains('<') {
            Arc::from(raw.replace('<', "\\u003c"))
        } else {
            Arc::clone(&json)
        };
        Self { val, json, safe_json }
    }
}

pub struct ConfigManager {
    pub history_dir: PathBuf,
    styles: RwLock<HashMap<String, CachedVal>>,
    cams: RwLock<HashMap<String, CachedVal>>,
    gears: RwLock<HashMap<String, CachedVal>>,
    stage: RwLock<CachedVal>,
    presets: RwLock<CachedVal>,
    obs_mid_bpm: AtomicI64,
    obs_high_bpm: AtomicI64,
    pending_saves: Mutex<HashMap<String, PendingSave>>,
}

impl ConfigManager {
    pub fn new(history_dir: PathBuf) -> Arc<Self> {
        let mgr = Arc::new(Self {
            history_dir,
            styles: RwLock::new(HashMap::new()),
            cams: RwLock::new(HashMap::new()),
            gears: RwLock::new(HashMap::new()),
            stage: RwLock::new(CachedVal::new(default_stage_config())),
            presets: RwLock::new(CachedVal::new(json!({"version": 1, "activePresetId": "", "presets": []}))),
            obs_mid_bpm: AtomicI64::new(92),
            obs_high_bpm: AtomicI64::new(105),
            pending_saves: Mutex::new(HashMap::new()),
        });
        mgr.load_initial();
        mgr
    }

    fn update_obs_bpm_thresholds(&self, style: &Value) {
        let mid = style.get("midBpm").and_then(|v| v.as_i64()).unwrap_or(92);
        let high = style.get("highBpm").and_then(|v| v.as_i64()).unwrap_or(105);
        self.obs_mid_bpm.store(mid, Ordering::Relaxed);
        self.obs_high_bpm.store(high, Ordering::Relaxed);
    }

    pub fn obs_bpm_thresholds(&self) -> (i64, i64) {
        (
            self.obs_mid_bpm.load(Ordering::Relaxed),
            self.obs_high_bpm.load(Ordering::Relaxed),
        )
    }

    fn load_json_with_sanitizer<F>(path: &Path, seed: Value, sanitize: F) -> Value
    where
        F: Fn(&Value, &Value) -> Option<Value>,
    {
        if let Ok(raw_text) = fs::read_to_string(path) {
            if let Ok(raw_val) = serde_json::from_str::<Value>(&raw_text) {
                if let Some(mut clean) = sanitize(&raw_val, &seed) {
                    if let Some(co) = clean.as_object_mut() {
                        if co.contains_key("userEdited") {
                            let ue = raw_val.get("userEdited").and_then(|v| v.as_bool()) != Some(false);
                            co.insert("userEdited".into(), json!(ue));
                        }
                        if co.contains_key("updatedAt") {
                            let ua = raw_val
                                .get("updatedAt")
                                .and_then(|v| v.as_i64().or_else(|| v.as_f64().map(|f| f as i64)))
                                .unwrap_or_else(now_ms);
                            co.insert("updatedAt".into(), json!(ua));
                        }
                    }
                    return clean;
                }
            }
        }
        seed
    }

    fn load_initial(&self) {
        let obs_style = Self::load_json_with_sanitizer(
            &self.history_dir.join("style-config.json"),
            default_style(),
            sanitize_style,
        );
        self.update_obs_bpm_thresholds(&obs_style);
        let comp_style = Self::load_json_with_sanitizer(
            &self.history_dir.join("style-config-companion.json"),
            obs_style.clone(),
            sanitize_style,
        );
        {
            let mut m = self.styles.write().unwrap();
            m.insert("obs".into(), CachedVal::new(obs_style));
            m.insert("companion".into(), CachedVal::new(comp_style.clone()));
        }

        for slot in ["main", "hand"] {
            let obs_file = if slot == "main" {
                "cam-config.json".to_string()
            } else {
                format!("cam-config-{slot}.json")
            };
            let comp_file = if slot == "main" {
                "cam-config-companion.json".to_string()
            } else {
                format!("cam-config-{slot}-companion.json")
            };
            let obs_cam = Self::load_json_with_sanitizer(
                &self.history_dir.join(&obs_file),
                default_cam_config(slot),
                sanitize_cam_config,
            );
            let comp_cam = Self::load_json_with_sanitizer(
                &self.history_dir.join(&comp_file),
                obs_cam.clone(),
                sanitize_cam_config,
            );
            let mut m = self.cams.write().unwrap();
            m.insert(format!("{slot}:obs"), CachedVal::new(obs_cam));
            m.insert(format!("{slot}:companion"), CachedVal::new(comp_cam));
        }

        let obs_gear = Self::load_json_with_sanitizer(
            &self.history_dir.join("gear-config.json"),
            default_gear_config(),
            sanitize_gear_config,
        );
        let comp_gear = Self::load_json_with_sanitizer(
            &self.history_dir.join("gear-config-companion.json"),
            obs_gear.clone(),
            sanitize_gear_config,
        );
        {
            let mut m = self.gears.write().unwrap();
            m.insert("obs".into(), CachedVal::new(obs_gear));
            m.insert("companion".into(), CachedVal::new(comp_gear));
        }

        let st = Self::load_json_with_sanitizer(
            &self.history_dir.join("stage-config.json"),
            default_stage_config(),
            sanitize_stage_config,
        );
        *self.stage.write().unwrap() = CachedVal::new(st);

        let p_path = self.history_dir.join("stage-presets.json");
        if let Ok(raw_text) = fs::read_to_string(&p_path) {
            if let Ok(raw_val) = serde_json::from_str::<Value>(&raw_text) {
                let clean = sanitize_stage_preset_store(&raw_val, &comp_style);
                *self.presets.write().unwrap() = CachedVal::new(clean);
            }
        }
    }

    fn save_value(&self, key: &str, file_name: &str, val: &Value, async_save: bool) {
        let path = self.history_dir.join(file_name);
        let payload = serde_json::to_string_pretty(val).unwrap_or_else(|_| "{}".into());
        if async_save {
            let mut map = self.pending_saves.lock().unwrap();
            map.insert(
                key.to_string(),
                PendingSave {
                    path,
                    payload,
                    due: Instant::now() + Duration::from_millis(180),
                },
            );
        } else {
            self.pending_saves.lock().unwrap().remove(key);
            atomic_write_file(&self.history_dir, &path, &payload);
        }
    }

    pub fn flush_due_saves(&self, force_all: bool) {
        let now = Instant::now();
        let ready: Vec<PendingSave> = {
            let mut map = self.pending_saves.lock().unwrap();
            let keys: Vec<String> = map
                .iter()
                .filter(|(_, v)| force_all || v.due <= now)
                .map(|(k, _)| k.clone())
                .collect();
            let mut out = Vec::with_capacity(keys.len());
            for k in keys {
                if let Some(item) = map.remove(&k) {
                    out.push(item);
                }
            }
            out
        };
        for item in ready {
            atomic_write_file(&self.history_dir, &item.path, &item.payload);
        }
    }

    pub fn get_style(&self, prof_raw: Option<&str>) -> Value {
        let prof = sanitize_profile(prof_raw);
        let m = self.styles.read().unwrap();
        m.get(prof).map(|c| c.val.clone()).unwrap_or_else(default_style)
    }

    pub fn get_style_json(&self, prof_raw: Option<&str>) -> Arc<str> {
        let prof = sanitize_profile(prof_raw);
        let m = self.styles.read().unwrap();
        m.get(prof)
            .map(|c| Arc::clone(&c.json))
            .unwrap_or_else(|| CachedVal::new(default_style()).json)
    }

    pub fn get_style_safe_json(&self, prof_raw: Option<&str>) -> Arc<str> {
        let prof = sanitize_profile(prof_raw);
        let m = self.styles.read().unwrap();
        m.get(prof)
            .map(|c| Arc::clone(&c.safe_json))
            .unwrap_or_else(|| CachedVal::new(default_style()).safe_json)
    }

    pub fn update_style(&self, prof_raw: Option<&str>, raw: &Value, async_save: bool) -> Option<Value> {
        let prof = sanitize_profile(prof_raw);
        let next = {
            let mut m = self.styles.write().unwrap();
            let cur = m.get(prof).map(|c| c.val.clone()).unwrap_or_else(default_style);
            let clean = sanitize_style(raw, &cur)?;
            if prof == "obs" {
                self.update_obs_bpm_thresholds(&clean);
            }
            m.insert(prof.to_string(), CachedVal::new(clean.clone()));
            clean
        };
        let fname = if prof == "companion" {
            "style-config-companion.json"
        } else {
            "style-config.json"
        };
        self.save_value(&format!("style:{prof}"), fname, &next, async_save);
        Some(next)
    }

    fn get_cam_cached(&self, slot_raw: Option<&str>, prof_raw: Option<&str>) -> CachedVal {
        let slot = sanitize_cam_slot(slot_raw);
        let prof = sanitize_profile(prof_raw);
        let key = format!("{slot}:{prof}");
        {
            let m = self.cams.read().unwrap();
            if let Some(v) = m.get(&key) {
                return v.clone();
            }
        }
        let mut m = self.cams.write().unwrap();
        if let Some(v) = m.get(&key) {
            return v.clone();
        }
        let seed = if prof == "companion" {
            m.get(&format!("{slot}:obs"))
                .map(|c| c.val.clone())
                .unwrap_or_else(|| default_cam_config(&slot))
        } else {
            default_cam_config(&slot)
        };
        let fname = cam_filename(&slot, prof);
        let loaded = Self::load_json_with_sanitizer(&self.history_dir.join(&fname), seed, sanitize_cam_config);
        let cv = CachedVal::new(loaded);
        m.insert(key, cv.clone());
        cv
    }

    pub fn get_cam(&self, slot_raw: Option<&str>, prof_raw: Option<&str>) -> Value {
        self.get_cam_cached(slot_raw, prof_raw).val
    }

    pub fn get_cam_json(&self, slot_raw: Option<&str>, prof_raw: Option<&str>) -> Arc<str> {
        self.get_cam_cached(slot_raw, prof_raw).json
    }

    pub fn get_cam_safe_json(&self, slot_raw: Option<&str>, prof_raw: Option<&str>) -> Arc<str> {
        self.get_cam_cached(slot_raw, prof_raw).safe_json
    }

    pub fn update_cam(
        &self,
        slot_raw: Option<&str>,
        prof_raw: Option<&str>,
        raw: &Value,
        async_save: bool,
    ) -> Option<Value> {
        let slot = sanitize_cam_slot(slot_raw);
        let prof = sanitize_profile(prof_raw);
        let cur = self.get_cam(Some(&slot), Some(prof));
        let clean = sanitize_cam_config(raw, &cur)?;
        let key = format!("{slot}:{prof}");
        self.cams
            .write()
            .unwrap()
            .insert(key.clone(), CachedVal::new(clean.clone()));
        let fname = cam_filename(&slot, prof);
        self.save_value(&format!("cam:{key}"), &fname, &clean, async_save);
        Some(clean)
    }

    pub fn get_gear(&self, prof_raw: Option<&str>) -> Value {
        let prof = sanitize_profile(prof_raw);
        let m = self.gears.read().unwrap();
        m.get(prof).map(|c| c.val.clone()).unwrap_or_else(default_gear_config)
    }

    pub fn get_gear_json(&self, prof_raw: Option<&str>) -> Arc<str> {
        let prof = sanitize_profile(prof_raw);
        let m = self.gears.read().unwrap();
        m.get(prof)
            .map(|c| Arc::clone(&c.json))
            .unwrap_or_else(|| CachedVal::new(default_gear_config()).json)
    }

    pub fn get_gear_safe_json(&self, prof_raw: Option<&str>) -> Arc<str> {
        let prof = sanitize_profile(prof_raw);
        let m = self.gears.read().unwrap();
        m.get(prof)
            .map(|c| Arc::clone(&c.safe_json))
            .unwrap_or_else(|| CachedVal::new(default_gear_config()).safe_json)
    }

    pub fn update_gear(&self, prof_raw: Option<&str>, raw: &Value, async_save: bool) -> Option<Value> {
        let prof = sanitize_profile(prof_raw);
        let next = {
            let mut m = self.gears.write().unwrap();
            let cur = m.get(prof).map(|c| c.val.clone()).unwrap_or_else(default_gear_config);
            let clean = sanitize_gear_config(raw, &cur)?;
            m.insert(prof.to_string(), CachedVal::new(clean.clone()));
            clean
        };
        let fname = if prof == "companion" {
            "gear-config-companion.json"
        } else {
            "gear-config.json"
        };
        self.save_value(&format!("gear:{prof}"), fname, &next, async_save);
        Some(next)
    }

    pub fn get_stage(&self) -> Value {
        self.stage.read().unwrap().val.clone()
    }

    pub fn get_stage_json(&self) -> Arc<str> {
        Arc::clone(&self.stage.read().unwrap().json)
    }

    pub fn get_stage_safe_json(&self) -> Arc<str> {
        Arc::clone(&self.stage.read().unwrap().safe_json)
    }

    pub fn update_stage(&self, raw: &Value, async_save: bool) -> Option<Value> {
        let next = {
            let mut g = self.stage.write().unwrap();
            let clean = sanitize_stage_config(raw, &g.val)?;
            *g = CachedVal::new(clean.clone());
            clean
        };
        self.save_value("stage", "stage-config.json", &next, async_save);
        Some(next)
    }

    pub fn get_presets(&self) -> Value {
        self.presets.read().unwrap().val.clone()
    }

    pub fn get_presets_safe_json(&self) -> Arc<str> {
        Arc::clone(&self.presets.read().unwrap().safe_json)
    }

    pub fn set_presets(&self, next: Value) {
        *self.presets.write().unwrap() = CachedVal::new(next.clone());
        self.save_value("presets", "stage-presets.json", &next, false);
    }
}

fn cam_filename(slot: &str, prof: &str) -> String {
    let base = if slot == "main" {
        "cam-config".to_string()
    } else {
        format!("cam-config-{slot}")
    };
    if prof == "companion" {
        format!("{base}-companion.json")
    } else {
        format!("{base}.json")
    }
}
