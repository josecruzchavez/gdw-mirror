#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use serde_json::{json, Value};
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::Mutex;
use std::thread;
use std::time::Duration;
use tauri::menu::{Menu, MenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Emitter, Manager, PhysicalPosition, State, WebviewWindow};

const MENU_WIDTH: f64 = 420.0;
const MENU_MIN_HEIGHT: f64 = 180.0;
const MENU_MAX_HEIGHT: f64 = 900.0;
const MENU_EDGE_MARGIN: f64 = 12.0;

#[cfg(target_os = "windows")]
fn hide_console(command: &mut Command) {
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x08000000;
    command.creation_flags(CREATE_NO_WINDOW);
}

#[cfg(not(target_os = "windows"))]
fn hide_console(_command: &mut Command) {}

struct AppState {
    host_name: String,
    displays: Vec<Value>,
    display_id: Option<i64>,
    sources: Vec<Value>,
    fps: i64,
    scale_mode: String,
    audio: bool,
    uyvy: bool,
    exclude_menu_bar: bool,
    hide_cursor: bool,
    show_clicks: bool,
    window_shadows: bool,
    sharing: bool,
    starting: bool,
    status: String,
    error: Option<String>,
    viewing: Option<String>,
    discover_child: Option<Child>,
    discover_pid: Option<u32>,
    send_child: Option<Child>,
    send_pid: Option<u32>,
    restart_token: u64,
    view_child: Option<Child>,
    view_pid: Option<u32>,
    available_update: Option<Value>,
    update_check_result: Option<Value>,
    updates_checking: bool,
    updates_last_check: Option<u64>,
    updates_in_progress: bool,
}

impl AppState {
    fn new() -> Self {
        let host = hostname::get()
            .ok()
            .and_then(|name| name.into_string().ok())
            .unwrap_or_else(|| "Mac".to_string())
            .replace(".local", "");
        let sender_options = load_sender_options();
        Self {
            host_name: host,
            displays: Vec::new(),
            display_id: None,
            sources: Vec::new(),
            fps: 60,
            scale_mode: "native".to_string(),
            audio: sender_options.audio,
            uyvy: sender_options.uyvy,
            exclude_menu_bar: sender_options.exclude_menu_bar,
            hide_cursor: sender_options.hide_cursor,
            show_clicks: sender_options.show_clicks,
            window_shadows: sender_options.window_shadows,
            sharing: false,
            starting: false,
            status: "Listo".to_string(),
            error: None,
            viewing: None,
            discover_child: None,
            discover_pid: None,
            send_child: None,
            send_pid: None,
            restart_token: 0,
            view_child: None,
            view_pid: None,
            available_update: load_cached_update(),
            update_check_result: None,
            updates_checking: false,
            updates_last_check: load_cached_last_check(),
            updates_in_progress: false,
        }
    }
}

mod hostname {
    pub fn get() -> std::io::Result<std::ffi::OsString> {
        #[cfg(target_os = "macos")]
        {
            if let Ok(name) = std::env::var("HOSTNAME") {
                if !name.is_empty() { return Ok(name.into()); }
            }
            if let Ok(output) = std::process::Command::new("/bin/hostname").output() {
                if output.status.success() {
                    return Ok(String::from_utf8_lossy(&output.stdout).trim().to_string().into());
                }
            }
        }
        std::env::var("COMPUTERNAME").map(Into::into).map_err(|e| std::io::Error::new(std::io::ErrorKind::Other, e))
    }
}

fn add_dir() -> PathBuf {
    #[cfg(target_os = "macos")]
    {
        let home = std::env::var("HOME").unwrap_or_else(|_| ".".to_string());
        PathBuf::from(home).join("Library/Application Support/GDW Mirror")
    }
    #[cfg(target_os = "windows")]
    {
        let appdata = std::env::var("APPDATA").unwrap_or_else(|_| ".".to_string());
        PathBuf::from(appdata).join("GDW Mirror")
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        PathBuf::from(".gdw-mirror")
    }
}

fn diagnostics_dir() -> PathBuf { add_dir().join("diagnostics") }

#[derive(Clone, Copy)]
struct SenderOptions {
    audio: bool,
    uyvy: bool,
    exclude_menu_bar: bool,
    hide_cursor: bool,
    show_clicks: bool,
    window_shadows: bool,
}

impl Default for SenderOptions {
    fn default() -> Self {
        Self {
            audio: false,
            uyvy: false,
            exclude_menu_bar: false,
            hide_cursor: false,
            show_clicks: false,
            window_shadows: false,
        }
    }
}

fn sender_options_path() -> PathBuf { add_dir().join("sender-options.json") }

fn load_sender_options() -> SenderOptions {
    let mut options = SenderOptions::default();
    let Ok(data) = fs::read_to_string(sender_options_path()) else { return options; };
    let Ok(value) = serde_json::from_str::<Value>(&data) else { return options; };
    if let Some(v) = value.get("audio").and_then(|v| v.as_bool()) { options.audio = v; }
    if let Some(v) = value.get("uyvy").and_then(|v| v.as_bool()) { options.uyvy = v; }
    if let Some(v) = value.get("excludeMenuBar").and_then(|v| v.as_bool()) { options.exclude_menu_bar = v; }
    if let Some(v) = value.get("hideCursor").and_then(|v| v.as_bool()) { options.hide_cursor = v; }
    if let Some(v) = value.get("showClicks").and_then(|v| v.as_bool()) { options.show_clicks = v; }
    if let Some(v) = value.get("windowShadows").and_then(|v| v.as_bool()) { options.window_shadows = v; }
    options
}

fn save_sender_options(st: &AppState) {
    let _ = fs::create_dir_all(add_dir());
    let value = json!({
        "audio": st.audio,
        "uyvy": st.uyvy,
        "excludeMenuBar": st.exclude_menu_bar,
        "hideCursor": st.hide_cursor,
        "showClicks": st.show_clicks,
        "windowShadows": st.window_shadows,
    });
    if let Ok(text) = serde_json::to_string_pretty(&value) {
        let _ = fs::write(sender_options_path(), text);
    }
}

#[cfg(any(target_os = "macos", target_os = "windows"))]
fn record_viewer_open() -> Result<bool, String> {
    let dir = add_dir();
    fs::create_dir_all(&dir).map_err(|error| format!("No se pudo crear el directorio de datos: {}", error))?;
    let path = dir.join("viewer-count.txt");
    let current = match fs::read_to_string(&path) {
        Ok(value) => value.trim().parse::<u64>()
            .map_err(|error| format!("El contador de previsualizaciones no es válido: {}", error))?,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => 0,
        Err(error) => return Err(format!("No se pudo leer el contador de previsualizaciones: {}", error)),
    };
    let next = current % 4 + 1;
    fs::write(&path, (next % 4).to_string())
        .map_err(|error| format!("No se pudo guardar el contador de previsualizaciones: {}", error))?;
    Ok(next == 4)
}

fn diag_write(source: &str, event: &str, details: Value) {
    let dir = diagnostics_dir();
    let _ = fs::create_dir_all(&dir);
    let path = dir.join(format!("diagnostics-{}.jsonl", source));
    let mut obj = json!({
        "timestamp": chrono_like_now(),
        "processId": std::process::id(),
        "source": source,
        "event": event,
    });
    if let (Some(map), Some(detail_map)) = (obj.as_object_mut(), details.as_object()) {
        for (k, v) in detail_map { map.insert(k.clone(), v.clone()); }
    }
    if let Ok(line) = serde_json::to_string(&obj) {
        if let Ok(mut file) = fs::OpenOptions::new().create(true).append(true).open(&path) {
            let _ = writeln!(file, "{}", line);
        }
    }
}

fn chrono_like_now() -> String {
    // ISO-8601 UTC approximate using SystemTime
    use std::time::{SystemTime, UNIX_EPOCH};
    let secs = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    format!("{}", secs)
}

fn helper_path(app: &AppHandle) -> Option<PathBuf> {
    #[cfg(target_os = "macos")]
    let (folder, exe) = ("macos", "gdw-ndi-helper");
    #[cfg(target_os = "windows")]
    let (folder, exe) = ("windows", "gdw-ndi-helper.exe");
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    let (folder, exe) = ("macos", "gdw-ndi-helper");

    let mut candidates: Vec<PathBuf> = Vec::new();
    if let Ok(resource_dir) = app.path().resource_dir() {
        candidates.push(resource_dir.join("native").join(folder).join(exe));
        candidates.push(resource_dir.join("resources/native").join(folder).join(exe));
        candidates.push(resource_dir.join("_up_/native/bin").join(folder).join(exe));
    }
    if let Ok(cwd) = std::env::current_dir() {
        candidates.push(cwd.join("../native/bin").join(folder).join(exe));
        candidates.push(cwd.join("native/bin").join(folder).join(exe));
        candidates.push(cwd.join("../../native/bin").join(folder).join(exe));
    }
    if let Ok(exe_path) = std::env::current_exe() {
        if let Some(dir) = exe_path.parent() {
            candidates.push(dir.join("native").join(folder).join(exe));
            candidates.push(dir.join("../Resources/native").join(folder).join(exe));
        }
    }
    candidates.into_iter().find(|p| p.exists())
}

#[cfg(target_os = "macos")]
fn macos_viewer_helper_path(app: &AppHandle) -> Option<PathBuf> {
    let helper = helper_path(app)?;
    let named = helper.parent()?.join("GDW Mirror");
    if named.is_file() { Some(named) } else { Some(helper) }
}

fn installed_version() -> &'static str {
    env!("CARGO_PKG_VERSION")
}

fn numeric_version(value: &str) -> Option<Vec<i64>> {
    let trimmed = value.strip_prefix('v').unwrap_or(value);
    let parts: Vec<&str> = trimmed.split('.').collect();
    if parts.len() != 3 { return None; }
    let mut numbers = Vec::with_capacity(3);
    for part in parts {
        if part.is_empty() || !part.chars().all(|c| c.is_ascii_digit()) { return None; }
        numbers.push(part.parse::<i64>().ok()?);
    }
    Some(numbers)
}

fn is_newer_version(candidate: &str, installed: &str) -> bool {
    let (Some(candidate_parts), Some(installed_parts)) = (numeric_version(candidate), numeric_version(installed)) else {
        return false;
    };
    for (c, i) in candidate_parts.iter().zip(installed_parts.iter()) {
        if c != i { return c > i; }
    }
    false
}

fn is_trusted_release_url(url: &str) -> bool {
    url.starts_with("https://github.com/josecruzchavez/gdw-mirror/releases/")
}

fn unix_now() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

fn release_checker_path() -> PathBuf {
    add_dir().join("release-checker.json")
}

fn load_cached_last_check() -> Option<u64> {
    let data = fs::read_to_string(release_checker_path()).ok()?;
    let value: Value = serde_json::from_str(&data).ok()?;
    value.get("lastCheck").and_then(|v| v.as_u64())
}

fn load_cached_update() -> Option<Value> {
    let data = fs::read_to_string(release_checker_path()).ok()?;
    let value: Value = serde_json::from_str(&data).ok()?;
    let version = value.get("version").and_then(|v| v.as_str())?;
    let url = value.get("url").and_then(|v| v.as_str())?;
    if is_newer_version(version, installed_version()) && is_trusted_release_url(url) {
        Some(json!({"version": version, "url": url}))
    } else {
        None
    }
}

fn save_release_cache(last_check: u64, update: Option<Value>) {
    let _ = fs::create_dir_all(add_dir());
    let mut obj = json!({"lastCheck": last_check});
    if let Some(update) = update {
        if let Some(version) = update.get("version") { obj["version"] = version.clone(); }
        if let Some(url) = update.get("url") { obj["url"] = url.clone(); }
    }
    if let Ok(text) = serde_json::to_string_pretty(&obj) {
        let _ = fs::write(release_checker_path(), text);
    }
}

fn fetch_latest_release() -> Result<(String, String), String> {
    let mut command = Command::new("curl");
    hide_console(&mut command);
    let output = command
        .args([
            "-sS", "-L", "--max-time", "15",
            "-H", "Accept: application/vnd.github+json",
            "-H", "User-Agent: GDW Mirror",
            "-w", "\n%{http_code}",
            "https://api.github.com/repos/josecruzchavez/gdw-mirror/releases/latest",
        ])
        .output()
        .map_err(|_| "No se pudo conectar con GitHub. Revisa la conexión e inténtalo de nuevo.".to_string())?;
    if !output.status.success() {
        return Err("No se pudo conectar con GitHub. Revisa la conexión e inténtalo de nuevo.".to_string());
    }
    let stdout = String::from_utf8_lossy(&output.stdout).to_string();
    let Some(split_index) = stdout.rfind('\n') else {
        return Err("No se pudo conectar con GitHub. Revisa la conexión e inténtalo de nuevo.".to_string());
    };
    let body = &stdout[..split_index];
    let status_text = stdout[split_index + 1..].trim();
    let status_code = status_text.parse::<i64>().unwrap_or(0);
    if status_code != 200 {
        return Err(format!("GitHub respondió con el estado HTTP {}. Inténtalo de nuevo más tarde.", status_code));
    }
    let parsed: Value = serde_json::from_str(body)
        .map_err(|_| "GitHub devolvió información de versión no válida.".to_string())?;
    let tag = parsed.get("tag_name").and_then(|v| v.as_str())
        .ok_or_else(|| "GitHub devolvió información de versión no válida.".to_string())?;
    let html_url = parsed.get("html_url").and_then(|v| v.as_str())
        .ok_or_else(|| "GitHub devolvió información de versión no válida.".to_string())?;
    if !is_trusted_release_url(html_url) {
        return Err("GitHub devolvió información de versión no válida.".to_string());
    }
    Ok((tag.to_string(), html_url.to_string()))
}

fn check_for_updates(app: AppHandle, force: bool, interactive: bool) {
    let state = app.state::<Mutex<AppState>>();
    let should_start = {
        let mut st = state.lock().unwrap();
        if st.updates_in_progress { return; }
        let now = unix_now();
        if !force {
            if let Some(last) = st.updates_last_check {
                if now.saturating_sub(last) < 72 * 60 * 60 {
                    emit_state(&app, &st);
                    return;
                }
            }
        }
        st.updates_in_progress = true;
        st.updates_checking = true;
        st.updates_last_check = Some(now);
        if interactive {
            st.update_check_result = Some(json!({"status": "checking", "message": "Buscando actualizaciones…"}));
        }
        save_release_cache(now, st.available_update.clone());
        emit_state(&app, &st);
        true
    };
    drop(state);
    if !should_start { return; }
    thread::spawn(move || {
        let result = fetch_latest_release();
        let state = app.state::<Mutex<AppState>>();
        let mut st = state.lock().unwrap();
        st.updates_in_progress = false;
        st.updates_checking = false;
        match result {
            Ok((tag, url)) => {
                let update = if is_newer_version(&tag, installed_version()) {
                    Some(json!({"version": tag, "url": url}))
                } else {
                    None
                };
                st.available_update = update.clone();
                save_release_cache(st.updates_last_check.unwrap_or_else(unix_now), update.clone());
                if interactive {
                    st.update_check_result = Some(if let Some(update) = update {
                        json!({
                            "status": "available",
                            "message": format!("GDW Mirror {} está disponible.", update.get("version").and_then(|v| v.as_str()).unwrap_or("")),
                            "version": update.get("version"),
                            "url": update.get("url"),
                        })
                    } else {
                        json!({"status": "uptodate", "message": "Estás al día."})
                    });
                }
                diag_write("release", "check-ok", json!({"tag": tag, "update": st.available_update.is_some()}));
            }
            Err(message) => {
                if interactive {
                    st.update_check_result = Some(json!({"status": "error", "message": message}));
                }
                diag_write("release", "check-failed", json!({"error": message}));
            }
        }
        emit_state(&app, &st);
    });
}

fn state_payload(state: &AppState) -> Value {
    let current = state.display_id.and_then(|id| {
        state.displays.iter().find(|d| d.get("id").and_then(|v| v.as_i64()) == Some(id)).cloned()
    });
    let display_label = current
        .and_then(|d| {
            Some(format!("{} · {}×{}", d.get("name")?.as_str()?, d.get("width")?.as_i64()?, d.get("height")?.as_i64()?))
        })
        .unwrap_or_else(|| "—".to_string());
    let scales = vec![
        json!({"key":"native","label":"Nativa · resolución completa"}),
        json!({"key":"logical","label":"Renderizada 1x · resolución lógica"}),
        json!({"key":"half","label":"Escalada a la mitad"}),
        json!({"key":"hd","label":"Escalada a 1080p"}),
    ];
    let scale_label = scales
        .iter()
        .find(|s| s.get("key").and_then(|v| v.as_str()) == Some(state.scale_mode.as_str()))
        .and_then(|s| s.get("label"))
        .cloned()
        .unwrap_or(json!("Nativa · resolución completa"));
    let status_text = if state.sharing {
        "Compartiendo"
    } else if state.starting {
        "Iniciando captura…"
    } else if state.viewing.is_some() {
        "Viendo transmisión"
    } else {
        "Sin compartir"
    };
    json!({
        "hostName": state.host_name,
        "sharing": state.sharing,
        "starting": state.starting,
        "status": state.status,
        "statusText": status_text,
        "error": state.error,
        "displays": state.displays,
        "displayId": state.display_id,
        "displayLabel": display_label,
        "fps": state.fps,
        "fpsOptions": [30, 60, 90],
        "scaleMode": state.scale_mode,
        "scaleLabel": scale_label,
        "scales": scales,
        "audio": state.audio,
        "uyvy": state.uyvy,
        "excludeMenuBar": state.exclude_menu_bar,
        "hideCursor": state.hide_cursor,
        "showClicks": state.show_clicks,
        "windowShadows": state.window_shadows,
        "sources": state.sources,
        "viewing": state.viewing,
        "version": installed_version(),
        "availableUpdate": state.available_update,
        "updateCheckResult": state.update_check_result,
        "updatesChecking": state.updates_checking,
        "platform": if cfg!(target_os = "macos") { "darwin" } else if cfg!(target_os = "windows") { "win32" } else { "linux" },
    })
}

fn emit_state(app: &AppHandle, state: &AppState) {
    let _ = app.emit("ndi-state", state_payload(state));
}

#[cfg(target_os = "macos")]
fn run_command(path: &str, args: &[&str]) -> String {
    Command::new(path)
        .args(args)
        .output()
        .map(|o| String::from_utf8_lossy(&o.stdout).to_string())
        .unwrap_or_default()
}

fn apply_ethernet_priority() {
    #[cfg(target_os = "macos")]
    {
        let ports = run_command("/usr/sbin/networksetup", &["-listallhardwareports"]);
        let mut devices: Vec<String> = Vec::new();
        for block in ports.split("\n\n") {
            let mut port = "";
            let mut device = "";
            for line in block.lines() {
                if let Some(v) = line.strip_prefix("Hardware Port:") { port = v.trim(); }
                if let Some(v) = line.strip_prefix("Device:") { device = v.trim(); }
            }
            if device.is_empty() { continue; }
            let lower = port.to_lowercase();
            if lower.contains("wi-fi") || lower.contains("thunderbolt") || lower.contains("bridge") || lower.contains("bluetooth") || lower.contains("wireguard") { continue; }
            if lower.contains("ethernet") || lower.contains("lan") { devices.push(device.to_string()); }
        }
        let mut addresses: Vec<Value> = Vec::new();
        for device in &devices {
            let address = run_command("/usr/sbin/ipconfig", &["getifaddr", device]).trim().to_string();
            if !address.is_empty() { addresses.push(json!(address)); }
        }
        let home = std::env::var("HOME").unwrap_or_else(|_| ".".to_string());
        let config_path = PathBuf::from(&home).join("ndi-config.v1.json");
        let state_path = add_dir().join("ndi-ethernet-priority.json");
        let mut state_val: Value = fs::read_to_string(&state_path).ok().and_then(|s| serde_json::from_str(&s).ok()).unwrap_or(json!({"applied": false}));
        if addresses.is_empty() {
            if state_val.get("applied").and_then(|v| v.as_bool()) == Some(true) {
                if let Some(prev) = state_val.get("previous").and_then(|v| v.as_str()) {
                    let _ = fs::write(&config_path, prev);
                } else {
                    let _ = fs::remove_file(&config_path);
                }
                let _ = fs::create_dir_all(add_dir());
                let _ = fs::write(&state_path, serde_json::to_string_pretty(&json!({"applied": false})).unwrap_or_default());
                diag_write("network", "ethernet-priority-restored", json!({}));
            }
            return;
        }
        let previous = if state_val.get("applied").and_then(|v| v.as_bool()) == Some(true) {
            state_val.get("previous").and_then(|v| v.as_str()).map(|s| s.to_string())
        } else {
            fs::read_to_string(&config_path).ok()
        };
        let mut config: Value = previous.as_deref().and_then(|s| serde_json::from_str(s).ok()).unwrap_or(json!({}));
        if !config.is_object() { config = json!({}); }
        if !config.get("ndi").map(|v| v.is_object()).unwrap_or(false) { config["ndi"] = json!({}); }
        if !config["ndi"].get("adapters").map(|v| v.is_object()).unwrap_or(false) { config["ndi"]["adapters"] = json!({}); }
        config["ndi"]["adapters"]["allowed"] = Value::Array(addresses.clone());
        if let Ok(text) = serde_json::to_string_pretty(&config) { let _ = fs::write(&config_path, text); }
        let _ = fs::create_dir_all(add_dir());
        let next = json!({"applied": true, "previous": previous});
        let _ = fs::write(&state_path, serde_json::to_string_pretty(&next).unwrap_or_default());
        diag_write("network", "ethernet-priority-applied", json!({"addresses": addresses}));
    }
}

fn refresh_displays(app: &AppHandle, state: &mut AppState) {
    let Some(path) = helper_path(app) else {
        state.error = Some("No se encontró el helper NDI.".to_string());
        return;
    };
    let mut command = Command::new(path);
    hide_console(&mut command);
    let output = command.arg("displays").output();
    if let Ok(output) = output {
        if let Ok(value) = serde_json::from_slice::<Value>(&output.stdout) {
            if let Some(list) = value.get("displays").and_then(|v| v.as_array()) {
                state.displays = list.clone();
                let exists = state.display_id
                    .map(|id| list.iter().any(|d| d.get("id").and_then(|v| v.as_i64()) == Some(id)))
                    .unwrap_or(false);
                if !exists {
                    state.display_id = list.first().and_then(|d| d.get("id").and_then(|v| v.as_i64()));
                }
            }
        }
    }
    diag_write("capture", "displays-refreshed", json!({"count": state.displays.len()}));
}

fn handle_helper_message(app: &AppHandle, kind: &'static str, msg: Value, state_mutex: &Mutex<AppState>) {
    let msg_type = msg.get("type").and_then(|v| v.as_str()).unwrap_or("");
    match kind {
        "discovery" => {
            if msg_type == "sources" {
                let sources = msg.get("sources").and_then(|v| v.as_array()).cloned().unwrap_or_default();
                let mut st = state_mutex.lock().unwrap();
                let host_upper = st.host_name.to_uppercase();
                let prefixes = [format!("{} (", host_upper), format!("{}.LOCAL (", host_upper)];
                st.sources = sources.into_iter().filter(|item| {
                    let name = item.get("name").and_then(|v| v.as_str()).unwrap_or("").to_uppercase();
                    !prefixes.iter().any(|p| name.starts_with(p))
                }).collect();
                emit_state(app, &st);
            } else if msg_type == "error" {
                let mut st = state_mutex.lock().unwrap();
                st.error = msg.get("error").and_then(|v| v.as_str()).map(|s| s.to_string());
                emit_state(app, &st);
            }
        }
        "sender" => {
            if msg_type == "started" {
                let mut st = state_mutex.lock().unwrap();
                st.starting = false;
                st.sharing = true;
                let width = msg.get("width").and_then(|v| v.as_i64()).unwrap_or(0);
                let height = msg.get("height").and_then(|v| v.as_i64()).unwrap_or(0);
                let fps = msg.get("fps").and_then(|v| v.as_i64()).unwrap_or(st.fps);
                st.status = format!("Compartiendo {}×{} @ {} fps", width, height, fps);
                let audio = msg.get("audio").and_then(|v| v.as_bool()).unwrap_or(false);
                diag_write("sender", "started", json!({"source": msg.get("source"), "width": width, "height": height, "fps": fps, "audio": audio}));
                emit_state(app, &st);
            } else if msg_type == "stats" {
                let mut st = state_mutex.lock().unwrap();
                let connections = msg.get("connections").and_then(|v| v.as_i64()).unwrap_or(0);
                let width = msg.get("width").and_then(|v| v.as_i64()).unwrap_or(0);
                let height = msg.get("height").and_then(|v| v.as_i64()).unwrap_or(0);
                let fps = msg.get("fps").and_then(|v| v.as_f64()).unwrap_or(0.0);
                st.status = format!("Compartiendo · {}×{} @ {:.0} fps · {} receptor(es)", width, height, fps, connections);
                diag_write("sender", "stats", json!({"width": width, "height": height, "fps": fps, "connections": connections}));
                emit_state(app, &st);
            } else if msg_type == "error" {
                let error = msg.get("error").and_then(|v| v.as_str()).unwrap_or("Error de captura NDI").to_string();
                diag_write("sender", "error", json!({"error": error}));
                let mut st = state_mutex.lock().unwrap();
                st.error = Some(error);
                st.starting = false;
                st.sharing = false;
                emit_state(app, &st);
            }
        }
        "viewer" => {
            if msg_type == "status" {
                let state_str = msg.get("state").and_then(|v| v.as_str()).unwrap_or("");
                let mut st = state_mutex.lock().unwrap();
                let source = st.viewing.clone().unwrap_or_default();
                st.status = match state_str {
                    "reconnecting" => format!("Reconectando con {}…", source),
                    "connected" => format!("Viendo {}", source),
                    "ended" => "La conexión con la transmisión ya no existe".to_string(),
                    "connecting" => format!("Conectando con {}…", source),
                    _ => st.status.clone(),
                };
                diag_write("viewer", "status", json!({"state": state_str}));
                emit_state(app, &st);
            } else if msg_type == "started" {
                let mut st = state_mutex.lock().unwrap();
                let name = msg.get("name").and_then(|v| v.as_str()).unwrap_or("");
                st.status = format!("Viendo {}", name);
                emit_state(app, &st);
            } else if msg_type == "stats" {
                let mut st = state_mutex.lock().unwrap();
                let source = st.viewing.clone().unwrap_or_default();
                let width = msg.get("width").and_then(|v| v.as_i64()).unwrap_or(0);
                let height = msg.get("height").and_then(|v| v.as_i64()).unwrap_or(0);
                let fps = msg.get("fps").and_then(|v| v.as_f64()).unwrap_or(0.0);
                st.status = format!("Viendo {} · {}×{} @ {:.0} fps", source, width, height, fps);
                let mut details = msg.clone();
                if let Some(obj) = details.as_object_mut() { obj.remove("type"); }
                diag_write("viewer", "stats", details);
                emit_state(app, &st);
            } else if msg_type == "donate" {
                open_target("https://www.paypal.com/paypalme/gestiondigitalweb");
            } else if msg_type == "error" {
                let mut st = state_mutex.lock().unwrap();
                st.error = Some(msg.get("error").and_then(|v| v.as_str()).unwrap_or("Error del visor NDI").to_string());
                emit_state(app, &st);
            }
        }
        _ => {}
    }
}

fn spawn_helper(app: AppHandle, args: Vec<String>, kind: &'static str) -> Option<Child> {
    #[cfg(target_os = "macos")]
    let path = if kind == "viewer" { macos_viewer_helper_path(&app)? } else { helper_path(&app)? };
    #[cfg(not(target_os = "macos"))]
    let path = helper_path(&app)?;
    let mut cmd = Command::new(path);
    hide_console(&mut cmd);
    cmd.args(&args)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let mut child = cmd.spawn().ok()?;
    let stdout = child.stdout.take()?;
    let stderr = child.stderr.take();
    let app_handle = app.clone();
    thread::spawn(move || {
        let reader = BufReader::new(stdout);
        for line in reader.lines() {
            if let Ok(line) = line {
                if let Ok(msg) = serde_json::from_str::<Value>(&line) {
                    if let Some(state) = app_handle.try_state::<Mutex<AppState>>() {
                        handle_helper_message(&app_handle, kind, msg, &state);
                    }
                }
            }
        }
        // process stdout closed (exit)
        if let Some(state) = app_handle.try_state::<Mutex<AppState>>() {
            if let Ok(mut st) = state.lock() {
                match kind {
                    "sender" => {
                        st.starting = false;
                        st.sharing = false;
                        if st.error.is_none() { st.status = "Sin compartir".to_string(); }
                        emit_state(&app_handle, &st);
                    }
                    "viewer" => {
                        st.viewing = None;
                        if st.error.is_none() { st.status = "Listo".to_string(); }
                        emit_state(&app_handle, &st);
                    }
                    "discovery" => {
                        st.discover_child = None;
                        st.discover_pid = None;
                    }
                    _ => {}
                }
            }
        }
        if kind == "discovery" {
            let restart_handle = app_handle.clone();
            thread::spawn(move || {
                thread::sleep(Duration::from_millis(1500));
                start_discovery(&restart_handle);
            });
        }
    });
    if let Some(err) = stderr {
        let app_handle = app.clone();
        thread::spawn(move || {
            let reader = BufReader::new(err);
            for line in reader.lines().flatten() {
                diag_write("helper", "stderr", json!({"text": line}));
            }
            let _ = app_handle;
        });
    }
    Some(child)
}

fn start_discovery(app: &AppHandle) {
    let state = app.state::<Mutex<AppState>>();
    {
        let st = state.lock().unwrap();
        if st.discover_child.is_some() { return; }
    }
    apply_ethernet_priority();
    if let Some(child) = spawn_helper(app.clone(), vec!["discover".to_string()], "discovery") {
        let mut st = state.lock().unwrap();
        st.discover_pid = Some(child.id());
        st.discover_child = Some(child);
        diag_write("discovery", "helper-started", json!({}));
    } else {
        let mut st = state.lock().unwrap();
        st.error = Some("No se encontró el helper NDI.".to_string());
        emit_state(app, &st);
    }
}

fn stop_discovery(state: &mut AppState) {
    if let Some(mut child) = state.discover_child.take() {
        let _ = child.kill();
    }
    state.discover_pid = None;
}

fn start_sharing(app: &AppHandle, state: &Mutex<AppState>) {
    let args = {
        let mut st = state.lock().unwrap();
        if st.sharing || st.starting || st.send_child.is_some() { return; }
        let Some(display_id) = st.display_id else {
            st.error = Some("No hay ninguna pantalla disponible para compartir.".to_string());
            emit_state(app, &st);
            return;
        };
        st.error = None;
        st.starting = true;
        st.status = "Iniciando captura NDI…".to_string();
        emit_state(app, &st);
        let mut args = vec!["send".to_string(), "--display-id".to_string(), display_id.to_string(),
                            "--fps".to_string(), st.fps.to_string(),
                            "--scale".to_string(), st.scale_mode.clone()];
        if st.audio { args.push("--audio".to_string()); }
        #[cfg(target_os = "macos")]
        {
            if st.uyvy { args.push("--uyvy".to_string()); }
            if st.exclude_menu_bar { args.push("--exclude-menu-bar".to_string()); }
            if st.hide_cursor { args.push("--hide-cursor".to_string()); }
            if st.show_clicks { args.push("--show-clicks".to_string()); }
            if !st.window_shadows { args.push("--no-window-shadows".to_string()); }
        }
        args
    };
    if let Some(child) = spawn_helper(app.clone(), args, "sender") {
        let mut st = state.lock().unwrap();
        st.send_pid = Some(child.id());
        st.send_child = Some(child);
        diag_write("sender", "helper-started", json!({"audio": st.audio, "displayId": st.display_id}));
    } else {
        let mut st = state.lock().unwrap();
        st.starting = false;
        st.error = Some("No se encontró el helper NDI.".to_string());
        emit_state(app, &st);
    }
}

fn stop_sharing(app: &AppHandle, state: &Mutex<AppState>) {
    let mut st = state.lock().unwrap();
    st.restart_token = st.restart_token.wrapping_add(1);
    if let Some(mut child) = st.send_child.take() {
        if let Some(stdin) = child.stdin.as_mut() {
            let _ = stdin.write_all(b"stop\n");
            let _ = stdin.flush();
        } else {
            let _ = child.kill();
        }
        // The Windows helper blocks in DXGI capture and does not read stdin commands.
        #[cfg(target_os = "windows")]
        {
            let _ = child.kill();
        }
    }
    st.send_pid = None;
    st.starting = false;
    st.sharing = false;
    emit_state(app, &st);
}

fn restart_sharing(app: &AppHandle) {
    let state = app.state::<Mutex<AppState>>();
    {
        let st = state.lock().unwrap();
        if !st.sharing && !st.starting { return; }
    }
    stop_sharing(app, &state);
    let token = {
        let mut st = state.lock().unwrap();
        st.restart_token = st.restart_token.wrapping_add(1);
        st.restart_token
    };
    let app_handle = app.clone();
    thread::spawn(move || {
        thread::sleep(Duration::from_millis(800));
        let state = app_handle.state::<Mutex<AppState>>();
        let should_start = {
            let st = state.lock().unwrap();
            st.restart_token == token && !st.sharing && !st.starting
        };
        if should_start { start_sharing(&app_handle, &state); }
    });
}

fn open_target(target: &str) {
    #[cfg(target_os = "macos")]
    {
        let _ = Command::new("open").arg(target).spawn();
    }
    #[cfg(target_os = "windows")]
    {
        let mut command = Command::new("cmd");
        hide_console(&mut command);
        let _ = command.args(["/C", "start", "", target]).spawn();
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let _ = target;
    }
}

#[cfg(target_os = "macos")]
fn focus_viewer_process(pid: u32) -> bool {
    Command::new("/bin/kill")
        .args(["-USR1", &pid.to_string()])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map(|status| status.success())
        .unwrap_or(false)
}

fn copy_to_clipboard(text: &str) {
    #[cfg(target_os = "macos")]
    {
        if let Ok(mut child) = Command::new("pbcopy").stdin(Stdio::piped()).spawn() {
            if let Some(stdin) = child.stdin.as_mut() { let _ = stdin.write_all(text.as_bytes()); }
            let _ = child.wait();
        }
    }
    #[cfg(target_os = "windows")]
    {
        let mut command = Command::new("clip");
        hide_console(&mut command);
        if let Ok(mut child) = command.stdin(Stdio::piped()).spawn() {
            if let Some(stdin) = child.stdin.as_mut() { let _ = stdin.write_all(text.as_bytes()); }
            let _ = child.wait();
        }
    }
}

fn diagnostics_combined() -> String {
    let dir = diagnostics_dir();
    let mut files: Vec<PathBuf> = fs::read_dir(&dir).map(|rd| rd.filter_map(|e| e.ok().map(|e| e.path()))
        .filter(|p| p.extension().and_then(|s| s.to_str()) == Some("jsonl")).collect()).unwrap_or_default();
    files.sort();
    files.iter().map(|p| {
        let name = p.file_name().and_then(|s| s.to_str()).unwrap_or("log");
        format!("# {}\n{}", name, fs::read_to_string(p).unwrap_or_default())
    }).collect::<Vec<_>>().join("\n")
}

fn cleanup_old_diagnostics() {
    const MAX_AGE: Duration = Duration::from_secs(20 * 24 * 60 * 60);
    let dir = diagnostics_dir();
    let Ok(entries) = fs::read_dir(&dir) else { return; };
    let now = std::time::SystemTime::now();
    for entry in entries.flatten() {
        let path = entry.path();
        if path.extension().and_then(|s| s.to_str()) != Some("jsonl") { continue; }
        let Ok(metadata) = entry.metadata() else { continue; };
        if !metadata.is_file() { continue; }
        let Ok(modified) = metadata.modified() else { continue; };
        let Ok(age) = now.duration_since(modified) else { continue; };
        if age > MAX_AGE {
            let _ = fs::remove_file(&path);
        }
    }
}

fn quit_app(app: &AppHandle, state: &Mutex<AppState>) {
    {
        let mut st = state.lock().unwrap();
        stop_discovery(&mut st);
        if let Some(mut c) = st.send_child.take() { let _ = c.kill(); }
        if let Some(mut c) = st.view_child.take() { let _ = c.kill(); }
    }
    app.exit(0);
}

fn handle_action(app: &AppHandle, state: &Mutex<AppState>, msg: &Value) {
    let action = msg.get("type").and_then(|v| v.as_str()).unwrap_or("");
    match action {
        "toggle-share" => {
            let (sharing, starting) = { let st = state.lock().unwrap(); (st.sharing, st.starting) };
            if starting { return; }
            if sharing { stop_sharing(app, state); } else { start_sharing(app, state); }
        }
        "set-display" => {
            let value = msg.get("value").and_then(|v| v.as_i64());
            { let mut st = state.lock().unwrap(); st.display_id = value; emit_state(app, &st); }
            restart_sharing(app);
        }
        "toggle-audio" => {
            {
                let mut st = state.lock().unwrap();
                st.audio = !st.audio;
                save_sender_options(&st);
                emit_state(app, &st);
            }
            restart_sharing(app);
        }
        "toggle-uyvy" => {
            {
                let mut st = state.lock().unwrap();
                st.uyvy = !st.uyvy;
                save_sender_options(&st);
                emit_state(app, &st);
            }
            restart_sharing(app);
        }
        "set-capture-option" => {
            let option = msg.get("option").and_then(|v| v.as_str()).unwrap_or("");
            let value = msg.get("value").and_then(|v| v.as_bool()).unwrap_or(false);
            {
                let mut st = state.lock().unwrap();
                match option {
                    "excludeMenuBar" => st.exclude_menu_bar = value,
                    "hideCursor" => st.hide_cursor = value,
                    "showClicks" => st.show_clicks = value,
                    "windowShadows" => st.window_shadows = value,
                    _ => return,
                }
                save_sender_options(&st);
                emit_state(app, &st);
            }
            restart_sharing(app);
        }
        "set-fps" => {
            if let Some(v) = msg.get("value").and_then(|v| v.as_i64()) {
                if [30, 60, 90].contains(&v) {
                    { let mut st = state.lock().unwrap(); st.fps = v; emit_state(app, &st); }
                    restart_sharing(app);
                }
            }
        }
        "set-scale" => {
            if let Some(v) = msg.get("value").and_then(|v| v.as_str()) {
                { let mut st = state.lock().unwrap(); st.scale_mode = v.to_string(); emit_state(app, &st); }
                restart_sharing(app);
            }
        }
        "refresh" => {
            apply_ethernet_priority();
            let mut restart = false;
            {
                let mut st = state.lock().unwrap();
                let before = serde_json::to_string(&st.displays).unwrap_or_default();
                refresh_displays(app, &mut st);
                let after = serde_json::to_string(&st.displays).unwrap_or_default();
                let active = st.sharing || st.starting;
                if active && before != after { restart = true; }
                if !active { st.status = "Listo".to_string(); }
                emit_state(app, &st);
            }
            if restart { restart_sharing(app); }
        }
        "refresh-sources" => {
            let mut st = state.lock().unwrap();
            stop_discovery(&mut st);
            st.sources.clear();
            emit_state(app, &st);
            drop(st);
            start_discovery(app);
        }
        "view-source" => {
            let source = msg.get("source").cloned().unwrap_or(json!({}));
            let name = source.get("name").and_then(|v| v.as_str()).unwrap_or("").to_string();
            let url = source.get("url").and_then(|v| v.as_str()).unwrap_or("").to_string();
            let mut st = state.lock().unwrap();
            if st.sharing || st.starting {
                st.error = Some("Detén la compartición antes de ver una pantalla remota.".to_string());
                emit_state(app, &st);
                return;
            }
            #[cfg(target_os = "macos")]
            if st.viewing.as_deref() == Some(name.as_str()) {
                let alive = st.view_child.as_mut()
                    .map(|child| matches!(child.try_wait(), Ok(None)))
                    .unwrap_or(false);
                if alive {
                    if let Some(pid) = st.view_pid {
                        if focus_viewer_process(pid) {
                            st.error = None;
                            emit_state(app, &st);
                            diag_write("viewer", "focus-existing", json!({"pid": pid}));
                            return;
                        }
                    }
                }
            }
            if let Some(mut old) = st.view_child.take() { let _ = old.kill(); }
            st.error = None;
            st.viewing = Some(name.clone());
            st.status = format!("Conectando con {}…", name);
            emit_state(app, &st);
            drop(st);
            let args = vec!["view".to_string(), "--name".to_string(), name, "--url".to_string(), url];
            #[cfg(any(target_os = "macos", target_os = "windows"))]
            let args = {
                let mut args = args;
                match record_viewer_open() {
                    Ok(true) => {}
                    Ok(false) => args.push("--no-donation-banner".to_string()),
                    Err(error) => {
                        diag_write("viewer", "donation_counter_error", json!({"error": error}));
                        args.push("--no-donation-banner".to_string());
                    }
                }
                args
            };
            if let Some(child) = spawn_helper(app.clone(), args, "viewer") {
                let mut st = state.lock().unwrap();
                st.view_pid = Some(child.id());
                st.view_child = Some(child);
            }
        }
        "check-updates" => {
            check_for_updates(app.clone(), true, true);
        }
        "clear-update-result" => {
            let mut st = state.lock().unwrap();
            st.update_check_result = None;
            emit_state(app, &st);
        }
        "open-url" => {
            if let Some(url) = msg.get("url").and_then(|v| v.as_str()) { open_target(url); }
        }
        "open-diagnostics" => {
            let _ = fs::create_dir_all(diagnostics_dir());
            open_target(&diagnostics_dir().to_string_lossy());
        }
        "copy-diagnostics" => {
            let text = format!("GDW Mirror diagnostics\n\n{}", diagnostics_combined());
            copy_to_clipboard(&text);
            let mut st = state.lock().unwrap();
            st.status = "Diagnóstico copiado al portapapeles".to_string();
            emit_state(app, &st);
        }
        "quit" => quit_app(app, state),
        _ => {}
    }
}

#[tauri::command]
fn ndi_action(app: AppHandle, state: State<Mutex<AppState>>, msg: Value) {
    handle_action(&app, &state, &msg);
}

#[tauri::command]
fn ndi_ready(app: AppHandle, state: State<Mutex<AppState>>) {
    {
        let mut st = state.lock().unwrap();
        if st.displays.is_empty() {
            refresh_displays(&app, &mut st);
        }
        emit_state(&app, &st);
    }
    check_for_updates(app.clone(), false, false);
}

#[tauri::command]
fn ndi_resize(app: AppHandle, height: f64) {
    if let Some(window) = app.get_webview_window("menu") {
        #[cfg(target_os = "windows")]
        let max_height = menu_monitor(&window, None)
            .map(|m| (m.work_area().size.height as f64 / m.scale_factor() - MENU_EDGE_MARGIN * 2.0).floor())
            .unwrap_or(MENU_MAX_HEIGHT)
            .min(MENU_MAX_HEIGHT);
        #[cfg(not(target_os = "windows"))]
        let max_height = MENU_MAX_HEIGHT;
        let h = height.max(MENU_MIN_HEIGHT).min(max_height);
        let _ = window.set_size(tauri::Size::Logical(tauri::LogicalSize::new(MENU_WIDTH, h)));
        #[cfg(target_os = "windows")]
        position_menu_bottom_right(&window, None);
    }
}

#[tauri::command]
fn ndi_hide(app: AppHandle) {
    if let Some(window) = app.get_webview_window("menu") {
        let _ = window.hide();
    }
}

#[cfg(target_os = "macos")]
fn menu_monitor(window: &WebviewWindow, _anchor: Option<PhysicalPosition<f64>>) -> Option<tauri::Monitor> {
    use core_graphics::event::CGEvent;
    use core_graphics::event_source::{CGEventSource, CGEventSourceStateID};

    // El evento del tray llega en píxeles físicos con la escala de su pantalla,
    // mientras que Tao compara con coordenadas lógicas globales. Consultamos la
    // posición real del cursor en coordenadas globales para elegir la pantalla
    // correcta y evitar que el menú aparezca siempre en la pantalla principal.
    if let Ok(source) = CGEventSource::new(CGEventSourceStateID::CombinedSessionState) {
        if let Ok(event) = CGEvent::new(source) {
            let point = event.location();
            if let Ok(monitors) = window.available_monitors() {
                if let Some(monitor) = monitors.into_iter().find(|monitor| {
                    let scale = monitor.scale_factor();
                    let x = monitor.position().x as f64 / scale;
                    let y = monitor.position().y as f64 / scale;
                    let width = monitor.size().width as f64 / scale;
                    let height = monitor.size().height as f64 / scale;
                    point.x >= x && point.x < x + width && point.y >= y && point.y < y + height
                }) {
                    return Some(monitor);
                }
            }
        }
    }
    window.current_monitor().ok().flatten().or_else(|| window.primary_monitor().ok().flatten())
}

#[cfg(not(target_os = "macos"))]
fn menu_monitor(window: &WebviewWindow, anchor: Option<PhysicalPosition<f64>>) -> Option<tauri::Monitor> {
    if let Some(point) = anchor {
        if let Ok(Some(monitor)) = window.monitor_from_point(point.x, point.y) {
            return Some(monitor);
        }
    }
    window.current_monitor().ok().flatten().or_else(|| window.primary_monitor().ok().flatten())
}

#[cfg(target_os = "windows")]
fn position_menu_bottom_right(window: &WebviewWindow, anchor: Option<PhysicalPosition<f64>>) {
    let Some(monitor) = menu_monitor(window, anchor) else { return; };
    let Ok(size) = window.outer_size() else { return; };
    let area = monitor.work_area();
    let margin = (MENU_EDGE_MARGIN * monitor.scale_factor()).round() as i64;
    let right = area.position.x as i64 + area.size.width as i64;
    let bottom = area.position.y as i64 + area.size.height as i64;
    let x = (right - size.width as i64 - margin).max(area.position.x as i64 + margin);
    let y = (bottom - size.height as i64 - margin).max(area.position.y as i64 + margin);
    let _ = window.set_position(tauri::Position::Physical(tauri::PhysicalPosition::new(x as i32, y as i32)));
}

fn show_menu_near_tray(app: &AppHandle, anchor: Option<PhysicalPosition<f64>>) {
    if let Some(window) = app.get_webview_window("menu") {
        let visible = window.is_visible().unwrap_or(false);
        if visible {
            let _ = window.hide();
            return;
        }
        #[cfg(target_os = "windows")]
        position_menu_bottom_right(&window, anchor);
        #[cfg(not(target_os = "windows"))]
        if let Some(monitor) = menu_monitor(&window, anchor) {
            let scale = monitor.scale_factor();
            let size = monitor.size();
            let pos = monitor.position();
            let x = pos.x as f64 / scale + size.width as f64 / scale - MENU_WIDTH - 8.0;
            let y = pos.y as f64 / scale + 30.0;
            let _ = window.set_position(tauri::Position::Logical(tauri::LogicalPosition::new(x, y)));
        }
        let _ = window.show();
        let _ = window.set_focus();
        check_for_updates(app.clone(), false, false);
    }
}

fn main() {
    tauri::Builder::default()
        .setup(|app| {
            #[cfg(target_os = "macos")]
            let _ = app.set_activation_policy(tauri::ActivationPolicy::Accessory);
            let handle = app.handle().clone();
            app.manage(Mutex::new(AppState::new()));
            {
                let state = handle.state::<Mutex<AppState>>();
                let mut st = state.lock().unwrap();
                refresh_displays(&handle, &mut st);
                emit_state(&handle, &st);
            }
            apply_ethernet_priority();
            start_discovery(&handle);
            diag_write("app", "session-start", json!({"version": installed_version()}));
            thread::spawn(|| {
                thread::sleep(Duration::from_secs(120));
                cleanup_old_diagnostics();
            });
            check_for_updates(handle.clone(), false, false);

            if let Some(window) = app.get_webview_window("menu") {
                let window_clone = window.clone();
                window.on_window_event(move |event| {
                    if let tauri::WindowEvent::Focused(false) = event {
                        let _ = window_clone.hide();
                    }
                });
            }

            #[cfg(target_os = "macos")]
            let tray_icon = tauri::image::Image::new_owned(include_bytes!("../icons/tray-template.rgba").to_vec(), 32, 32);
            #[cfg(not(target_os = "macos"))]
            let tray_icon = tauri::image::Image::new_owned(include_bytes!("../icons/tray-windows.rgba").to_vec(), 32, 32);
            let quit_item = MenuItem::with_id(app, "tray-quit", "Cerrar programa", true, None::<&str>)?;
            let tray_menu = Menu::with_items(app, &[&quit_item])?;
            let tray_builder = TrayIconBuilder::new()
                .icon(tray_icon)
                .tooltip("GDW Mirror · NDI")
                .menu(&tray_menu)
                .show_menu_on_left_click(false)
                .on_menu_event(|app, event| {
                    if event.id() == "tray-quit" {
                        let state = app.state::<Mutex<AppState>>();
                        quit_app(app, &state);
                    }
                })
                .on_tray_icon_event(|tray, event| {
                    if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, position, .. } = event {
                        show_menu_near_tray(tray.app_handle(), Some(position));
                    }
                });
            #[cfg(target_os = "macos")]
            let tray_builder = tray_builder.icon_as_template(true);
            let _tray = tray_builder.build(app)?;
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![ndi_action, ndi_ready, ndi_resize, ndi_hide])
        .run(tauri::generate_context!())
        .expect("error while running GDW Mirror");
}
