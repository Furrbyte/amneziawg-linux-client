// SPDX-License-Identifier: MIT OR Apache-2.0
//! furrbyte-awgd — privileged backend of the Furrbyte AmneziaWG client.
//!
//! Owns /etc/amnezia/amneziawg, validates configs, and starts/stops tunnels via
//! awg-quick (through systemd's awg-quick@.service when available). Every client
//! request is authorized with polkit; see data/org.furrbyte.amneziawg.policy.

mod config;
mod polkit;
mod process;
mod routeguard;
mod server;
mod service;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    match args.get(1).map(String::as_str) {
        Some("--version") => {
            println!("furrbyte-awgd {}", env!("CARGO_PKG_VERSION"));
            return;
        }
        Some("--help") | Some("-h") => {
            println!(
                "furrbyte-awgd {}\nPrivileged AmneziaWG tunnel service. Started by systemd (furrbyte-awgd.socket);\n\
                 listens on {} and authorizes every request with polkit.",
                env!("CARGO_PKG_VERSION"),
                server::SOCKET_PATH
            );
            return;
        }
        Some("--route-guard") => {
            // SAFETY: geteuid has no preconditions.
            if unsafe { libc::geteuid() } != 0 {
                eprintln!("--route-guard must run as root.");
                std::process::exit(1);
            }
            std::process::exit(routeguard::main(&args[2..]));
        }
        Some(other) => {
            eprintln!("unknown argument: {other}");
            std::process::exit(2);
        }
        None => {}
    }
    // SAFETY: geteuid has no preconditions.
    if unsafe { libc::geteuid() } != 0 {
        eprintln!("furrbyte-awgd must run as root.");
        std::process::exit(1);
    }
    // Config files are secrets; anything we create stays private by default.
    // SAFETY: umask has no preconditions.
    unsafe { libc::umask(0o077) };

    let listener = match server::listener() {
        Ok(l) => l,
        Err(e) => {
            eprintln!("cannot listen on {}: {e}", server::SOCKET_PATH);
            std::process::exit(1);
        }
    };
    let svc = service::Service::new();
    server::serve(listener, svc);
}
