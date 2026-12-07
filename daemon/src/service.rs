// SPDX-License-Identifier: MIT OR Apache-2.0
//! Tunnel store (/etc/amnezia/amneziawg) and lifecycle (awg-quick / systemd).

use crate::config;
use crate::process::{self, find_tool};
use crate::routeguard;
use serde_json::{json, Value};
use std::collections::{BTreeMap, HashMap, HashSet, VecDeque};
use std::fs;
use std::io::Write;
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{channel, Sender};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const CONFIG_DIR: &str = "/etc/amnezia/amneziawg";
pub const SETTINGS_FILE: &str = "/etc/furrbyte/amneziawg.conf";
const MAX_LOG_LINES: usize = 2000;
/// How long an interactive activation may take (DNS retries, slow links).
const CONNECT_TIMEOUT: Duration = Duration::from_secs(45);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ErrorKind {
    Invalid,
    Failed,
}

#[derive(Debug, Clone)]
pub struct Error {
    pub kind: ErrorKind,
    pub message: String,
}

fn invalid<T>(m: impl Into<String>) -> Result<T, Error> {
    Err(Error { kind: ErrorKind::Invalid, message: m.into() })
}

fn failed<T>(m: impl Into<String>) -> Result<T, Error> {
    Err(Error { kind: ErrorKind::Failed, message: m.into() })
}

/// Something every subscribed client should learn about.
#[derive(Debug, Clone)]
pub enum Event {
    TunnelsChanged,
    TunnelStateChanged { name: String, state: String, error: String },
    LogAppended(String),
}

type Job = Box<dyn FnOnce(&Service) + Send>;

pub struct Service {
    pending: Mutex<HashMap<String, &'static str>>, // name -> activating|deactivating
    cancelled: Mutex<HashSet<String>>,             // activations the user aborted
    snapshot: Mutex<BTreeMap<String, String>>,
    log: Mutex<VecDeque<String>>,
    events: Mutex<Vec<Sender<Event>>>,
    jobs: Mutex<Option<Sender<Job>>>,
}

fn unit(name: &str) -> String {
    format!("awg-quick@{name}.service")
}

fn now_secs() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

fn timestamp() -> String {
    // Local time without pulling in a date crate: ask the C library.
    let t = now_secs() as libc::time_t;
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    // SAFETY: localtime_r only writes into `tm`.
    unsafe { libc::localtime_r(&t, &mut tm) };
    format!(
        "{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
        tm.tm_year + 1900,
        tm.tm_mon + 1,
        tm.tm_mday,
        tm.tm_hour,
        tm.tm_min,
        tm.tm_sec
    )
}

fn settings_flag(key: &str) -> bool {
    let Ok(text) = fs::read_to_string(SETTINGS_FILE) else {
        return false;
    };
    text.lines()
        .filter_map(|l| l.split_once('='))
        .find(|(k, _)| k.trim().eq_ignore_ascii_case(key))
        .is_some_and(|(_, v)| matches!(v.trim().to_ascii_lowercase().as_str(), "true" | "yes" | "1" | "on"))
}

pub fn kernel_module_state() -> &'static str {
    if Path::new("/sys/module/amneziawg").exists() {
        return "loaded";
    }
    let release = fs::read_to_string("/proc/sys/kernel/osrelease").unwrap_or_default();
    fn walk(dir: &Path, depth: u32) -> bool {
        if depth > 8 {
            return false;
        }
        let Ok(rd) = fs::read_dir(dir) else { return false };
        for e in rd.flatten() {
            let p = e.path();
            let name = e.file_name();
            let name = name.to_string_lossy();
            if name.starts_with("amneziawg.ko") {
                return true;
            }
            if e.file_type().map(|t| t.is_dir()).unwrap_or(false) && walk(&p, depth + 1) {
                return true;
            }
        }
        false
    }
    if walk(&Path::new("/lib/modules").join(release.trim()), 0) {
        "available"
    } else {
        "missing"
    }
}

impl Service {
    pub fn new() -> Arc<Service> {
        let _ = fs::create_dir_all(CONFIG_DIR);
        let _ = fs::set_permissions(CONFIG_DIR, fs::Permissions::from_mode(0o700));
        let svc = Arc::new(Service {
            pending: Mutex::new(HashMap::new()),
            cancelled: Mutex::new(HashSet::new()),
            snapshot: Mutex::new(BTreeMap::new()),
            log: Mutex::new(VecDeque::new()),
            events: Mutex::new(Vec::new()),
            jobs: Mutex::new(None),
        });
        // One worker serializes everything that changes interfaces.
        let (tx, rx) = channel::<Job>();
        *svc.jobs.lock().unwrap() = Some(tx);
        let worker = Arc::clone(&svc);
        thread::spawn(move || {
            for job in rx {
                job(&worker);
            }
        });
        let poller = Arc::clone(&svc);
        thread::spawn(move || loop {
            poller.poll();
            thread::sleep(Duration::from_millis(1500));
        });
        svc.log(format!(
            "furrbyte-awgd {} started (backend: {}, kernel module: {}, amneziawg-go: {})",
            env!("CARGO_PKG_VERSION"),
            if Self::use_systemd() { "systemd awg-quick@" } else { "awg-quick" },
            kernel_module_state(),
            if find_tool("amneziawg-go").is_some() { "yes" } else { "no" }
        ));
        svc
    }

    // -- events & log --------------------------------------------------------

    pub fn subscribe(&self) -> std::sync::mpsc::Receiver<Event> {
        let (tx, rx) = channel();
        self.events.lock().unwrap().push(tx);
        rx
    }

    fn emit(&self, e: Event) {
        self.events.lock().unwrap().retain(|tx| tx.send(e.clone()).is_ok());
    }

    pub fn log(&self, line: impl AsRef<str>) {
        let stamped = format!("{}: {}", timestamp(), line.as_ref());
        eprintln!("{}", line.as_ref());
        {
            let mut log = self.log.lock().unwrap();
            log.push_back(stamped.clone());
            while log.len() > MAX_LOG_LINES {
                log.pop_front();
            }
        }
        self.emit(Event::LogAppended(stamped));
    }

    pub fn log_text(&self) -> String {
        self.log.lock().unwrap().iter().cloned().collect::<Vec<_>>().join("\n")
    }

    fn enqueue(&self, job: Job) {
        if let Some(tx) = self.jobs.lock().unwrap().as_ref() {
            let _ = tx.send(job);
        }
    }

    // -- state ---------------------------------------------------------------

    pub fn use_systemd() -> bool {
        Path::new("/run/systemd/system").exists() && find_tool("systemctl").is_some()
    }

    pub fn allow_scripts() -> bool {
        settings_flag("AllowScripts")
    }

    pub fn multiple_tunnels() -> bool {
        settings_flag("MultipleTunnels")
    }

    pub fn config_path(name: &str) -> PathBuf {
        Path::new(CONFIG_DIR).join(format!("{name}.conf"))
    }

    pub fn exists(name: &str) -> bool {
        config::is_valid_tunnel_name(name)
            && fs::symlink_metadata(Self::config_path(name)).map(|m| m.file_type().is_file()).unwrap_or(false)
    }

    pub fn tunnel_names() -> Vec<String> {
        let mut out: Vec<String> = fs::read_dir(CONFIG_DIR)
            .map(|rd| {
                rd.flatten()
                    .filter(|e| e.file_type().map(|t| t.is_file()).unwrap_or(false))
                    .filter_map(|e| e.file_name().to_str()?.strip_suffix(".conf").map(str::to_string))
                    .filter(|n| config::is_valid_tunnel_name(n))
                    .collect()
            })
            .unwrap_or_default();
        out.sort_by_key(|n| n.to_lowercase());
        out
    }

    pub fn is_up(name: &str) -> bool {
        let sys = Path::new("/sys/class/net").join(name);
        if !sys.exists() {
            return false;
        }
        if fs::read_to_string(sys.join("uevent")).map(|u| u.contains("DEVTYPE=amneziawg")).unwrap_or(false) {
            return true;
        }
        // amneziawg-go (userspace) exposes a UAPI socket instead.
        Path::new(&format!("/run/amneziawg/{name}.sock")).exists()
            || Path::new(&format!("/var/run/amneziawg/{name}.sock")).exists()
    }

    pub fn is_autostart(name: &str) -> bool {
        Path::new("/etc/systemd/system/multi-user.target.wants").join(unit(name)).exists()
    }

    pub fn state_of(&self, name: &str) -> String {
        if let Some(p) = self.pending.lock().unwrap().get(name) {
            return p.to_string();
        }
        if Self::is_up(name) { "active" } else { "inactive" }.to_string()
    }

    fn set_pending(&self, name: &str, state: Option<&'static str>) {
        {
            let mut p = self.pending.lock().unwrap();
            match state {
                Some(s) => {
                    p.insert(name.to_string(), s);
                }
                None => {
                    p.remove(name);
                }
            }
        }
        self.poll();
    }

    pub fn poll(&self) {
        let now: BTreeMap<String, String> = Self::tunnel_names()
            .into_iter()
            .map(|n| {
                let s = format!("{}{}", self.state_of(&n), if Self::is_autostart(&n) { "+auto" } else { "" });
                (n, s)
            })
            .collect();
        let changed: Vec<String> = {
            let mut snap = self.snapshot.lock().unwrap();
            if *snap == now {
                return;
            }
            let changed = now.iter().filter(|(k, v)| snap.get(*k) != Some(v)).map(|(k, _)| k.clone()).collect();
            *snap = now;
            changed
        };
        for name in changed {
            let state = self.state_of(&name);
            self.emit(Event::TunnelStateChanged { name, state, error: String::new() });
        }
        self.emit(Event::TunnelsChanged);
    }

    // -- lifecycle (worker thread only) --------------------------------------

    fn activate(&self, name: &str) -> Result<(), String> {
        if Self::is_up(name) {
            return Ok(());
        }
        let Some(awg_quick) = find_tool("awg-quick") else {
            return Err("awg-quick is not installed (package amneziawg-tools).".into());
        };
        self.cancelled.lock().unwrap().remove(name);
        self.set_pending(name, Some("activating"));
        self.log(format!("[{name}] Activating"));
        let since = now_secs().saturating_sub(1);
        let result = if Self::use_systemd() {
            let systemctl = find_tool("systemctl").expect("checked by use_systemd");
            let out = process::run(&systemctl, &["start", &unit(name)], None, CONNECT_TIMEOUT);
            if out.ok() {
                // Mirror awg-quick's "[#] ip link add ..." trace into our log, like the Windows client.
                for l in self.unit_output(name, since).unwrap_or_default().lines() {
                    self.log(format!("[{name}] {l}"));
                }
                Ok(())
            } else if out.code.is_none() {
                // The unit keeps retrying endpoint resolution forever; stop it.
                process::run(&systemctl, &["stop", &unit(name)], None, Duration::from_secs(60));
                let detail = self.unit_output(name, since).map(|o| format!("\n{o}")).unwrap_or_default();
                Err(format!(
                    "Timed out while connecting. Check that the server is reachable and the endpoint is correct.{detail}"
                ))
            } else {
                Err(self.unit_output(name, since).unwrap_or(out.output))
            }
        } else {
            if let Err(e) = routeguard::prepare(name) {
                self.log(format!("[{name}] route guard: {e}"));
            }
            let out = process::run(&awg_quick, &["up", name], None, CONNECT_TIMEOUT);
            if !out.ok() {
                routeguard::down(name, true);
            }
            if out.ok() {
                for l in out.output.lines() {
                    self.log(format!("[{name}] {l}"));
                }
                // systemd runs this from the awg-quick@ drop-in; here it is our job.
                routeguard::up(name).map_err(|e| {
                    routeguard::down(name, true);
                    process::run(&awg_quick, &["down", name], None, Duration::from_secs(60));
                    format!("Cannot route the tunnel's own traffic around it: {e}")
                })
            } else if out.code.is_none() {
                Err("Timed out while connecting. Check that the server is reachable and the endpoint is correct.".into())
            } else {
                Err(out.output)
            }
        };
        self.set_pending(name, None);
        if self.cancelled.lock().unwrap().remove(name) {
            self.log(format!("[{name}] Activation cancelled"));
            return Ok(());
        }
        match result {
            Ok(()) if Self::is_up(name) => {
                self.log(format!("[{name}] Tunnel is up"));
                Ok(())
            }
            Ok(()) => Err("awg-quick finished, but the interface did not appear.".into()),
            Err(e) => {
                let e = if e.trim().is_empty() { "awg-quick failed".to_string() } else { e };
                for l in e.lines() {
                    self.log(format!("[{name}] {l}"));
                }
                Err(e)
            }
        }
    }

    /// awg-quick's own output for this unit run (errors of a failed start live only there).
    fn unit_output(&self, name: &str, since: u64) -> Option<String> {
        let journalctl = find_tool("journalctl")?;
        let since_arg = format!("--since=@{since}");
        let u = unit(name);
        let out = process::run(
            &journalctl,
            &["-u", &u, &since_arg, "-o", "cat", "--no-pager", "-n", "25"],
            None,
            Duration::from_secs(15),
        );
        let lines: Vec<&str> = out
            .output
            .lines()
            .filter(|l| !l.trim().is_empty())
            // systemd's own job messages all mention the unit; awg-quick's lines don't.
            .filter(|l| !l.contains(".service"))
            .collect();
        (!lines.is_empty()).then(|| lines.join("\n"))
    }

    fn deactivate(&self, name: &str) -> Result<(), String> {
        self.set_pending(name, Some("deactivating"));
        self.log(format!("[{name}] Deactivating"));
        if Self::use_systemd() {
            // Also cancels a start job that is still resolving the endpoint.
            if let Some(systemctl) = find_tool("systemctl") {
                process::run(&systemctl, &["stop", &unit(name)], None, Duration::from_secs(60));
            }
        }
        let mut result = Ok(());
        if Self::is_up(name) {
            // Started by hand (or by an older client): take it down directly.
            match find_tool("awg-quick") {
                Some(q) => {
                    let out = process::run(&q, &["down", name], None, Duration::from_secs(60));
                    if !out.ok() && Self::is_up(name) {
                        self.log(format!("[{name}] {}", out.output));
                        result = Err(if out.output.is_empty() { "awg-quick down failed".into() } else { out.output });
                    }
                }
                None => result = Err("awg-quick is not installed.".into()),
            }
        }
        routeguard::down(name, true);
        self.set_pending(name, None);
        if result.is_ok() {
            self.log(format!("[{name}] Tunnel is down"));
        }
        result
    }

    fn report(&self, name: &str, result: Result<(), String>) {
        let state = self.state_of(name);
        self.emit(Event::TunnelStateChanged { name: name.into(), state, error: result.err().unwrap_or_default() });
    }

    // -- public operations ---------------------------------------------------

    pub fn info() -> Value {
        json!({
            "version": env!("CARGO_PKG_VERSION"),
            "systemd": Self::use_systemd(),
            "kernelModule": kernel_module_state(),
            "userspace": find_tool("amneziawg-go").is_some(),
            "tools": find_tool("awg-quick").is_some(),
            "allowScripts": Self::allow_scripts(),
            "multipleTunnels": Self::multiple_tunnels(),
            "configDir": CONFIG_DIR,
        })
    }

    pub fn list(&self) -> Value {
        Value::Array(
            Self::tunnel_names()
                .into_iter()
                .map(|n| json!({ "name": n, "state": self.state_of(&n), "autostart": Self::is_autostart(&n) }))
                .collect(),
        )
    }

    fn read_config(name: &str) -> Result<String, Error> {
        if !Self::exists(name) {
            return invalid(format!("No such tunnel: {name}"));
        }
        let bytes = fs::read(Self::config_path(name)).or_else(|e| failed(e.to_string()))?;
        if bytes.len() > config::MAX_CONFIG_BYTES {
            return failed("Configuration file is too large");
        }
        Ok(String::from_utf8_lossy(&bytes).into_owned())
    }

    pub fn tunnel(&self, name: &str) -> Result<Value, Error> {
        let text = Self::read_config(name)?;
        let mut out = json!({
            "name": name,
            "state": self.state_of(name),
            "autostart": Self::is_autostart(name),
        });
        match config::parse(&text) {
            Ok(cfg) => {
                if let Value::Object(summary) = cfg.public_summary() {
                    out.as_object_mut().unwrap().extend(summary);
                }
                out["valid"] = json!(true);
                if let (Some(key), Some(awg)) = (cfg.private_key(), find_tool("awg")) {
                    let input = format!("{key}\n");
                    let r = process::run(&awg, &["pubkey"], Some(input.as_bytes()), Duration::from_secs(5));
                    if r.ok() {
                        out["publicKey"] = json!(r.output);
                    }
                }
            }
            Err(e) => {
                out["valid"] = json!(false);
                out["error"] = json!(e.to_string());
            }
        }
        Ok(out)
    }

    pub fn status(&self, name: &str) -> Result<Value, Error> {
        if !config::is_valid_tunnel_name(name) {
            return invalid("Invalid tunnel name");
        }
        let mut out = json!({ "name": name, "state": self.state_of(name), "now": now_secs() });
        if !Self::is_up(name) {
            return Ok(out);
        }
        let Some(awg) = find_tool("awg") else { return Ok(out) };
        let r = process::run(&awg, &["show", name, "dump"], None, Duration::from_secs(5));
        if !r.ok() {
            out["error"] = json!(r.output);
            return Ok(out);
        }
        let mut peers = Vec::new();
        for (i, line) in r.output.lines().enumerate() {
            let f: Vec<&str> = line.split('\t').collect();
            if i == 0 {
                if let Some(port) = f.get(2) {
                    out["listenPort"] = json!(port);
                }
                continue;
            }
            if f.len() < 8 {
                continue;
            }
            peers.push(json!({
                "publicKey": f[0],
                "endpoint": if f[2] == "(none)" { "" } else { f[2] },
                "latestHandshake": f[4].parse::<u64>().unwrap_or(0),
                "rx": f[5].parse::<u64>().unwrap_or(0),
                "tx": f[6].parse::<u64>().unwrap_or(0),
            }));
        }
        out["peers"] = Value::Array(peers);
        Ok(out)
    }

    pub fn config_text(&self, name: &str) -> Result<String, Error> {
        Self::read_config(name)
    }

    pub fn validate(text: &str) -> Value {
        match config::parse(text) {
            Ok(cfg) => json!({ "ok": true, "hasScripts": cfg.has_scripts(), "error": "", "line": 0 }),
            Err(e) => json!({ "ok": false, "hasScripts": false, "error": e.to_string(), "line": e.line }),
        }
    }

    pub fn set_active(self: &Arc<Self>, name: &str, active: bool) -> Result<(), Error> {
        if !Self::exists(name) {
            return invalid(format!("No such tunnel: {name}"));
        }
        let name = name.to_string();
        if !active {
            // Cancel a pending activation right away instead of queueing behind it.
            if self.pending.lock().unwrap().get(&name) == Some(&"activating") && Self::use_systemd() {
                self.cancelled.lock().unwrap().insert(name.clone());
                if let Some(systemctl) = find_tool("systemctl") {
                    let u = unit(&name);
                    thread::spawn(move || {
                        process::run(&systemctl, &["stop", &u], None, Duration::from_secs(60));
                    });
                }
            }
            self.enqueue(Box::new(move |s: &Service| {
                let r = s.deactivate(&name);
                s.report(&name, r);
            }));
            return Ok(());
        }
        self.enqueue(Box::new(move |s: &Service| {
            // Like the Windows client: one tunnel at a time unless configured otherwise.
            if !Self::multiple_tunnels() {
                for other in Self::tunnel_names().into_iter().filter(|n| *n != name && Self::is_up(n)) {
                    let r = s.deactivate(&other);
                    s.report(&other, r);
                }
            }
            let r = s.activate(&name);
            s.report(&name, r);
        }));
        Ok(())
    }

    pub fn save(&self, old_name: &str, new_name: &str, text: &str) -> Result<(), Error> {
        if !config::is_valid_tunnel_name(new_name) {
            return invalid(format!(
                "Invalid name \"{new_name}\": use up to 15 characters a-z, A-Z, 0-9, _ = + . -"
            ));
        }
        let creating = old_name.is_empty();
        let renaming = !creating && old_name != new_name;
        if !creating && !Self::exists(old_name) {
            return invalid(format!("No such tunnel: {old_name}"));
        }
        let cfg = config::parse(text).map_err(|e| Error { kind: ErrorKind::Invalid, message: e.to_string() })?;
        if cfg.has_scripts() && !Self::allow_scripts() {
            return invalid(format!(
                "PreUp/PostUp/PreDown/PostDown scripts run as root and are disabled. Remove them, or set \
                 AllowScripts=true in {SETTINGS_FILE}."
            ));
        }
        if (creating || renaming) && Self::config_path(new_name).exists() {
            return invalid(format!("A tunnel named \"{new_name}\" already exists."));
        }
        if (creating || renaming) && Path::new("/sys/class/net").join(new_name).exists() {
            return invalid(format!("A network interface named \"{new_name}\" already exists."));
        }
        if renaming && Self::is_up(old_name) {
            return failed("Deactivate the tunnel before renaming it.");
        }

        let mut data = text.to_string();
        if !data.ends_with('\n') {
            data.push('\n');
        }
        write_atomic(&Self::config_path(new_name), data.as_bytes())
            .or_else(|e| failed(format!("Could not write {}: {e}", Self::config_path(new_name).display())))?;
        self.log(format!("[{new_name}] Configuration {}", if creating { "imported" } else { "saved" }));

        if renaming {
            let was_auto = Self::is_autostart(old_name);
            let _ = fs::remove_file(Self::config_path(old_name));
            self.log(format!("[{old_name}] Renamed to {new_name}"));
            if was_auto && Self::use_systemd() {
                if let Some(systemctl) = find_tool("systemctl") {
                    process::run(&systemctl, &["disable", &unit(old_name)], None, Duration::from_secs(30));
                    process::run(&systemctl, &["enable", &unit(new_name)], None, Duration::from_secs(30));
                }
            }
        } else if !creating && Self::is_up(new_name) {
            // Editing a connected tunnel restarts it, as on Windows.
            let name = new_name.to_string();
            self.enqueue(Box::new(move |s: &Service| {
                let r = s.deactivate(&name).and_then(|_| s.activate(&name));
                s.report(&name, r);
            }));
        }
        self.poll();
        Ok(())
    }

    /// Blocks until the tunnel is down and its file is gone.
    pub fn remove(&self, name: &str) -> Result<(), Error> {
        if !Self::exists(name) {
            return invalid(format!("No such tunnel: {name}"));
        }
        let (tx, rx) = channel();
        let n = name.to_string();
        self.enqueue(Box::new(move |s: &Service| {
            if Self::is_up(&n) || s.pending.lock().unwrap().contains_key(&n) {
                let _ = s.deactivate(&n);
            }
            if Self::is_autostart(&n) {
                if let Some(systemctl) = find_tool("systemctl") {
                    process::run(&systemctl, &["disable", &unit(&n)], None, Duration::from_secs(30));
                }
            }
            let r = fs::remove_file(Self::config_path(&n)).map_err(|e| e.to_string());
            if r.is_ok() {
                s.log(format!("[{n}] Tunnel removed"));
            }
            s.poll();
            let _ = tx.send(r);
        }));
        match rx.recv() {
            Ok(Ok(())) => Ok(()),
            Ok(Err(e)) => failed(format!("Could not delete the tunnel: {e}")),
            Err(_) => failed("The daemon is shutting down"),
        }
    }

    pub fn set_autostart(&self, name: &str, enabled: bool) -> Result<(), Error> {
        if !Self::exists(name) {
            return invalid(format!("No such tunnel: {name}"));
        }
        if !Self::use_systemd() {
            return failed("Starting tunnels at boot requires systemd.");
        }
        let systemctl = find_tool("systemctl").expect("checked by use_systemd");
        let out = process::run(
            &systemctl,
            &[if enabled { "enable" } else { "disable" }, &unit(name)],
            None,
            Duration::from_secs(30),
        );
        if !out.ok() {
            return failed(out.output);
        }
        self.log(format!("[{name}] Start at boot {}", if enabled { "enabled" } else { "disabled" }));
        self.poll();
        Ok(())
    }
}

/// Writes `data` with mode 0600 next to `path`, fsyncs, then renames over it.
fn write_atomic(path: &Path, data: &[u8]) -> std::io::Result<()> {
    let dir = path.parent().unwrap_or(Path::new("/"));
    let tmp = dir.join(format!(
        ".{}.tmp-{}",
        path.file_name().and_then(|n| n.to_str()).unwrap_or("tunnel"),
        std::process::id()
    ));
    let result = (|| {
        let mut f = fs::OpenOptions::new().write(true).create_new(true).mode(0o600).open(&tmp)?;
        f.write_all(data)?;
        f.sync_all()?;
        fs::rename(&tmp, path)?;
        fs::File::open(dir)?.sync_all()
    })();
    if result.is_err() {
        let _ = fs::remove_file(&tmp);
    }
    result
}
