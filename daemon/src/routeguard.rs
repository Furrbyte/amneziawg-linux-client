// SPDX-License-Identifier: MIT OR Apache-2.0
//! Keeps the encrypted traffic of a tunnel out of the tunnel itself.
//!
//! awg-quick only protects against routing loops when AllowedIPs contains a /0:
//! then it moves the default route into a separate table and lets packets that
//! carry the tunnel's fwmark bypass it. Configs written for Windows often use
//! `0.0.0.0/1, 128.0.0.0/1` (or a list that excludes LAN ranges) instead, and
//! awg-quick installs those routes into the main table. When such a route also
//! covers the server's address, every encrypted packet is routed back into the
//! interface. The AmneziaWG kernel module (unlike upstream WireGuard) has no
//! loop check, so it re-encrypts the packet forever: gigabytes "sent", nothing
//! received.
//!
//! The Windows client avoids this by binding its socket to the physical
//! interface. On Linux we do what awg-quick does for /0, but for the routes of
//! the affected address family: they go into table <fwmark>, unmarked traffic
//! looks there (after main without its default route), and the tunnel's own
//! marked UDP packets keep using the main table.
//!
//! Runs as `furrbyte-awgd --route-guard prepare|up|down <name>` from the
//! awg-quick@ drop-in (ExecStartPre/ExecStartPost/ExecStopPost), or from the
//! daemon when it drives awg-quick directly.

use crate::config;
use crate::process::{self, find_tool};
use std::fs;
use std::net::IpAddr;
use std::path::{Path, PathBuf};
use std::time::Duration;

const STATE_DIR: &str = "/run/furrbyte-amneziawg/route-guard";
const FIRST_TABLE: u32 = 51820;
const TIMEOUT: Duration = Duration::from_secs(15);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Cidr {
    pub addr: IpAddr,
    pub prefix: u8,
}

impl Cidr {
    pub fn parse(s: &str) -> Option<Cidr> {
        let (a, p) = s.trim().split_once('/')?;
        let addr: IpAddr = a.parse().ok()?;
        let prefix: u8 = p.parse().ok()?;
        let max = if addr.is_ipv4() { 32 } else { 128 };
        (prefix <= max).then_some(Cidr { addr, prefix })
    }

    pub fn contains(&self, ip: IpAddr) -> bool {
        match (self.addr, ip) {
            (IpAddr::V4(net), IpAddr::V4(ip)) => {
                let mask = if self.prefix == 0 { 0 } else { u32::MAX << (32 - self.prefix) };
                u32::from(net) & mask == u32::from(ip) & mask
            }
            (IpAddr::V6(net), IpAddr::V6(ip)) => {
                let mask = if self.prefix == 0 { 0 } else { u128::MAX << (128 - self.prefix) };
                u128::from(net) & mask == u128::from(ip) & mask
            }
            _ => false,
        }
    }

    fn family(&self) -> Family {
        if self.addr.is_ipv4() {
            Family::V4
        } else {
            Family::V6
        }
    }
}

impl std::fmt::Display for Cidr {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}/{}", self.addr, self.prefix)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Family {
    V4,
    V6,
}

impl Family {
    fn flag(self) -> &'static str {
        match self {
            Family::V4 => "-4",
            Family::V6 => "-6",
        }
    }
    fn nft(self) -> &'static str {
        match self {
            Family::V4 => "ip",
            Family::V6 => "ip6",
        }
    }
    fn of(ip: IpAddr) -> Family {
        if ip.is_ipv4() {
            Family::V4
        } else {
            Family::V6
        }
    }
    fn parse(s: &str) -> Option<Family> {
        match s {
            "4" => Some(Family::V4),
            "6" => Some(Family::V6),
            _ => None,
        }
    }
    fn tag(self) -> &'static str {
        match self {
            Family::V4 => "4",
            Family::V6 => "6",
        }
    }
}

/// Endpoint IPs from `awg show <if> endpoints` ("<key>\t1.2.3.4:51820", "[v6]:port" or "(none)").
pub fn parse_endpoints(text: &str) -> Vec<IpAddr> {
    text.lines()
        .filter_map(|l| l.split('\t').nth(1))
        .filter_map(|ep| {
            let host = ep.trim().rsplit_once(':')?.0;
            host.trim_start_matches('[').trim_end_matches(']').parse().ok()
        })
        .collect()
}

/// Every prefix from `awg show <if> allowed-ips` ("<key>\t10.0.0.0/8 ::/0" or "(none)").
pub fn parse_allowed_ips(text: &str) -> Vec<Cidr> {
    text.lines()
        .filter_map(|l| l.split_once('\t').map(|(_, v)| v))
        .flat_map(|v| v.split_whitespace())
        .filter_map(Cidr::parse)
        .collect()
}

/// Address families whose tunnel routes would capture one of the endpoints.
/// A family that has a /0 is left alone: awg-quick already routes it by fwmark.
pub fn looping_families(allowed: &[Cidr], endpoints: &[IpAddr]) -> Vec<(Family, IpAddr, Cidr)> {
    let mut out = Vec::new();
    for family in [Family::V4, Family::V6] {
        let routes: Vec<&Cidr> = allowed.iter().filter(|c| c.family() == family).collect();
        if routes.iter().any(|c| c.prefix == 0) {
            continue;
        }
        let hit = endpoints
            .iter()
            .filter(|ip| Family::of(**ip) == family)
            .find_map(|ip| routes.iter().find(|c| c.contains(*ip)).map(|c| (*ip, **c)));
        if let Some((ip, cidr)) = hit {
            out.push((family, ip, cidr));
        }
    }
    out
}

/// "off", "0xca6c" or "51820".
pub fn parse_fwmark(s: &str) -> Option<u32> {
    let s = s.trim();
    let v = match s.strip_prefix("0x") {
        Some(hex) => u32::from_str_radix(hex, 16).ok()?,
        None => s.parse().ok()?,
    };
    (v != 0).then_some(v)
}

struct Runner {
    quiet: bool,
}

impl Runner {
    /// Runs a tool and echoes it awg-quick style, so the line shows up in the unit's journal.
    fn cmd(&self, tool: &str, args: &[&str], stdin: Option<&str>) -> process::Output {
        if !self.quiet {
            println!("[#] {tool} {}", args.join(" "));
        }
        match find_tool(tool) {
            Some(p) => process::run(&p, args, stdin.map(str::as_bytes), TIMEOUT),
            None => process::Output { code: None, output: format!("{tool} is not installed") },
        }
    }

    /// Output of a successful read-only command; empty on failure (e.g. "table does not exist").
    fn query(&self, tool: &str, args: &[&str]) -> String {
        let out = Runner { quiet: true }.cmd(tool, args, None);
        if out.ok() {
            out.output
        } else {
            String::new()
        }
    }
}

fn state_path(name: &str) -> PathBuf {
    Path::new(STATE_DIR).join(name)
}

/// Table setting from the tunnel's config file: None = auto.
fn configured_table(name: &str) -> Option<String> {
    let path = Path::new(crate::service::CONFIG_DIR).join(format!("{name}.conf"));
    let text = fs::read_to_string(path).ok()?;
    let cfg = config::parse(&text).ok()?;
    let t = cfg.interface()?.value("Table")?.trim().to_string();
    (!t.eq_ignore_ascii_case("auto")).then_some(t)
}

fn interface_exists(name: &str) -> bool {
    Path::new("/sys/class/net").join(name).exists()
}

#[derive(Debug, Default)]
struct State {
    table: Option<u32>,
    /// Families whose routes we moved into `table` (rules + nft table to remove on down).
    families: Vec<Family>,
    /// Host routes to the server installed by `prepare`, live until `up` finishes.
    temp: Vec<IpAddr>,
}

impl State {
    fn load(name: &str) -> State {
        let mut st = State::default();
        for l in fs::read_to_string(state_path(name)).unwrap_or_default().lines() {
            match l.split_once('=') {
                Some(("table", v)) => st.table = v.trim().parse().ok(),
                Some(("families", v)) => st.families = v.split_whitespace().filter_map(Family::parse).collect(),
                Some(("temp", v)) => st.temp = v.split_whitespace().filter_map(|a| a.parse().ok()).collect(),
                _ => {}
            }
        }
        st
    }

    fn save(&self, name: &str) -> Result<(), String> {
        if self.table.is_none() {
            let _ = fs::remove_file(state_path(name));
            return Ok(());
        }
        let _ = fs::create_dir_all(STATE_DIR);
        let fam: Vec<&str> = self.families.iter().map(|f| f.tag()).collect();
        let temp: Vec<String> = self.temp.iter().map(|a| a.to_string()).collect();
        let text = format!(
            "table={}\nfamilies={}\ntemp={}\n",
            self.table.unwrap_or_default(),
            fam.join(" "),
            temp.join(" ")
        );
        fs::write(state_path(name), text).map_err(|e| format!("cannot write {}: {e}", state_path(name).display()))
    }
}

fn free_table(r: &Runner) -> u32 {
    let in_use =
        |t: u32| ["-4", "-6"].iter().any(|f| !r.query("ip", &[f, "route", "show", "table", &t.to_string()]).is_empty());
    let mut t = FIRST_TABLE;
    while in_use(t) {
        t += 1;
    }
    t
}

fn host(ip: IpAddr) -> String {
    format!("{ip}/{}", if ip.is_ipv4() { 32 } else { 128 })
}

/// Resolves "host:port" / "[v6]:port" like awg would, giving up after a few seconds.
fn resolve(endpoint: &str) -> Vec<IpAddr> {
    use std::net::ToSocketAddrs;
    let Some((h, p)) = endpoint.trim().rsplit_once(':') else { return Vec::new() };
    let h = h.trim_start_matches('[').trim_end_matches(']').to_string();
    if let Ok(ip) = h.parse::<IpAddr>() {
        return vec![ip];
    }
    let Ok(port) = p.parse::<u16>() else { return Vec::new() };
    let (tx, rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        let _ = tx.send((h.as_str(), port).to_socket_addrs().map(|a| a.map(|s| s.ip()).collect::<Vec<_>>()));
    });
    rx.recv_timeout(Duration::from_secs(5)).ok().and_then(Result::ok).unwrap_or_default()
}

/// Removes the temporary host routes of `prepare`.
fn drop_temp(r: &Runner, st: &mut State) {
    if let Some(table) = st.table {
        let tbl = table.to_string();
        for ip in st.temp.drain(..) {
            let f = Family::of(ip).flag();
            let h = host(ip);
            r.cmd("ip", &[f, "rule", "delete", "to", &h, "table", &tbl], None);
            r.cmd("ip", &[f, "route", "delete", &h, "table", &tbl], None);
        }
    }
}

/// Before awg-quick up (ExecStartPre): if the config's routes will capture the
/// server, pin the current path to it now. Otherwise packets sent between
/// awg-quick adding its routes and `up` moving them would already loop.
pub fn prepare(name: &str) -> Result<(), String> {
    if !config::is_valid_tunnel_name(name) {
        return Err(format!("invalid tunnel name: {name}"));
    }
    let r = Runner { quiet: false };
    // Leftovers of a crash or a previous run.
    let mut old = State::load(name);
    drop_temp(&r, &mut old);
    let _ = fs::remove_file(state_path(name));

    let path = Path::new(crate::service::CONFIG_DIR).join(format!("{name}.conf"));
    let Ok(cfg) = fs::read_to_string(path).map_err(|_| ()).and_then(|t| config::parse(&t).map_err(|_| ())) else {
        return Ok(()); // awg-quick reports config problems itself.
    };
    if cfg.interface().and_then(|i| i.value("Table")).is_some_and(|t| !t.trim().eq_ignore_ascii_case("auto")) {
        return Ok(());
    }
    let mut allowed = Vec::new();
    let mut endpoints = Vec::new();
    for peer in cfg.peers() {
        if let Some(a) = peer.value("AllowedIPs") {
            allowed.extend(a.split(',').filter_map(Cidr::parse));
        }
        if let Some(e) = peer.value("Endpoint") {
            endpoints.extend(resolve(e));
        }
    }
    let loops = looping_families(&allowed, &endpoints);
    if loops.is_empty() {
        return Ok(());
    }
    let table = free_table(&r);
    let tbl = table.to_string();
    let mut st = State { table: Some(table), ..State::default() };
    for ip in endpoints.iter().filter(|ip| loops.iter().any(|(f, _, _)| *f == Family::of(**ip))) {
        let f = Family::of(*ip).flag();
        let route = r.query("ip", &[f, "route", "get", &ip.to_string()]);
        let words: Vec<&str> = route.split_whitespace().collect();
        let after = |k: &str| words.iter().position(|w| *w == k).and_then(|i| words.get(i + 1)).copied();
        let Some(dev) = after("dev") else { continue };
        let h = host(*ip);
        let mut add = vec![f, "route", "replace", &h];
        if let Some(gw) = after("via") {
            add.extend(["via", gw]);
        }
        add.extend(["dev", dev, "table", &tbl]);
        if r.cmd("ip", &add, None).ok() && r.cmd("ip", &[f, "rule", "add", "to", &h, "table", &tbl], None).ok() {
            st.temp.push(*ip);
        }
    }
    st.save(name)
}

/// Called after awg-quick up; prints what it does in awg-quick's "[#] cmd" style.
pub fn up(name: &str) -> Result<(), String> {
    if !config::is_valid_tunnel_name(name) {
        return Err(format!("invalid tunnel name: {name}"));
    }
    if !interface_exists(name) {
        return Err(format!("interface {name} does not exist"));
    }
    if configured_table(name).is_some() {
        // Table = off / <number>: the admin manages routing themselves.
        return Ok(());
    }
    let r = Runner { quiet: false };
    let mut st = State::load(name);
    let allowed = parse_allowed_ips(&r.query("awg", &["show", name, "allowed-ips"]));
    let endpoints = parse_endpoints(&r.query("awg", &["show", name, "endpoints"]));
    let loops = looping_families(&allowed, &endpoints);
    if loops.is_empty() {
        drop_temp(&r, &mut st);
        st.table = None;
        return st.save(name);
    }

    let table = match parse_fwmark(&r.query("awg", &["show", name, "fwmark"])) {
        Some(t) => t,
        None => {
            let t = st.table.unwrap_or_else(|| free_table(&r));
            let out = r.cmd("awg", &["set", name, "fwmark", &t.to_string()], None);
            if !out.ok() {
                return Err(format!("cannot set fwmark: {}", out.output));
            }
            t
        }
    };
    let tbl = table.to_string();
    if st.table.is_some_and(|t| t != table) {
        // The config brought its own FwMark: the temporary routes live elsewhere.
        drop_temp(&r, &mut st);
    }
    st.table = Some(table);
    st.families = loops.iter().map(|(f, _, _)| *f).collect();
    st.save(name)?;

    for (family, ip, cidr) in &loops {
        println!(
            "[!] Server {ip} is inside AllowedIPs {cidr}: routing the tunnel's own traffic around it (fwmark {table})"
        );
        let f = family.flag();
        // Routes first, so nothing is left in main that captures the endpoint.
        for c in allowed.iter().filter(|c| c.family() == *family) {
            let c = c.to_string();
            r.cmd("ip", &[f, "route", "del", &c, "dev", name, "table", "main"], None);
            let out = r.cmd("ip", &[f, "route", "replace", &c, "dev", name, "table", &tbl], None);
            if !out.ok() {
                return Err(format!("cannot route {c}: {}", out.output));
            }
        }
        for rule in [
            vec![f, "rule", "add", "not", "fwmark", &tbl, "table", &tbl],
            vec![f, "rule", "add", "table", "main", "suppress_prefixlength", "0"],
        ] {
            let out = r.cmd("ip", &rule, None);
            if !out.ok() {
                return Err(format!("cannot add routing rule: {}", out.output));
            }
        }
        if *family == Family::V4 {
            println!("[#] sysctl -q net.ipv4.conf.all.src_valid_mark=1");
            let _ = fs::write("/proc/sys/net/ipv4/conf/all/src_valid_mark", "1");
        }
        firewall(&r, name, *family, table)?;
    }
    // The fwmark rules cover the server now; the pinned host routes would only go stale on roaming.
    drop_temp(&r, &mut st);
    st.save(name)
}

/// The same rules awg-quick installs for a /0 route, in the table awg-quick
/// removes on `down` (so a tunnel stopped by hand is cleaned up too).
fn firewall(r: &Runner, name: &str, family: Family, table: u32) -> Result<(), String> {
    let pf = family.nft();
    let addrs: Vec<String> = r
        .query("ip", &["-o", family.flag(), "addr", "show", "dev", name])
        .lines()
        .filter_map(|l| {
            let mut it = l.split_whitespace();
            it.find(|w| *w == "inet" || *w == "inet6")?;
            Some(it.next()?.split('/').next()?.to_string())
        })
        .collect();
    if find_tool("nft").is_some() {
        let t = format!("wg-quick-{name}");
        let base = format!(
            "add table {pf} {t}\n\
             add chain {pf} {t} preraw {{ type filter hook prerouting priority -300; }}\n\
             add chain {pf} {t} premangle {{ type filter hook prerouting priority -150; }}\n\
             add chain {pf} {t} postmangle {{ type filter hook postrouting priority -150; }}\n"
        );
        // Anti-spoofing for the tunnel address (needs nft_fib).
        let raw: String = addrs
            .iter()
            .map(|a| format!("add rule {pf} {t} preraw iifname != \"{name}\" {pf} daddr {a} fib saddr type != local drop\n"))
            .collect();
        // Replies get the tunnel's mark back, for strict rp_filter (needs CONFIG_NF_CONNTRACK_MARK).
        let ct = format!(
            "add rule {pf} {t} postmangle meta l4proto udp mark {table} ct mark set mark\n\
             add rule {pf} {t} premangle meta l4proto udp meta mark set ct mark\n"
        );
        // These rules only harden the setup; the routing above is what stops the loop.
        // A kernel missing a module (e.g. updated but not rebooted) must not cost the tunnel.
        for (rules, missing) in [
            (format!("{raw}{ct}"), ""),
            (ct.clone(), "anti-spoofing rule (nft fib)"),
            (raw.clone(), "connection marks (strict rp_filter may drop replies)"),
        ] {
            let out = r.cmd("nft", &["-f", "-"], Some(&format!("{base}{rules}")));
            if out.ok() {
                if !missing.is_empty() {
                    println!("[!] Skipped {missing}");
                }
                return Ok(());
            }
            println!("[!] nft: {}", out.output.lines().next().unwrap_or_default());
        }
        println!("[!] No nft rules could be installed; routing works without them. Rebooting after a kernel update usually fixes this.");
        return Ok(());
    }
    let tool = if family == Family::V4 { "iptables-restore" } else { "ip6tables-restore" };
    if find_tool(tool).is_none() {
        // Without connmark restore, strict rp_filter may drop replies; loose (systemd's default) works.
        println!("[!] Neither nft nor {tool} found; skipping reverse-path rules");
        return Ok(());
    }
    let marker = format!("-m comment --comment \"awg-quick(8) rule for {name}\"");
    let mut s = String::from("*raw\n");
    for a in &addrs {
        s += &format!("-I PREROUTING ! -i {name} -d {a} -m addrtype ! --src-type LOCAL -j DROP {marker}\n");
    }
    s += &format!(
        "COMMIT\n*mangle\n-I POSTROUTING -m mark --mark {table} -p udp -j CONNMARK --save-mark {marker}\n\
         -I PREROUTING -p udp -j CONNMARK --restore-mark {marker}\nCOMMIT\n"
    );
    let out = r.cmd(tool, &["-n"], Some(&s));
    if !out.ok() {
        println!("[!] {tool}: {}; routing works without these rules", out.output.lines().next().unwrap_or_default());
    }
    Ok(())
}

/// Called after awg-quick down (and after a failed start). Idempotent.
pub fn down(name: &str, quiet: bool) {
    if !config::is_valid_tunnel_name(name) || !state_path(name).exists() {
        return;
    }
    let r = Runner { quiet };
    let mut st = State::load(name);
    drop_temp(&r, &mut st);
    if let Some(table) = st.table {
        let tbl = table.to_string();
        for family in &st.families {
            let f = family.flag();
            // awg-quick removes these itself only when the tunnel had a /0.
            let rules = r.query("ip", &[f, "rule", "show"]);
            if rules.lines().any(|l| l.contains(&format!("not from all fwmark {table:#x} lookup {tbl}"))) {
                r.cmd("ip", &[f, "rule", "delete", "not", "fwmark", &tbl, "table", &tbl], None);
                if rules.contains("from all lookup main suppress_prefixlength 0") {
                    r.cmd("ip", &[f, "rule", "delete", "table", "main", "suppress_prefixlength", "0"], None);
                }
            }
            if interface_exists(name) {
                r.cmd("ip", &[f, "route", "flush", "dev", name, "table", &tbl], None);
            }
            if find_tool("nft").is_some() {
                let t = format!("wg-quick-{name}");
                if r.query("nft", &["list", "tables"]).lines().any(|l| l.trim() == format!("table {} {t}", family.nft())) {
                    r.cmd("nft", &["delete", "table", family.nft(), &t], None);
                }
            }
        }
    }
    let _ = fs::remove_file(state_path(name));
}

/// `furrbyte-awgd --route-guard prepare|up|down <name>` (from the awg-quick@ drop-in).
pub fn main(args: &[String]) -> i32 {
    match (args.first().map(String::as_str), args.get(1)) {
        (Some("prepare"), Some(name)) => match prepare(name) {
            Ok(()) => 0,
            Err(e) => {
                // Not fatal: `up` still fixes the routes, only a little later.
                eprintln!("route guard: {e}");
                0
            }
        },
        (Some("up"), Some(name)) => match up(name) {
            Ok(()) => 0,
            Err(e) => {
                eprintln!("route guard: {e}");
                // Never leave a looping tunnel behind: undo what we did and fail the unit.
                down(name, true);
                1
            }
        },
        (Some("down"), Some(name)) => {
            down(name, false);
            // A failed ExecStartPost skips ExecStop; take the interface down ourselves.
            let failed = std::env::var("SERVICE_RESULT").is_ok_and(|r| r != "success");
            if failed && interface_exists(name) {
                if let Some(q) = find_tool("awg-quick") {
                    let out = process::run(&q, &["down", name], None, Duration::from_secs(60));
                    println!("{}", out.output);
                }
            } else if failed {
                // systemd already killed amneziawg-go, so the interface (and awg-quick's
                // way back) is gone, but the tunnel's DNS is still configured: without
                // systemd-resolved that is a rewritten /etc/resolv.conf and no DNS at all.
                if let Some(rc) = find_tool("resolvconf") {
                    println!("[#] resolvconf -d {name} -f");
                    process::run(&rc, &["-d", name, "-f"], None, Duration::from_secs(15));
                }
            }
            0
        }
        _ => {
            eprintln!("usage: furrbyte-awgd --route-guard prepare|up|down <tunnel>");
            2
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn split_default_routes_capture_endpoint() {
        let allowed = parse_allowed_ips("key\t0.0.0.0/1 128.0.0.0/1 ::/1 8000::/1\n");
        let eps = parse_endpoints("key\t185.65.133.5:51820\n");
        let l = looping_families(&allowed, &eps);
        assert_eq!(l.len(), 1);
        assert_eq!(l[0].0, Family::V4);
        assert_eq!(l[0].2.to_string(), "128.0.0.0/1");
    }

    #[test]
    fn default_route_is_left_to_awg_quick() {
        let allowed = parse_allowed_ips("key\t0.0.0.0/0 ::/0\n");
        let eps = parse_endpoints("key\t185.65.133.5:51820\n");
        assert!(looping_families(&allowed, &eps).is_empty());
    }

    #[test]
    fn split_tunnel_without_endpoint_is_untouched() {
        let allowed = parse_allowed_ips("key\t10.8.0.0/24 192.168.50.0/24\n");
        let eps = parse_endpoints("key\t185.65.133.5:51820\n");
        assert!(looping_families(&allowed, &eps).is_empty());
        assert!(looping_families(&allowed, &parse_endpoints("key\t(none)\n")).is_empty());
    }

    #[test]
    fn ipv6_endpoint() {
        let allowed = parse_allowed_ips("key\t0.0.0.0/0 ::/1 8000::/1\n");
        let eps = parse_endpoints("key\t[2a03:1b20:1:f011::a01f]:51820\n");
        let l = looping_families(&allowed, &eps);
        assert_eq!(l.len(), 1);
        assert_eq!(l[0].0, Family::V6);
    }

    #[test]
    fn fwmark_formats() {
        assert_eq!(parse_fwmark("off"), None);
        assert_eq!(parse_fwmark("0xca6c"), Some(51820));
        assert_eq!(parse_fwmark("51820"), Some(51820));
        assert_eq!(parse_fwmark("0"), None);
    }

    #[test]
    fn cidr_edges() {
        let c = Cidr::parse("10.0.0.0/8").unwrap();
        assert!(c.contains("10.255.1.1".parse().unwrap()));
        assert!(!c.contains("11.0.0.1".parse().unwrap()));
        assert!(Cidr::parse("10.0.0.0/33").is_none());
        assert!(Cidr::parse("1.2.3.4/32").unwrap().contains("1.2.3.4".parse().unwrap()));
    }
}
