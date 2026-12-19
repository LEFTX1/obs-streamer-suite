use crate::configs::now_ms;
use crate::ws::HubBroker;
use serde_json::{json, Value};
use std::env;
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicU16, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

#[cfg(windows)]
use std::os::windows::process::CommandExt;

#[cfg(windows)]
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

struct OverlayInner {
    child: Option<Child>,
    module: String,
    slot: String,
    spout: bool,
    headless: bool,
    spout_name: String,
    started_at: i64,
    last_error: String,
    bin_present_cache: Option<(Instant, bool)>,
}

pub struct NativeOverlayManager {
    binary_path: PathBuf,
    server_port: Arc<AtomicU16>,
    broker: Arc<HubBroker>,
    inner: Mutex<OverlayInner>,
}

pub struct OverlayStartOpts {
    pub module: String,
    pub slot: String,
    pub width: i64,
    pub height: i64,
    pub edit: bool,
    pub spout: bool,
    pub headless: bool,
    pub spout_name: String,
}

impl NativeOverlayManager {
    pub fn new(
        binary_path: PathBuf,
        server_port: Arc<AtomicU16>,
        broker: Arc<HubBroker>,
    ) -> Arc<Self> {
        Arc::new(Self {
            binary_path,
            server_port,
            broker,
            inner: Mutex::new(OverlayInner {
                child: None,
                module: "composite".into(),
                slot: "main".into(),
                spout: false,
                headless: false,
                spout_name: "OBS-Streamer-Suite".into(),
                started_at: 0,
                last_error: String::new(),
                bin_present_cache: None,
            }),
        })
    }

    fn is_disabled() -> bool {
        env::var("DISABLE_NATIVE_OVERLAY").ok().as_deref() == Some("1")
    }

    fn cached_bin_present(&self, g: &mut OverlayInner) -> bool {
        let now = Instant::now();
        if let Some((ts, val)) = g.bin_present_cache {
            if now.duration_since(ts) < Duration::from_secs(3) {
                return val;
            }
        }
        let val = self.binary_path.is_file();
        g.bin_present_cache = Some((now, val));
        val
    }

    fn status_locked(&self, g: &mut OverlayInner) -> Value {
        let mut running = false;
        let mut pid = 0u32;
        if let Some(ch) = g.child.as_mut() {
            match ch.try_wait() {
                Ok(None) => {
                    running = true;
                    pid = ch.id();
                }
                _ => {
                    g.child = None;
                }
            }
        }
        let bin_present = self.cached_bin_present(g);
        json!({
            "binaryPresent": bin_present,
            "running": running,
            "pid": pid,
            "module": g.module,
            "slot": g.slot,
            "spout": g.spout,
            "headless": g.headless,
            "spoutName": g.spout_name,
            "startedAt": if running { g.started_at } else { 0 },
            "lastError": g.last_error,
            "enabled": !Self::is_disabled()
        })
    }

    pub fn get_status(&self) -> Value {
        let mut g = self.inner.lock().unwrap();
        self.status_locked(&mut g)
    }

    fn broadcast_status(&self, st: &Value) {
        let msg = serde_json::to_string(&json!({
            "type": "native_overlay_status",
            "status": st
        }))
        .unwrap_or_default();
        self.broker.broadcast_role(None, &msg, None, None);
    }

    pub fn stop(&self) -> Value {
        let st = {
            let mut g = self.inner.lock().unwrap();
            if let Some(mut ch) = g.child.take() {
                let _ = ch.kill();
                let _ = ch.wait();
            }
            self.status_locked(&mut g)
        };
        self.broadcast_status(&st);
        st
    }

    pub fn start(&self, opts: OverlayStartOpts) -> Value {
        let st = {
            let mut g = self.inner.lock().unwrap();
            if Self::is_disabled() {
                g.last_error = "disabled by DISABLE_NATIVE_OVERLAY=1".into();
                return self.status_locked(&mut g);
            }
            #[cfg(not(windows))]
            {
                g.last_error = "native D3D11 overlay only runs on Windows".into();
                return self.status_locked(&mut g);
            }
            if !self.binary_path.is_file() {
                g.last_error = "suite-overlay.exe not built yet".into();
                return self.status_locked(&mut g);
            }

            let req_mod = match opts.module.as_str() {
                "composite" | "input" | "pulse" | "cam" | "gear" => opts.module.clone(),
                _ => "composite".into(),
            };
            let req_slot: String = if opts.slot == "hand" { "hand".into() } else { "main".into() };
            let width = opts.width.clamp(320, 3840);
            let height = opts.height.clamp(240, 2160);
            let spout_name = if opts.spout_name.trim().is_empty() {
                if req_mod == "composite" {
                    "OBS-Streamer-Suite".to_string()
                } else if req_mod == "cam" && req_slot == "hand" {
                    "OBS-Streamer-Suite-CamHand".to_string()
                } else {
                    format!("OBS-Streamer-Suite-{req_mod}")
                }
            } else {
                opts.spout_name.trim().chars().take(64).collect()
            };

            let already_running = g
                .child
                .as_mut()
                .and_then(|c| c.try_wait().ok())
                .is_some_and(|st| st.is_none());
            if already_running {
                if g.module == req_mod
                    && g.slot == req_slot
                    && g.spout == opts.spout
                    && g.headless == opts.headless
                    && g.spout_name == spout_name
                {
                    return self.status_locked(&mut g);
                }
                if let Some(mut old) = g.child.take() {
                    let _ = old.kill();
                    let _ = old.wait();
                }
            }

            g.module = req_mod.clone();
            g.slot = req_slot.clone();
            g.spout = opts.spout;
            g.headless = opts.headless;
            g.spout_name = spout_name.clone();
            g.last_error.clear();

            let port = self.server_port.load(Ordering::Relaxed);
            let mut cmd = Command::new(&self.binary_path);
            cmd.arg("--module")
                .arg(&req_mod)
                .arg("--slot")
                .arg(&req_slot)
                .arg("--port")
                .arg(port.to_string())
                .arg("--width")
                .arg(width.to_string())
                .arg("--height")
                .arg(height.to_string())
                .stdin(Stdio::null())
                .stdout(Stdio::null())
                .stderr(Stdio::null());
            if opts.edit {
                cmd.arg("--edit");
            }
            if opts.spout {
                cmd.arg("--spout").arg("--spout-name").arg(&spout_name);
            }
            if opts.headless {
                cmd.arg("--headless");
            }
            #[cfg(windows)]
            {
                cmd.creation_flags(CREATE_NO_WINDOW);
            }
            match cmd.spawn() {
                Ok(child) => {
                    g.child = Some(child);
                    g.started_at = now_ms();
                }
                Err(e) => {
                    g.last_error = e.to_string();
                }
            }
            self.status_locked(&mut g)
        };
        self.broadcast_status(&st);
        st
    }
}
