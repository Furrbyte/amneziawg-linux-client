// SPDX-License-Identifier: MIT OR Apache-2.0
//! Running helper programs (awg, awg-quick, systemctl, journalctl, pkcheck)
//! without a shell, with a clean environment and a hard timeout.

use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

/// Our resolvconf shim directory goes first; the shim defers to a real resolvconf.
pub const LIBEXEC_DIR: &str = match option_env!("FURRBYTE_AWG_LIBEXECDIR") {
    Some(d) => d,
    None => "/usr/libexec/furrbyte-amneziawg",
};

pub fn search_path() -> String {
    format!("{LIBEXEC_DIR}:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin")
}

pub fn find_tool(name: &str) -> Option<PathBuf> {
    search_path()
        .split(':')
        .map(|d| Path::new(d).join(name))
        .find(|p| p.is_file() && is_executable(p))
}

fn is_executable(p: &Path) -> bool {
    use std::os::unix::fs::PermissionsExt;
    p.metadata().map(|m| m.permissions().mode() & 0o111 != 0).unwrap_or(false)
}

pub struct Output {
    /// None when the program could not be started, was killed or timed out.
    pub code: Option<i32>,
    /// stdout followed by stderr, trimmed.
    pub output: String,
}

impl Output {
    pub fn ok(&self) -> bool {
        self.code == Some(0)
    }
}

pub fn run(program: &Path, args: &[&str], stdin: Option<&[u8]>, timeout: Duration) -> Output {
    let mut cmd = Command::new(program);
    cmd.args(args)
        .env_clear()
        .env("PATH", search_path())
        .env("LC_ALL", "C.UTF-8")
        .env("SYSTEMD_COLORS", "0")
        .env("SYSTEMD_PAGER", "")
        // Only used when awg-quick runs directly (no systemd): don't retry DNS forever.
        .env("WG_ENDPOINT_RESOLUTION_RETRIES", "5")
        .stdin(if stdin.is_some() { Stdio::piped() } else { Stdio::null() })
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let mut child = match cmd.spawn() {
        Ok(c) => c,
        Err(e) => return Output { code: None, output: format!("Unable to run {}: {e}", program.display()) },
    };
    if let (Some(data), Some(mut pipe)) = (stdin, child.stdin.take()) {
        let _ = pipe.write_all(data);
    }
    let mut so = child.stdout.take().expect("piped");
    let mut se = child.stderr.take().expect("piped");
    let t_out = thread::spawn(move || {
        let mut s = String::new();
        let _ = so.read_to_string(&mut s);
        s
    });
    let t_err = thread::spawn(move || {
        let mut s = String::new();
        let _ = se.read_to_string(&mut s);
        s
    });
    let deadline = Instant::now() + timeout;
    let code = loop {
        match child.try_wait() {
            Ok(Some(status)) => break status.code(),
            Ok(None) if Instant::now() >= deadline => {
                let _ = child.kill();
                let _ = child.wait();
                break None;
            }
            Ok(None) => thread::sleep(Duration::from_millis(40)),
            Err(_) => break None,
        }
    };
    let mut output = t_out.join().unwrap_or_default();
    let err = t_err.join().unwrap_or_default();
    if !err.trim().is_empty() {
        if !output.trim().is_empty() {
            output.push('\n');
        }
        output.push_str(&err);
    }
    Output { code, output: output.trim().to_string() }
}
