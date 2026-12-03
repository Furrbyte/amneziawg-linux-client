// SPDX-License-Identifier: MIT OR Apache-2.0
//! Parser and validator for awg-quick(8) style AmneziaWG tunnel configs.
//!
//! The daemon runs as root and feeds these files to `awg-quick`, so everything
//! is checked here first: syntax, known keys, key encodings, address formats and
//! AmneziaWG obfuscation parameter ranges. Nothing in this module executes code.

use serde_json::{json, Map, Value};
use std::net::IpAddr;

pub const MAX_NAME_LEN: usize = 15;
pub const MAX_CONFIG_BYTES: usize = 256 * 1024;

const INTERFACE_BASE: &[&str] = &[
    "PrivateKey", "ListenPort", "FwMark", "Address", "DNS", "MTU", "Table", "PreUp", "PostUp", "PreDown",
    "PostDown", "SaveConfig",
];

/// AmneziaWG 1.x/2.x/3.x obfuscation and protocol tuning keys (amneziawg-tools 3.1).
pub const OBFUSCATION: &[&str] = &[
    "Jc", "Jmin", "Jmax", "S1", "S2", "S3", "S4", "H1", "H2", "H3", "H4", "I1", "I2", "I3", "I4", "I5",
    "HeaderProtectionKey", "ContentPaddingAddition", "RekeyAfterTime", "RekeyTimeout", "RejectAfterTime",
    "KeepaliveTimeout", "MaxHandshakeAttempts", "RandomTrailers", "DisableCookies",
];

const PEER: &[&str] = &["PublicKey", "PresharedKey", "AllowedIPs", "Endpoint", "PersistentKeepalive", "AdvancedSecurity"];

const SCRIPTS: &[&str] = &["PreUp", "PostUp", "PreDown", "PostDown"];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SectionKind {
    Interface,
    Peer,
}

#[derive(Debug, Clone)]
pub struct Entry {
    pub key: &'static str,
    pub value: String,
}

#[derive(Debug, Clone)]
pub struct Section {
    pub kind: SectionKind,
    pub line: usize,
    pub entries: Vec<Entry>,
}

impl Section {
    pub fn value(&self, key: &str) -> Option<&str> {
        self.entries.iter().find(|e| e.key == key).map(|e| e.value.as_str())
    }
}

#[derive(Debug, Clone)]
pub struct Config {
    pub sections: Vec<Section>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ParseError {
    pub line: usize,
    pub message: String,
}

impl std::fmt::Display for ParseError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        if self.line > 0 {
            write!(f, "Line {}: {}", self.line, self.message)
        } else {
            f.write_str(&self.message)
        }
    }
}

fn err<T>(line: usize, message: impl Into<String>) -> Result<T, ParseError> {
    Err(ParseError { line, message: message.into() })
}

impl Config {
    pub fn interface(&self) -> Option<&Section> {
        self.sections.iter().find(|s| s.kind == SectionKind::Interface)
    }

    pub fn peers(&self) -> impl Iterator<Item = &Section> {
        self.sections.iter().filter(|s| s.kind == SectionKind::Peer)
    }

    pub fn has_scripts(&self) -> bool {
        self.interface().map_or(false, |i| i.entries.iter().any(|e| SCRIPTS.contains(&e.key)))
    }

    pub fn private_key(&self) -> Option<&str> {
        self.interface().and_then(|i| i.value("PrivateKey"))
    }

    /// Everything a non-admin may see: no private key, preshared keys collapse to "enabled".
    pub fn public_summary(&self) -> Value {
        let mut iface = Map::new();
        let mut obf = Map::new();
        let mut scripts: Vec<String> = Vec::new();
        if let Some(s) = self.interface() {
            for e in &s.entries {
                match e.key {
                    "PrivateKey" => {}
                    k if SCRIPTS.contains(&k) => {
                        if !scripts.iter().any(|x| x == k) {
                            scripts.push(k.to_string());
                        }
                    }
                    "HeaderProtectionKey" => {
                        obf.insert(e.key.into(), json!("enabled"));
                    }
                    k if OBFUSCATION.contains(&k) => {
                        obf.insert(k.into(), json!(e.value));
                    }
                    "Address" | "DNS" => push_list(&mut iface, e.key, &e.value),
                    k => {
                        iface.insert(k.into(), json!(e.value));
                    }
                }
            }
        }
        iface.insert("Scripts".into(), json!(scripts));
        iface.insert("Obfuscation".into(), Value::Object(obf));

        let peers: Vec<Value> = self
            .peers()
            .map(|p| {
                let mut m = Map::new();
                for e in &p.entries {
                    match e.key {
                        "PresharedKey" => {
                            m.insert(e.key.into(), json!("enabled"));
                        }
                        "AllowedIPs" => push_list(&mut m, e.key, &e.value),
                        k => {
                            m.insert(k.into(), json!(e.value));
                        }
                    }
                }
                Value::Object(m)
            })
            .collect();
        json!({ "interface": iface, "peers": peers })
    }
}

fn push_list(map: &mut Map<String, Value>, key: &str, value: &str) {
    let entry = map.entry(key.to_string()).or_insert_with(|| json!([]));
    if let Value::Array(list) = entry {
        for part in value.split(',').map(str::trim).filter(|p| !p.is_empty()) {
            list.push(json!(part));
        }
    }
}

pub fn is_valid_tunnel_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= MAX_NAME_LEN
        && name != "."
        && name != ".."
        && name.bytes().all(|b| b.is_ascii_alphanumeric() || b"_=+.-".contains(&b))
}

pub fn is_base64_key(v: &str) -> bool {
    let b = v.as_bytes();
    b.len() == 44
        && b[43] == b'='
        && b[..42].iter().all(|c| c.is_ascii_alphanumeric() || *c == b'+' || *c == b'/')
        // Last base64 digit of a 32-byte key carries only 4 significant bits.
        && b"AEIMQUYcgkosw480".contains(&b[42])
}

fn canonical_key(kind: SectionKind, raw: &str) -> Option<&'static str> {
    let lists: &[&[&'static str]] = match kind {
        SectionKind::Interface => &[INTERFACE_BASE, OBFUSCATION],
        SectionKind::Peer => &[PEER],
    };
    for list in lists {
        if let Some(k) = list.iter().find(|k| k.eq_ignore_ascii_case(raw)) {
            return Some(k);
        }
    }
    // AmneziaVPN historically wrote "PreSharedKey"; the case-insensitive match covers it.
    None
}

fn parse_uint(s: &str, max: u64) -> Option<u64> {
    if s.is_empty() || s.len() > 10 || !s.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse::<u64>().ok().filter(|v| *v <= max)
}

/// "N" or "N-M" with N <= M.
fn parse_range(s: &str, max: u64) -> bool {
    match s.split_once('-') {
        None => parse_uint(s.trim(), max).is_some(),
        Some((a, b)) => match (parse_uint(a.trim(), max), parse_uint(b.trim(), max)) {
            (Some(a), Some(b)) => a <= b,
            _ => false,
        },
    }
}

fn parse_bool(s: &str) -> bool {
    matches!(s.to_ascii_lowercase().as_str(), "true" | "false" | "on" | "off" | "yes" | "no" | "1" | "0")
}

fn is_ip(s: &str) -> bool {
    s.parse::<IpAddr>().is_ok()
}

fn is_cidr(s: &str) -> bool {
    match s.split_once('/') {
        None => is_ip(s),
        Some((addr, prefix)) => match (addr.parse::<IpAddr>(), parse_uint(prefix, 128)) {
            (Ok(IpAddr::V4(_)), Some(p)) => p <= 32,
            (Ok(IpAddr::V6(_)), Some(_)) => true,
            _ => false,
        },
    }
}

fn is_hostname(s: &str) -> bool {
    !s.is_empty() && s.len() <= 253 && s.bytes().all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b))
}

fn is_endpoint(s: &str) -> bool {
    let (host_ok, port) = if let Some(rest) = s.strip_prefix('[') {
        match rest.split_once("]:") {
            Some((h, p)) => (h.split('%').next().map_or(false, |a| a.parse::<std::net::Ipv6Addr>().is_ok()), p),
            None => return false,
        }
    } else {
        match s.rsplit_once(':') {
            Some((h, p)) => (is_hostname(h), p),
            None => return false,
        }
    };
    host_ok && parse_uint(port, 65535).map_or(false, |p| p > 0)
}

fn validate_entry(kind: SectionKind, key: &str, v: &str) -> Result<(), String> {
    let bad = |what: &str| Err(format!("{key}: {what}"));
    let list_check = |v: &str, f: fn(&str) -> bool, what: &str| -> Result<(), String> {
        for part in v.split(',').map(str::trim).filter(|p| !p.is_empty()) {
            if !f(part) {
                return Err(format!("{key}: \"{part}\" {what}"));
            }
        }
        Ok(())
    };
    match (kind, key) {
        (_, "PrivateKey" | "HeaderProtectionKey" | "PublicKey" | "PresharedKey") => {
            if is_base64_key(v) { Ok(()) } else { bad("must be a 32-byte base64 key") }
        }
        (SectionKind::Interface, "ListenPort") => {
            if parse_uint(v, 65535).is_some() { Ok(()) } else { bad("must be a port number 0-65535") }
        }
        (SectionKind::Interface, "FwMark") => {
            let ok = v.eq_ignore_ascii_case("off")
                || parse_uint(v, u32::MAX as u64).is_some()
                || v.strip_prefix("0x").map_or(false, |h| u32::from_str_radix(h, 16).is_ok());
            if ok { Ok(()) } else { bad("must be a number or \"off\"") }
        }
        (SectionKind::Interface, "MTU") => match parse_uint(v, 9200) {
            Some(m) if m >= 576 => Ok(()),
            _ => bad("must be between 576 and 9200"),
        },
        (SectionKind::Interface, "Address") => list_check(v, is_cidr, "is not an IP address/prefix"),
        (SectionKind::Interface, "DNS") => list_check(v, |p| is_ip(p) || is_hostname(p), "is neither an IP address nor a search domain"),
        (SectionKind::Interface, "Table") => {
            let ok = matches!(v, "off" | "auto" | "main") || parse_uint(v, u32::MAX as u64).is_some();
            if ok { Ok(()) } else { bad("must be off, auto, main or a number") }
        }
        (SectionKind::Interface, "SaveConfig" | "RandomTrailers" | "DisableCookies") | (SectionKind::Peer, "AdvancedSecurity") => {
            if parse_bool(v) { Ok(()) } else { bad("must be on or off") }
        }
        (SectionKind::Interface, "Jc" | "Jmin" | "Jmax" | "S1" | "S2" | "S3" | "S4") => {
            if parse_uint(v, 65535).is_some() { Ok(()) } else { bad("must be an integer 0-65535") }
        }
        (SectionKind::Interface, "H1" | "H2" | "H3" | "H4") => {
            if parse_range(v, u32::MAX as u64) { Ok(()) } else { bad("must be a 32-bit number or range \"min-max\"") }
        }
        (SectionKind::Interface, "I1" | "I2" | "I3" | "I4" | "I5") => {
            if v.len() <= 8192 { Ok(()) } else { bad("is too long") }
        }
        (
            SectionKind::Interface,
            "ContentPaddingAddition" | "RekeyAfterTime" | "RekeyTimeout" | "RejectAfterTime" | "KeepaliveTimeout"
            | "MaxHandshakeAttempts",
        ) => {
            if parse_range(v, 65535) { Ok(()) } else { bad("must be a number or range \"min-max\" (0-65535)") }
        }
        (SectionKind::Peer, "AllowedIPs") => list_check(v, is_cidr, "is not an IP prefix"),
        (SectionKind::Peer, "Endpoint") => {
            if is_endpoint(v) { Ok(()) } else { bad("must look like host:port or [IPv6]:port") }
        }
        (SectionKind::Peer, "PersistentKeepalive") => {
            if v.eq_ignore_ascii_case("off") || parse_range(v, 65535) { Ok(()) } else { bad("must be seconds (0-65535) or \"off\"") }
        }
        _ => Ok(()), // scripts are free-form; policy is enforced by the caller
    }
}

pub fn parse(text: &str) -> Result<Config, ParseError> {
    if text.len() > MAX_CONFIG_BYTES {
        return err(0, "Configuration is too large");
    }
    if text.contains('\0') {
        return err(0, "Configuration contains NUL bytes");
    }
    let mut sections: Vec<Section> = Vec::new();
    for (idx, raw) in text.split('\n').enumerate() {
        let line_no = idx + 1;
        let line = raw.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        if let Some(rest) = line.strip_prefix('[') {
            let Some(name) = rest.strip_suffix(']') else {
                return err(line_no, "Malformed section header");
            };
            let name = name.trim();
            let kind = if name.eq_ignore_ascii_case("Interface") {
                if sections.iter().any(|s| s.kind == SectionKind::Interface) {
                    return err(line_no, "Only one [Interface] section is allowed");
                }
                SectionKind::Interface
            } else if name.eq_ignore_ascii_case("Peer") {
                SectionKind::Peer
            } else {
                return err(line_no, format!("Unknown section [{name}]"));
            };
            sections.push(Section { kind, line: line_no, entries: Vec::new() });
            continue;
        }
        let Some((raw_key, value)) = line.split_once('=') else {
            return err(line_no, "Expected \"Key = Value\"");
        };
        let raw_key = raw_key.trim();
        let value = value.trim();
        if raw_key.is_empty() {
            return err(line_no, "Expected \"Key = Value\"");
        }
        let Some(section) = sections.last_mut() else {
            return err(line_no, "Key outside of a section");
        };
        let section_name = if section.kind == SectionKind::Interface { "Interface" } else { "Peer" };
        let Some(key) = canonical_key(section.kind, raw_key) else {
            return err(line_no, format!("Unknown key \"{raw_key}\" in [{section_name}]"));
        };
        if value.is_empty() {
            continue; // awg-quick tolerates empty values
        }
        if let Err(e) = validate_entry(section.kind, key, value) {
            return err(line_no, e);
        }
        let multi = matches!(key, "Address" | "DNS" | "AllowedIPs") || SCRIPTS.contains(&key);
        if !multi && section.value(key).is_some() {
            return err(line_no, format!("Duplicate key \"{key}\""));
        }
        section.entries.push(Entry { key, value: value.to_string() });
    }

    let cfg = Config { sections };
    let Some(iface) = cfg.interface() else {
        return err(0, "Missing [Interface] section");
    };
    if iface.value("PrivateKey").is_none() {
        return err(iface.line, "[Interface] has no PrivateKey");
    }
    for p in cfg.peers() {
        if p.value("PublicKey").is_none() {
            return err(p.line, "[Peer] has no PublicKey");
        }
    }
    if let (Some(a), Some(b)) = (
        iface.value("Jmin").and_then(|v| parse_uint(v, 65535)),
        iface.value("Jmax").and_then(|v| parse_uint(v, 65535)),
    ) {
        if a > b {
            return err(0, "Jmin must not be greater than Jmax");
        }
    }
    let mut seen: Vec<&str> = Vec::new();
    for h in ["H1", "H2", "H3", "H4"] {
        if let Some(v) = iface.value(h) {
            if seen.contains(&v) {
                return err(0, "H1-H4 must be unique");
            }
            seen.push(v);
        }
    }
    Ok(cfg)
}

#[cfg(test)]
mod tests {
    use super::*;

    const PRIV: &str = "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk=";
    const PUB: &str = "xTIBA5rboUvnH4htodjb6e697QjLERt1NAB4mZqp8Dg=";

    fn sample() -> String {
        format!(
            "[Interface]\nPrivateKey = {PRIV}\nAddress = 10.8.1.2/32, fd00::2/128\nDNS = 1.1.1.1, 1.0.0.1\n\
             Jc = 4\nJmin = 40\nJmax = 70\nS1 = 0\nS2 = 0\nH1 = 1\nH2 = 2\nH3 = 3\nH4 = 4\n\
             I1 = <b 0xc700000001><r 16>\n\n[Peer]\nPublicKey = {PUB}\nPreSharedKey = {PUB}\n\
             AllowedIPs = 0.0.0.0/0, ::/0\nEndpoint = vpn.example.com:51820\nPersistentKeepalive = 25\n"
        )
    }

    #[test]
    fn parses_amnezia_config() {
        let c = parse(&sample()).expect("valid");
        assert_eq!(c.private_key(), Some(PRIV));
        assert_eq!(c.peers().count(), 1);
        assert!(!c.has_scripts());
        let s = c.public_summary();
        assert!(!s.to_string().contains(PRIV), "private key must never leak");
        assert_eq!(s["peers"][0]["PresharedKey"], "enabled");
        assert_eq!(s["interface"]["Obfuscation"]["Jc"], "4");
        assert_eq!(s["interface"]["Address"][1], "fd00::2/128");
    }

    #[test]
    fn rejects_bad_input() {
        assert!(parse("[Interface]\nPrivateKey = nope\n").is_err());
        assert!(parse(&sample().replace("Jmin = 40", "Jmin = 90")).is_err());
        assert!(parse(&sample().replace("H2 = 2", "H2 = 1")).is_err());
        assert!(parse(&sample().replace("Endpoint = vpn.example.com:51820", "Endpoint = $(reboot):1")).is_err());
        assert!(parse(&sample().replace("[Peer]", "[Bogus]")).is_err());
        assert!(parse(&sample().replace("DNS =", "Bogus =")).is_err());
        let e = parse(&format!("[Interface]\nPrivateKey = {PRIV}\nMTU = 70000\n")).unwrap_err();
        assert_eq!(e.line, 3);
    }

    #[test]
    fn detects_scripts() {
        let c = parse(&format!("[Interface]\nPrivateKey = {PRIV}\nPostUp = touch /tmp/x\n")).unwrap();
        assert!(c.has_scripts());
        assert_eq!(c.public_summary()["interface"]["Scripts"][0], "PostUp");
    }

    #[test]
    fn names_and_ranges() {
        assert!(is_valid_tunnel_name("awg-home_1"));
        assert!(!is_valid_tunnel_name("way-too-long-name1"));
        assert!(!is_valid_tunnel_name("../etc"));
        assert!(!is_valid_tunnel_name("a b"));
        assert!(parse(&sample().replace("H1 = 1", "H1 = 100-200")).is_ok());
        assert!(parse(&sample().replace("H1 = 1", "H1 = 200-100")).is_err());
        assert!(is_endpoint("[2001:db8::1]:443"));
        assert!(!is_endpoint("host:0"));
    }
}
