// SPDX-License-Identifier: MIT OR Apache-2.0
//! Authorization of socket peers through polkit's `pkcheck(1)`.
//!
//! The peer is identified by SO_PEERCRED (pid/uid, filled in by the kernel) plus
//! the process start time, which is what polkit uses to defeat PID reuse.

use crate::process;
use std::os::fd::AsRawFd;
use std::os::unix::net::UnixStream;
use std::time::Duration;

pub const VIEW: &str = "org.furrbyte.amneziawg.view";
pub const TOGGLE: &str = "org.furrbyte.amneziawg.toggle";
pub const MANAGE: &str = "org.furrbyte.amneziawg.manage";

#[derive(Debug, Clone, Copy)]
pub struct Peer {
    pub pid: u32,
    pub uid: u32,
}

pub fn peer_of(stream: &UnixStream) -> std::io::Result<Peer> {
    let mut cred = libc::ucred { pid: 0, uid: 0, gid: 0 };
    let mut len = std::mem::size_of::<libc::ucred>() as libc::socklen_t;
    // SAFETY: getsockopt writes at most `len` bytes into the properly sized `cred`.
    let rc = unsafe {
        libc::getsockopt(
            stream.as_raw_fd(),
            libc::SOL_SOCKET,
            libc::SO_PEERCRED,
            (&mut cred as *mut libc::ucred).cast(),
            &mut len,
        )
    };
    if rc != 0 {
        return Err(std::io::Error::last_os_error());
    }
    Ok(Peer { pid: cred.pid as u32, uid: cred.uid })
}

fn start_time(pid: u32) -> Option<u64> {
    let stat = std::fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
    // comm may contain spaces and parentheses: fields resume after the last ')'.
    let rest = &stat[stat.rfind(')')? + 2..];
    // rest starts at field 3 (state); starttime is field 22.
    rest.split_whitespace().nth(22 - 3)?.parse().ok()
}

#[derive(Debug)]
pub enum Denied {
    NotAuthorized,
    Cancelled,
    NoAgent,
    Error(String),
}

impl std::fmt::Display for Denied {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Denied::NotAuthorized => f.write_str("Not authorized."),
            Denied::Cancelled => f.write_str("Authentication was cancelled."),
            Denied::NoAgent => f.write_str("Authentication is required, but no polkit agent is running."),
            Denied::Error(e) => write!(f, "polkit check failed: {e}"),
        }
    }
}

/// Blocks until polkit answers (an interactive check waits for the password dialog).
pub fn authorize(peer: Peer, action: &str, interactive: bool) -> Result<(), Denied> {
    if peer.uid == 0 {
        return Ok(());
    }
    let start = start_time(peer.pid).ok_or_else(|| Denied::Error("peer process vanished".into()))?;
    let subject = format!("{},{},{}", peer.pid, start, peer.uid);
    let mut args = vec!["--action-id", action, "--process", subject.as_str()];
    if interactive {
        args.push("--allow-user-interaction");
    }
    let Some(pkcheck) = process::find_tool("pkcheck") else {
        return Err(Denied::Error("pkcheck is not installed".into()));
    };
    let out = process::run(&pkcheck, &args, None, Duration::from_secs(300));
    match out.code {
        Some(0) => Ok(()),
        Some(1) => Err(Denied::NotAuthorized),
        Some(2) => Err(Denied::NoAgent),
        Some(3) => Err(Denied::Cancelled),
        _ => Err(Denied::Error(out.output)),
    }
}
