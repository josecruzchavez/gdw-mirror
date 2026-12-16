#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use serde_json::{json, Value};
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::Mutex;
use std::thread;
use std::time::Duration;
use tauri::menu::{Menu, MenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Emitter, Manager, State};

struct AppState {
    host_name: String,
    displays: Vec<Value>,
    display_id: Option<i64>,
    sources: Vec<Value>,
    fps: i64,
    scale_mode: String,
    audio: bool,
    sharing: bool,
    starting: bool,
    status: String,
    error: Option<String>,
    viewing: Option<String>,
    discover_child: Option<Child>,
    discover_pid: Option<u32>,
    send_child: Option<Child>,
    send_pid: Option<u32>,
    view_child: Option<Child>,
    view_pid: Option<u32>,
}

impl AppState {
    fn new() -> Self {
        let host = hostname::get()
            .ok()
            .and_then(|name| name.into_string().ok())
            .unwrap_or_else(|| "Mac".to_string())
            .replace(".local", "");
        Self {
            host_name: host,
            displays: Vec::new(),
            display_id: None,
            sources: Vec::new(),
            fps: 60,
            scale_mode: "native".to_string(),
            audio: false,
            sharing: false,
            starting: false,
            status: "Listo".to_string(),
            error: None,
            viewing: None,
            discover_child: None,
            discover_pid: None,
            send_child: None,
            send_pid: None,
            view_child: None,
            view_pid: None,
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
        "sources": state.sources,
        "viewing": state.viewing,
        "version": "2.0.0",
        "platform": if cfg!(target_os = "macos") { "darwin" } else if cfg!(target_os = "windows") { "win32" } else { "linux" },
    })
}

fn emit_state(app: &AppHandle, state: &AppState) {
    let _ = app.emit("ndi-state", state_payload(state));
}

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
    let output = Command::new(path).arg("displays").output();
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
                diag_write("sender", "started", json!({"source": msg.get("source"), "width": width, "height": height, "fps": fps}));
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
                let mut st = state_mutex.lock().unwrap();
                st.error = Some(msg.get("error").and_then(|v| v.as_str()).unwrap_or("Error de captura NDI").to_string());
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
    let path = helper_path(&app)?;
    let mut cmd = Command::new(path);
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
        let mut st = state.lock().unwrap();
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
        args
    };
    if let Some(child) = spawn_helper(app.clone(), args, "sender") {
        let mut st = state.lock().unwrap();
        st.send_pid = Some(child.id());
        st.send_child = Some(child);
        diag_write("sender", "helper-started", json!({}));
    } else {
        let mut st = state.lock().unwrap();
        st.starting = false;
        st.error = Some("No se encontró el helper NDI.".to_string());
        emit_state(app, &st);
    }
}

fn stop_sharing(app: &AppHandle, state: &Mutex<AppState>) {
    let mut st = state.lock().unwrap();
    if let Some(mut child) = st.send_child.take() {
        if let Some(stdin) = child.stdin.as_mut() {
            let _ = stdin.write_all(b"stop\n");
            let _ = stdin.flush();
        } else {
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
    let app_handle = app.clone();
    thread::spawn(move || {
        thread::sleep(Duration::from_millis(800));
        let state = app_handle.state::<Mutex<AppState>>();
        start_sharing(&app_handle, &state);
    });
}

fn open_target(target: &str) {
    #[cfg(target_os = "macos")]
    {
        let _ = Command::new("open").arg(target).spawn();
    }
    #[cfg(target_os = "windows")]
    {
        let _ = Command::new("cmd").args(["/C", "start", "", target]).spawn();
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let _ = target;
    }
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
        if let Ok(mut child) = Command::new("clip").stdin(Stdio::piped()).spawn() {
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
            { let mut st = state.lock().unwrap(); st.audio = !st.audio; emit_state(app, &st); }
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
            let mut st = state.lock().unwrap();
            refresh_displays(app, &mut st);
            st.status = "Listo".to_string();
            emit_state(app, &st);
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
            if let Some(mut old) = st.view_child.take() { let _ = old.kill(); }
            st.error = None;
            st.viewing = Some(name.clone());
            st.status = format!("Conectando con {}…", name);
            emit_state(app, &st);
            drop(st);
            if let Some(child) = spawn_helper(app.clone(), vec!["view".to_string(), "--name".to_string(), name, "--url".to_string(), url], "viewer") {
                let mut st = state.lock().unwrap();
                st.view_pid = Some(child.id());
                st.view_child = Some(child);
            }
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
        "quit" => {
            {
                let mut st = state.lock().unwrap();
                stop_discovery(&mut st);
                if let Some(mut c) = st.send_child.take() { let _ = c.kill(); }
                if let Some(mut c) = st.view_child.take() { let _ = c.kill(); }
            }
            app.exit(0);
        }
        _ => {}
    }
}

#[tauri::command]
fn ndi_action(app: AppHandle, state: State<Mutex<AppState>>, msg: Value) {
    handle_action(&app, &state, &msg);
}

#[tauri::command]
fn ndi_ready(app: AppHandle, state: State<Mutex<AppState>>) {
    let st = state.lock().unwrap();
    emit_state(&app, &st);
}

#[tauri::command]
fn ndi_resize(app: AppHandle, height: f64) {
    if let Some(window) = app.get_webview_window("menu") {
        let h = height.max(180.0).min(900.0);
        let _ = window.set_size(tauri::Size::Logical(tauri::LogicalSize::new(370.0, h)));
    }
}

#[tauri::command]
fn ndi_hide(app: AppHandle) {
    if let Some(window) = app.get_webview_window("menu") {
        let _ = window.hide();
    }
}

fn show_menu_near_tray(app: &AppHandle) {
    if let Some(window) = app.get_webview_window("menu") {
        let visible = window.is_visible().unwrap_or(false);
        if visible {
            let _ = window.hide();
            return;
        }
        if let (Ok(Some(monitor)), Ok(scale)) = (window.current_monitor(), window.scale_factor()) {
            let size = monitor.size();
            let pos = monitor.position();
            let w = 370.0 * scale;
            let x = pos.x as f64 + size.width as f64 - w - 8.0 * scale;
            let y = pos.y as f64 + 30.0 * scale;
            let _ = window.set_position(tauri::Position::Physical(tauri::PhysicalPosition::new(x as i32, y as i32)));
        }
        let _ = window.show();
        let _ = window.set_focus();
    }
}

fn main() {
    tauri::Builder::default()
        .setup(|app| {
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
            diag_write("app", "session-start", json!({"version": "2.0.0"}));

            if let Some(window) = app.get_webview_window("menu") {
                let window_clone = window.clone();
                window.on_window_event(move |event| {
                    if let tauri::WindowEvent::Focused(false) = event {
                        let _ = window_clone.hide();
                    }
                });
            }

            let mut tray_builder = TrayIconBuilder::new()
                .tooltip("GDW Mirror · NDI")
                .on_tray_icon_event(|tray, event| {
                    if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = event {
                        show_menu_near_tray(tray.app_handle());
                    }
                });
            if let Some(icon) = app.default_window_icon() {
                tray_builder = tray_builder.icon(icon.clone());
            }
            if let Ok(menu) = Menu::with_items(app, &[
                &MenuItem::with_id(app, "show", "Abrir GDW Mirror", true, None::<&str>)?,
                &MenuItem::with_id(app, "quit", "Salir de GDW Mirror", true, None::<&str>)?,
            ]) {
                tray_builder = tray_builder.menu(&menu).on_menu_event(|app, event| {
                    match event.id.as_ref() {
                        "show" => show_menu_near_tray(app),
                        "quit" => app.exit(0),
                        _ => {}
                    }
                });
            }
            let _tray = tray_builder.build(app)?;
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![ndi_action, ndi_ready, ndi_resize, ndi_hide])
        .run(tauri::generate_context!())
        .expect("error while running GDW Mirror");
}
