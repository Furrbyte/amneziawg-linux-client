// SPDX-License-Identifier: MIT OR Apache-2.0
//! Local socket API: newline-delimited JSON over a Unix stream socket.
//!
//! Request:  {"id": 1, "method": "ListTunnels", "params": {...}, "interactive": false}
//! Response: {"id": 1, "ok": true, "result": ...} | {"id": 1, "ok": false, "code": "...", "error": "..."}
//! Event:    {"event": "TunnelStateChanged", ...}   (after a successful "Subscribe")

use crate::polkit::{self, Peer};
use crate::service::{ErrorKind, Event, Service};
use serde_json::{json, Value};
use std::io::{BufRead, BufReader, Read, Write};
use std::os::fd::FromRawFd;
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::{UnixListener, UnixStream};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

pub const SOCKET_PATH: &str = "/run/furrbyte-amneziawg.sock";
const MAX_LINE: u64 = 1024 * 1024;
const MAX_INFLIGHT: usize = 16;
const VIEW_CACHE: Duration = Duration::from_secs(60);

/// Takes the socket from systemd (furrbyte-awgd.socket) or binds it ourselves.
pub fn listener() -> std::io::Result<UnixListener> {
    let pid_matches = std::env::var("LISTEN_PID").ok().and_then(|p| p.parse::<u32>().ok()) == Some(std::process::id());
    let fds = std::env::var("LISTEN_FDS").ok().and_then(|n| n.parse::<i32>().ok()).unwrap_or(0);
    if pid_matches && fds >= 1 {
        std::env::remove_var("LISTEN_PID");
        std::env::remove_var("LISTEN_FDS");
        // SAFETY: systemd passes the listening socket as fd 3 (SD_LISTEN_FDS_START).
        return Ok(unsafe { UnixListener::from_raw_fd(3) });
    }
    let _ = std::fs::remove_file(SOCKET_PATH);
    let l = UnixListener::bind(SOCKET_PATH)?;
    // Anyone may connect; every request is authorized through polkit.
    std::fs::set_permissions(SOCKET_PATH, std::fs::Permissions::from_mode(0o666))?;
    Ok(l)
}

pub fn serve(listener: UnixListener, svc: Arc<Service>) {
    for stream in listener.incoming() {
        match stream {
            Ok(s) => {
                let svc = Arc::clone(&svc);
                thread::spawn(move || handle_client(s, svc));
            }
            Err(e) => {
                eprintln!("accept failed: {e}");
                thread::sleep(Duration::from_millis(200));
            }
        }
    }
}

struct Client {
    peer: Peer,
    writer: Mutex<UnixStream>,
    inflight: AtomicUsize,
    view_ok_until: Mutex<Option<Instant>>,
}

impl Client {
    fn send(&self, v: &Value) -> bool {
        let mut line = v.to_string();
        line.push('\n');
        self.writer.lock().unwrap().write_all(line.as_bytes()).is_ok()
    }

    fn authorize(&self, action: &str, interactive: bool) -> Result<(), String> {
        if action == polkit::VIEW {
            if let Some(t) = *self.view_ok_until.lock().unwrap() {
                if Instant::now() < t {
                    return Ok(());
                }
            }
        }
        polkit::authorize(self.peer, action, interactive).map_err(|e| e.to_string())?;
        if action == polkit::VIEW {
            *self.view_ok_until.lock().unwrap() = Some(Instant::now() + VIEW_CACHE);
        }
        Ok(())
    }
}

fn handle_client(stream: UnixStream, svc: Arc<Service>) {
    let Ok(peer) = polkit::peer_of(&stream) else { return };
    let Ok(writer) = stream.try_clone() else { return };
    let client = Arc::new(Client {
        peer,
        writer: Mutex::new(writer),
        inflight: AtomicUsize::new(0),
        view_ok_until: Mutex::new(None),
    });
    let mut reader = BufReader::new(stream);
    loop {
        let mut buf = Vec::new();
        match (&mut reader).take(MAX_LINE + 1).read_until(b'\n', &mut buf) {
            Ok(0) | Err(_) => return,
            Ok(_) if buf.len() as u64 > MAX_LINE => return, // abusive peer
            Ok(_) => {}
        }
        let Ok(req) = serde_json::from_slice::<Value>(&buf) else {
            client.send(&json!({ "id": null, "ok": false, "code": "Invalid", "error": "malformed request" }));
            continue;
        };
        if client.inflight.load(Ordering::SeqCst) >= MAX_INFLIGHT {
            client.send(&json!({ "id": req["id"], "ok": false, "code": "Failed", "error": "too many requests" }));
            continue;
        }
        client.inflight.fetch_add(1, Ordering::SeqCst);
        let (client, svc) = (Arc::clone(&client), Arc::clone(&svc));
        thread::spawn(move || {
            let id = req["id"].clone();
            let reply = match dispatch(&req, &client, &svc) {
                Ok(result) => json!({ "id": id, "ok": true, "result": result }),
                Err((code, error)) => json!({ "id": id, "ok": false, "code": code, "error": error }),
            };
            client.send(&reply);
            client.inflight.fetch_sub(1, Ordering::SeqCst);
        });
    }
}

type Reply = Result<Value, (&'static str, String)>;

fn str_param<'a>(req: &'a Value, key: &str) -> Result<&'a str, (&'static str, String)> {
    req["params"][key].as_str().ok_or(("Invalid", format!("missing parameter \"{key}\"")))
}

fn bool_param(req: &Value, key: &str) -> Result<bool, (&'static str, String)> {
    req["params"][key].as_bool().ok_or(("Invalid", format!("missing parameter \"{key}\"")))
}

fn dispatch(req: &Value, client: &Arc<Client>, svc: &Arc<Service>) -> Reply {
    let method = req["method"].as_str().unwrap_or("");
    let interactive = req["interactive"].as_bool().unwrap_or(false);
    let action = match method {
        "Ping" => return Ok(json!({ "version": env!("CARGO_PKG_VERSION") })),
        "GetInfo" | "ListTunnels" | "GetTunnel" | "GetStatus" | "GetLog" | "Validate" | "Subscribe" => polkit::VIEW,
        "SetTunnelActive" => polkit::TOGGLE,
        "GetTunnelConfig" | "SaveTunnel" | "RemoveTunnel" | "SetAutostart" => polkit::MANAGE,
        _ => return Err(("Invalid", format!("unknown method \"{method}\""))),
    };
    if let Err(why) = client.authorize(action, interactive) {
        if action != polkit::VIEW {
            svc.log(format!("Denied {method} for uid {} (pid {}): {why}", client.peer.uid, client.peer.pid));
        }
        return Err(("NotAuthorized", why));
    }
    let map = |r: Result<Value, crate::service::Error>| {
        r.map_err(|e| (if e.kind == ErrorKind::Invalid { "Invalid" } else { "Failed" }, e.message))
    };
    match method {
        "GetInfo" => Ok(Service::info()),
        "ListTunnels" => Ok(svc.list()),
        "GetTunnel" => map(svc.tunnel(str_param(req, "name")?)),
        "GetStatus" => map(svc.status(str_param(req, "name")?)),
        "GetLog" => Ok(json!(svc.log_text())),
        "Validate" => Ok(Service::validate(str_param(req, "config")?)),
        "Subscribe" => {
            let rx = svc.subscribe();
            let client = Arc::clone(client);
            thread::spawn(move || {
                for e in rx {
                    let v = match e {
                        Event::TunnelsChanged => json!({ "event": "TunnelsChanged" }),
                        Event::TunnelStateChanged { name, state, error } => {
                            json!({ "event": "TunnelStateChanged", "name": name, "state": state, "error": error })
                        }
                        Event::LogAppended(line) => json!({ "event": "LogAppended", "line": line }),
                    };
                    if !client.send(&v) {
                        return; // client went away; dropping rx unsubscribes
                    }
                }
            });
            Ok(json!(true))
        }
        "SetTunnelActive" => {
            map(svc.set_active(str_param(req, "name")?, bool_param(req, "active")?).map(|_| json!(true)))
        }
        "GetTunnelConfig" => map(svc.config_text(str_param(req, "name")?).map(Value::String)),
        "SaveTunnel" => map(
            svc.save(
                req["params"]["oldName"].as_str().unwrap_or(""),
                str_param(req, "newName")?,
                str_param(req, "config")?,
            )
            .map(|_| json!(true)),
        ),
        "RemoveTunnel" => map(svc.remove(str_param(req, "name")?).map(|_| json!(true))),
        "SetAutostart" => {
            map(svc.set_autostart(str_param(req, "name")?, bool_param(req, "enabled")?).map(|_| json!(true)))
        }
        _ => unreachable!(),
    }
}
