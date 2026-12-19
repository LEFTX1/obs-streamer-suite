use ring::digest;
use serde_json::{json, Value};
use std::env;
use std::fs;
use std::io::{Cursor, Read};
use std::path::{Path, PathBuf};
use std::time::Duration;

// Official Off-World-Live/obs-spout2-plugin releases (MIT/GPL open-source OBS plugin)
const SPOUT_V33_TAG: &str = "1.15.0";
const SPOUT_V33_URL: &str =
    "https://github.com/Off-World-Live/obs-spout2-plugin/releases/download/1.15.0/win-spout-1.15.0-windows-x64.zip";
const SPOUT_V33_SHA256: &str =
    "aa823baab9e03ae89a3e4ddc730e3c1915c9d93a31779d3aa342517c21ca4afc";

const SPOUT_V32_TAG: &str = "1.13.0";
const SPOUT_V32_URL: &str =
    "https://github.com/Off-World-Live/obs-spout2-plugin/releases/download/1.13.0/win-spout-1.13.0-windows-x64.zip";
const SPOUT_V32_SHA256: &str =
    "6da5cde43e80c79d512dcccfebf39864fe006570615a9fbef951750e5afaa4bd";

const MIRROR_PREFIXES: &[&str] = &[
    "https://gh-proxy.com/",
    "https://ghfast.top/",
    "",
];

#[derive(Clone, Debug)]
pub struct ObsInstallInfo {
    pub obs_exe: Option<PathBuf>,
    pub obs_root: Option<PathBuf>,
    pub obs_version: String,
    pub obs_major: u32,
    pub obs_running: bool,
    pub plugin_installed: bool,
    pub plugin_dll_path: Option<PathBuf>,
    pub recommended_plugin_version: &'static str,
}

fn program_data_plugins_dir() -> PathBuf {
    let pd = env::var("ProgramData").unwrap_or_else(|_| r"C:\ProgramData".into());
    PathBuf::from(pd).join("obs-studio").join("plugins")
}

#[cfg(windows)]
fn detect_running_obs_exe() -> Option<PathBuf> {
    use std::ffi::c_void;
    use std::mem::{size_of, zeroed};

    const TH32CS_SNAPPROCESS: u32 = 0x0000_0002;
    const PROCESS_QUERY_LIMITED_INFORMATION: u32 = 0x1000;

    #[repr(C)]
    struct PROCESSENTRY32W {
        dw_size: u32,
        cnt_usage: u32,
        th32_process_id: u32,
        th32_default_heap_id: usize,
        th32_module_id: u32,
        cnt_threads: u32,
        th32_parent_process_id: u32,
        pc_pri_class_base: i32,
        dw_flags: u32,
        sz_exe_file: [u16; 260],
    }

    #[link(name = "kernel32")]
    extern "system" {
        fn CreateToolhelp32Snapshot(flags: u32, pid: u32) -> isize;
        fn Process32FirstW(snap: isize, pe: *mut PROCESSENTRY32W) -> i32;
        fn Process32NextW(snap: isize, pe: *mut PROCESSENTRY32W) -> i32;
        fn OpenProcess(access: u32, inherit: i32, pid: u32) -> isize;
        fn QueryFullProcessImageNameW(
            proc_h: isize,
            flags: u32,
            exe_name: *mut u16,
            size: *mut u32,
        ) -> i32;
        fn CloseHandle(h: isize) -> i32;
    }

    unsafe {
        let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if snap == 0 || snap == -1 {
            return None;
        }
        let mut pe: PROCESSENTRY32W = zeroed();
        pe.dw_size = size_of::<PROCESSENTRY32W>() as u32;
        let mut found: Option<PathBuf> = None;
        if Process32FirstW(snap, &mut pe) != 0 {
            loop {
                let len = pe.sz_exe_file.iter().position(|&c| c == 0).unwrap_or(260);
                let name = String::from_utf16_lossy(&pe.sz_exe_file[..len]);
                if name.eq_ignore_ascii_case("obs64.exe") || name.eq_ignore_ascii_case("obs32.exe") {
                    let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pe.th32_process_id);
                    if h != 0 {
                        let mut buf = [0u16; 1024];
                        let mut sz = buf.len() as u32;
                        if QueryFullProcessImageNameW(h, 0, buf.as_mut_ptr(), &mut sz) != 0 && sz > 0 {
                            found = Some(PathBuf::from(String::from_utf16_lossy(&buf[..sz as usize])));
                        }
                        CloseHandle(h);
                    }
                    if found.is_some() {
                        break;
                    }
                }
                if Process32NextW(snap, &mut pe) == 0 {
                    break;
                }
            }
        }
        CloseHandle(snap);
        let _ = size_of::<c_void>();
        found
    }
}

#[cfg(not(windows))]
fn detect_running_obs_exe() -> Option<PathBuf> {
    None
}

#[cfg(windows)]
fn read_pe_file_version(path: &Path) -> Option<(u32, u32, u32, String)> {
    use std::ffi::c_void;
    use std::ptr::null_mut;

    #[repr(C)]
    struct VS_FIXEDFILEINFO {
        dw_signature: u32,
        dw_struc_version: u32,
        dw_file_version_ms: u32,
        dw_file_version_ls: u32,
        dw_product_version_ms: u32,
        dw_product_version_ls: u32,
        dw_file_flags_mask: u32,
        dw_file_flags: u32,
        dw_file_os: u32,
        dw_file_type: u32,
        dw_file_subtype: u32,
        dw_file_date_ms: u32,
        dw_file_date_ls: u32,
    }

    #[link(name = "version")]
    extern "system" {
        fn GetFileVersionInfoSizeW(file: *const u16, handle: *mut u32) -> u32;
        fn GetFileVersionInfoW(file: *const u16, handle: u32, len: u32, data: *mut c_void) -> i32;
        fn VerQueryValueW(
            block: *const c_void,
            sub_block: *const u16,
            buffer: *mut *const c_void,
            len: *mut u32,
        ) -> i32;
    }

    let wide: Vec<u16> = path
        .to_string_lossy()
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    let mut handle: u32 = 0;
    let sz = unsafe { GetFileVersionInfoSizeW(wide.as_ptr(), &mut handle) };
    if sz == 0 {
        return None;
    }
    let mut data = vec![0u8; sz as usize];
    if unsafe { GetFileVersionInfoW(wide.as_ptr(), 0, sz, data.as_mut_ptr().cast()) } == 0 {
        return None;
    }
    let root_sub: [u16; 2] = [b'\\' as u16, 0];
    let mut ptr: *const c_void = null_mut();
    let mut len: u32 = 0;
    if unsafe { VerQueryValueW(data.as_ptr().cast(), root_sub.as_ptr(), &mut ptr, &mut len) } == 0
        || ptr.is_null()
        || (len as usize) < std::mem::size_of::<VS_FIXEDFILEINFO>()
    {
        return None;
    }
    let info = unsafe { &*(ptr.cast::<VS_FIXEDFILEINFO>()) };
    let (ms, ls) = if info.dw_file_version_ms != 0 {
        (info.dw_file_version_ms, info.dw_file_version_ls)
    } else {
        (info.dw_product_version_ms, info.dw_product_version_ls)
    };
    let maj = ms >> 16;
    let min = ms & 0xFFFF;
    let pat = ls >> 16;
    Some((maj, min, pat, format!("{maj}.{min}.{pat}")))
}

#[cfg(not(windows))]
fn read_pe_file_version(_path: &Path) -> Option<(u32, u32, u32, String)> {
    None
}

fn find_obs_exe_candidates() -> Vec<PathBuf> {
    let mut cands = Vec::new();
    for p in [
        r"C:\Program Files\obs-studio\bin\64bit\obs64.exe",
        r"D:\Program Files\obs-studio\bin\64bit\obs64.exe",
        r"C:\Program Files (x86)\Steam\steamapps\common\OBS Studio\bin\64bit\obs64.exe",
        r"D:\SteamLibrary\steamapps\common\OBS Studio\bin\64bit\obs64.exe",
        r"E:\SteamLibrary\steamapps\common\OBS Studio\bin\64bit\obs64.exe",
        r"F:\SteamLibrary\steamapps\common\OBS Studio\bin\64bit\obs64.exe",
    ] {
        cands.push(PathBuf::from(p));
    }
    if let Ok(local_app) = env::var("LOCALAPPDATA") {
        cands.push(PathBuf::from(local_app).join(r"Programs\obs-studio\bin\64bit\obs64.exe"));
    }
    cands
}

fn find_installed_win_spout_dll(obs_root: Option<&Path>) -> Option<PathBuf> {
    let pd = program_data_plugins_dir();
    let mut checks = vec![
        pd.join("win-spout").join("win-spout.dll"),
        pd.join("win-spout").join("bin").join("64bit").join("win-spout.dll"),
    ];
    if let Ok(appdata) = env::var("APPDATA") {
        let ap = PathBuf::from(appdata).join("obs-studio").join("plugins").join("win-spout");
        checks.push(ap.join("win-spout.dll"));
        checks.push(ap.join("bin").join("64bit").join("win-spout.dll"));
    }
    if let Some(root) = obs_root {
        checks.push(root.join("plugins").join("win-spout").join("win-spout.dll"));
        checks.push(root.join("obs-plugins").join("64bit").join("win-spout.dll"));
    }
    checks.into_iter().find(|p| p.is_file())
}

pub fn detect_obs_spout_status() -> ObsInstallInfo {
    let running_exe = detect_running_obs_exe();
    let obs_running = running_exe.is_some();
    let obs_exe = running_exe.or_else(|| find_obs_exe_candidates().into_iter().find(|p| p.is_file()));
    let obs_root = obs_exe.as_ref().and_then(|exe| {
        // <OBS_ROOT>\bin\64bit\obs64.exe -> parent^3
        exe.parent()?.parent()?.parent().map(|p| p.to_path_buf())
    });
    let (obs_major, obs_version) = obs_exe
        .as_deref()
        .and_then(read_pe_file_version)
        .map(|(maj, _, _, s)| (maj, s))
        .unwrap_or((0, String::new()));

    let plugin_dll_path = find_installed_win_spout_dll(obs_root.as_deref());
    let plugin_installed = plugin_dll_path.is_some();
    let recommended_plugin_version = if obs_major > 0 && obs_major < 33 {
        SPOUT_V32_TAG
    } else {
        SPOUT_V33_TAG
    };

    ObsInstallInfo {
        obs_exe,
        obs_root,
        obs_version,
        obs_major,
        obs_running,
        plugin_installed,
        plugin_dll_path,
        recommended_plugin_version,
    }
}

pub fn status_to_json(info: &ObsInstallInfo) -> Value {
    json!({
        "ok": true,
        "installed": info.plugin_installed,
        "pluginDll": info.plugin_dll_path.as_ref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default(),
        "obsDetected": info.obs_exe.is_some(),
        "obsExe": info.obs_exe.as_ref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default(),
        "obsRoot": info.obs_root.as_ref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default(),
        "obsVersion": info.obs_version,
        "obsMajor": info.obs_major,
        "obsRunning": info.obs_running,
        "recommendedVersion": info.recommended_plugin_version,
        "installDir": program_data_plugins_dir().join("win-spout").to_string_lossy().into_owned()
    })
}

fn sha256_hex(bytes: &[u8]) -> String {
    let d = digest::digest(&digest::SHA256, bytes);
    let mut s = String::with_capacity(64);
    for b in d.as_ref() {
        use std::fmt::Write;
        let _ = write!(s, "{b:02x}");
    }
    s
}

fn download_with_mirrors(base_url: &str, expected_sha256: &str) -> Result<(Vec<u8>, String), String> {
    let agent = ureq::AgentBuilder::new()
        .timeout_connect(Duration::from_secs(4))
        .timeout_read(Duration::from_secs(15))
        .build();
    let mut last_err = String::new();
    for prefix in MIRROR_PREFIXES {
        let url = if prefix.is_empty() {
            base_url.to_string()
        } else {
            format!("{prefix}{base_url}")
        };
        let resp = agent
            .get(&url)
            .set("User-Agent", "obs-streamer-suite/2.1")
            .call();
        match resp {
            Ok(r) => {
                let mut data = Vec::with_capacity(1_150_000);
                if let Err(e) = r.into_reader().take(20 * 1024 * 1024).read_to_end(&mut data) {
                    last_err = format!("{url}: read error: {e}");
                    continue;
                }
                if data.len() < 4 || &data[..2] != b"PK" {
                    last_err = format!("{url}: invalid zip magic");
                    continue;
                }
                let actual = sha256_hex(&data);
                if actual != expected_sha256 {
                    last_err = format!("{url}: sha256 mismatch (got {actual})");
                    continue;
                }
                return Ok((data, url));
            }
            Err(e) => {
                last_err = format!("{url}: {e}");
            }
        }
    }
    Err(format!("所有下载镜像均失败: {last_err}"))
}

pub fn install_obs_spout_plugin(force: bool) -> Value {
    let before = detect_obs_spout_status();
    if before.plugin_installed && !force {
        let mut st = status_to_json(&before);
        if let Some(o) = st.as_object_mut() {
            o.insert("alreadyInstalled".into(), json!(true));
            o.insert("restartObsRequired".into(), json!(false));
            o.insert("message".into(), json!("OBS Spout2 插件已安装就绪"));
        }
        return st;
    }

    let (tag, url, expected_sha) = if before.obs_major > 0 && before.obs_major < 33 {
        (SPOUT_V32_TAG, SPOUT_V32_URL, SPOUT_V32_SHA256)
    } else {
        (SPOUT_V33_TAG, SPOUT_V33_URL, SPOUT_V33_SHA256)
    };

    let (zip_bytes, mirror_used) = match download_with_mirrors(url, expected_sha) {
        Ok(res) => res,
        Err(e) => {
            return json!({
                "ok": false,
                "error": e,
                "status": status_to_json(&before)
            });
        }
    };

    let target_root = program_data_plugins_dir();
    if let Err(e) = fs::create_dir_all(&target_root) {
        return json!({
            "ok": false,
            "error": format!("无法创建插件目录 {}: {e}", target_root.display()),
            "status": status_to_json(&before)
        });
    }

    let mut archive = match zip::ZipArchive::new(Cursor::new(zip_bytes)) {
        Ok(a) => a,
        Err(e) => {
            return json!({
                "ok": false,
                "error": format!("ZIP 解压失败: {e}"),
                "status": status_to_json(&before)
            });
        }
    };

    let mut extracted_files: Vec<String> = Vec::new();
    for i in 0..archive.len() {
        let Ok(mut entry) = archive.by_index(i) else { continue };
        let name = entry.name().replace('\\', "/");
        if name.contains("..") || !name.starts_with("win-spout/") {
            continue;
        }
        // Skip 2.9 MB debug PDB symbols to keep installation clean & fast
        if name.to_ascii_lowercase().ends_with(".pdb") {
            continue;
        }
        let rel = Path::new(&name);
        let dst = target_root.join(rel);
        if entry.is_dir() {
            let _ = fs::create_dir_all(&dst);
            continue;
        }
        if let Some(par) = dst.parent() {
            let _ = fs::create_dir_all(par);
        }
        let mut buf = Vec::with_capacity(entry.size() as usize);
        if entry.read_to_end(&mut buf).is_err() {
            continue;
        }
        if let Err(e) = fs::write(&dst, &buf) {
            return json!({
                "ok": false,
                "error": format!("写入 {} 失败（若 OBS 正在加载旧版请先关闭 OBS 后重试）: {e}", dst.display()),
                "status": status_to_json(&before)
            });
        }
        extracted_files.push(name);
    }

    // Remove legacy bin/64bit subfolder if upgrading to OBS 33 layout
    if tag == SPOUT_V33_TAG {
        let legacy_bin = target_root.join("win-spout").join("bin");
        if legacy_bin.is_dir() {
            let _ = fs::remove_dir_all(&legacy_bin);
        }
    }

    let after = detect_obs_spout_status();
    let restart_req = after.obs_running;
    let msg = if restart_req {
        format!("已自动安装 obs-spout2-plugin v{tag}（SHA-256 校验通过），重启一次 OBS 即可在来源列表看到 Spout2 Capture")
    } else {
        format!("已自动安装 obs-spout2-plugin v{tag}（SHA-256 校验通过），打开 OBS 即可直接使用")
    };
    let mut out = status_to_json(&after);
    if let Some(o) = out.as_object_mut() {
        o.insert("installedVersion".into(), json!(tag));
        o.insert("sha256".into(), json!(expected_sha));
        o.insert("mirrorUsed".into(), json!(mirror_used));
        o.insert("extractedFiles".into(), json!(extracted_files));
        o.insert("restartObsRequired".into(), json!(restart_req));
        o.insert("message".into(), json!(msg));
    }
    out
}
