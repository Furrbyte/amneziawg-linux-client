#!/usr/bin/env python3
"""End-to-end test of furrbyte-awgd against a real AmneziaWG server.

Run as root inside a disposable systemd machine/container that has
amneziawg-tools, amneziawg-go and furrbyte-amneziawg installed:

    tests/e2e/setup-server.sh /tmp/client.conf
    python3 tests/e2e/test_daemon.py /tmp/client.conf

Checks import/validation, polkit enforcement for an unprivileged user,
activation through awg-quick@.service, a real handshake + traffic through the
obfuscated tunnel, DNS via systemd-resolved, editing a live tunnel, autostart,
rename, export of secrets, deactivation and removal.
"""
import json
import os
import pwd
import socket
import subprocess
import sys
import time

SOCK = "/run/furrbyte-amneziawg.sock"
NAME = "awg-test"
RESULTS = []


class Client:
    def __init__(self):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(SOCK)
        self.f = self.s.makefile("rwb")
        self.next_id = 1
        self.events = []

    def call(self, method, timeout=60, **params):
        rid = self.next_id
        self.next_id += 1
        self.f.write((json.dumps({"id": rid, "method": method, "params": params}) + "\n").encode())
        self.f.flush()
        self.s.settimeout(timeout)
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("daemon closed the connection")
            msg = json.loads(line)
            if "event" in msg:
                self.events.append(msg)
                continue
            if msg.get("id") == rid:
                return msg

    def wait_event(self, pred, timeout=60):
        deadline = time.time() + timeout
        for e in self.events:
            if pred(e):
                self.events.remove(e)
                return e
        while time.time() < deadline:
            self.s.settimeout(max(0.1, deadline - time.time()))
            try:
                line = self.f.readline()
            except (socket.timeout, TimeoutError):
                break
            if not line:
                break
            msg = json.loads(line)
            if "event" in msg:
                if pred(msg):
                    return msg
                self.events.append(msg)
        return None


def check(name, cond, detail=""):
    RESULTS.append((name, bool(cond)))
    print(("PASS " if cond else "FAIL ") + name + (f"  [{detail}]" if detail and not cond else ""), flush=True)
    return cond


def sh(cmd):
    return subprocess.run(cmd, shell=True, capture_output=True, text=True)


def as_user(user, fn):
    """Run fn() in a child process with the user's uid (SO_PEERCRED sees it)."""
    pw = pwd.getpwnam(user)
    r, w = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(r)
        try:
            os.setgid(pw.pw_gid)
            os.setuid(pw.pw_uid)
            out = fn()
        except Exception as e:  # noqa: BLE001
            out = {"exception": str(e)}
        os.write(w, json.dumps(out).encode())
        os._exit(0)
    os.close(w)
    data = b""
    while chunk := os.read(r, 65536):
        data += chunk
    os.waitpid(pid, 0)
    return json.loads(data)


def main():
    conf = open(sys.argv[1]).read()
    c = Client()

    # --- basics ---------------------------------------------------------
    info = c.call("GetInfo")
    check("GetInfo answers", info["ok"], info)
    check("backend uses systemd", info["result"]["systemd"] is True)
    check("awg-quick found", info["result"]["tools"] is True)
    check("Subscribe", c.call("Subscribe")["ok"])

    # --- validation -----------------------------------------------------
    bad = c.call("Validate", config=conf.replace("Jmin = 40", "Jmin = 900"))
    check("Validate rejects Jmin > Jmax", bad["ok"] and not bad["result"]["ok"], bad)
    r = c.call("SaveTunnel", oldName="", newName=NAME, config=conf.replace("[Interface]", "[Interface]\nPostUp = touch /tmp/pwned", 1))
    check("scripts are refused by default", not r["ok"] and "scripts" in r["error"], r)
    r = c.call("SaveTunnel", oldName="", newName="../../etc/x", config=conf)
    check("path traversal name refused", not r["ok"] and r["code"] == "Invalid", r)
    r = c.call("SaveTunnel", oldName="", newName=NAME, config=conf.replace("[Peer]", "[Peer]\nEndpoint = $(id):1"))
    check("shell metacharacters in values refused", not r["ok"], r)

    # --- polkit: unprivileged user without session/agent ------------------
    def unpriv_save():
        u = Client()
        return u.call("SaveTunnel", oldName="", newName="evil", config=conf)

    r = as_user("tester", unpriv_save)
    check("unprivileged import denied by polkit", not r["ok"] and r.get("code") == "NotAuthorized", r)
    check("nothing written by denied import", not os.path.exists("/etc/amnezia/amneziawg/evil.conf"))

    # --- import ---------------------------------------------------------
    r = c.call("SaveTunnel", oldName="", newName=NAME, config=conf)
    check("import (SaveTunnel)", r["ok"], r)
    st = os.stat(f"/etc/amnezia/amneziawg/{NAME}.conf")
    check("config file is root:root 0600", st.st_uid == 0 and (st.st_mode & 0o777) == 0o600, oct(st.st_mode))
    r = c.call("SaveTunnel", oldName="", newName=NAME, config=conf)
    check("duplicate name refused", not r["ok"], r)
    lst = c.call("ListTunnels")["result"]
    check("ListTunnels shows tunnel", any(t["name"] == NAME and t["state"] == "inactive" for t in lst), lst)
    t = c.call("GetTunnel", name=NAME)["result"]
    priv = [l.split("=", 1)[1].strip() for l in conf.splitlines() if l.startswith("PrivateKey")][0]
    check("GetTunnel hides private key", priv not in json.dumps(t), t)
    check("GetTunnel derives public key", len(t.get("publicKey", "")) == 44, t)
    check("GetTunnel exposes obfuscation", t["interface"]["Obfuscation"].get("Jc") == "5", t["interface"])

    # --- activate -------------------------------------------------------
    r = c.call("SetTunnelActive", name=NAME, active=True)
    check("SetTunnelActive(true) accepted", r["ok"], r)
    ev = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == NAME and e["state"] in ("active", "inactive") and (e["error"] or e["state"] == "active"), 90)
    check("tunnel becomes active", ev and ev["state"] == "active" and not ev["error"], ev)
    check("awg-quick@ unit active", sh(f"systemctl is-active awg-quick@{NAME}").stdout.strip() == "active")
    ping = sh("ping -c 3 -W 2 -i 0.3 203.0.113.10")
    check("traffic flows through obfuscated tunnel (ping 203.0.113.10)", ping.returncode == 0, ping.stdout[-200:])
    srv = sh("ip netns exec awgsrv awg show awg-srv0 dump").stdout
    check("server sees handshake", any(l.split("\t")[4] != "0" for l in srv.splitlines()[1:]), srv)
    time.sleep(1)
    status = c.call("GetStatus", name=NAME)["result"]
    peer = (status.get("peers") or [{}])[0]
    check("GetStatus reports handshake and transfer", peer.get("latestHandshake", 0) > 0 and peer.get("rx", 0) > 0 and peer.get("tx", 0) > 0, status)
    dns = sh(f"resolvectl dns {NAME}").stdout
    check("DNS set on tunnel link via systemd-resolved", "10.66.0.1" in dns, dns)
    dom = sh(f"resolvectl domain {NAME}").stdout
    check("tunnel is the DNS default route (~.)", "~." in dom, dom)

    # --- unprivileged view/toggle are separate actions ---------------------
    r = as_user("tester", lambda: Client().call("ListTunnels"))
    check("unprivileged ListTunnels needs an active session", not r["ok"], r)

    # --- edit live tunnel → restart ---------------------------------------
    edited = conf.replace("PersistentKeepalive = 25", "PersistentKeepalive = 15")
    c.events.clear()
    r = c.call("SaveTunnel", oldName=NAME, newName=NAME, config=edited)
    check("edit active tunnel", r["ok"], r)
    down = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == NAME and e["state"] == "deactivating", 30)
    up = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == NAME and e["state"] == "active", 90)
    check("edited tunnel restarted", down is not None and up is not None, (down, up))
    check("new keepalive applied", "15" in sh(f"awg show {NAME} persistent-keepalive").stdout)
    r = c.call("SaveTunnel", oldName=NAME, newName="awg-renamed", config=edited)
    check("rename of active tunnel refused", not r["ok"], r)

    # --- autostart ---------------------------------------------------------
    r = c.call("SetAutostart", name=NAME, enabled=True)
    check("enable start at boot", r["ok"] and sh(f"systemctl is-enabled awg-quick@{NAME}").stdout.strip() == "enabled", r)

    # --- secrets for export ------------------------------------------------
    r = c.call("GetTunnelConfig", name=NAME)
    check("GetTunnelConfig returns the full config (root)", r["ok"] and priv in r["result"], r.get("error"))

    # --- deactivate --------------------------------------------------------
    c.events.clear()
    r = c.call("SetTunnelActive", name=NAME, active=False)
    ev = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == NAME and e["state"] == "inactive", 60)
    check("tunnel deactivates", r["ok"] and ev is not None, r)
    check("interface removed", not os.path.exists(f"/sys/class/net/{NAME}"))
    check("tunnel DNS removed", NAME not in sh("resolvectl status").stdout)

    # --- rename + remove ---------------------------------------------------
    r = c.call("SaveTunnel", oldName=NAME, newName="awg-renamed", config=edited)
    check("rename inactive tunnel", r["ok"], r)
    check("autostart follows rename", sh("systemctl is-enabled awg-quick@awg-renamed").stdout.strip() == "enabled"
          and sh(f"systemctl is-enabled awg-quick@{NAME}").stdout.strip() != "enabled")
    r = c.call("RemoveTunnel", name="awg-renamed")
    check("remove tunnel", r["ok"] and not os.path.exists("/etc/amnezia/amneziawg/awg-renamed.conf"), r)
    check("autostart cleaned up on remove", sh("systemctl is-enabled awg-quick@awg-renamed").stdout.strip() != "enabled")

    # --- server inside AllowedIPs without a /0 (Windows-style 0.0.0.0/1, 128.0.0.0/1) ---
    # The server is reached through the default route, as on a real network, and answers
    # from its public address. awg-quick alone would route its own packets into the tunnel.
    old_default = sh("ip route show default").stdout.strip()
    sh("ip -n awgsrv addr add 198.51.100.2/32 dev lo; ip -n awgsrv route replace 10.99.0.0/24 dev veth-awgsrv src 198.51.100.2")
    sh("ip netns exec awgsrv nft -f - <<'EOF'\ntable inet e2e { chain in { type filter hook input priority 0; "
       "iifname \"veth-awgsrv\" icmp type echo-request drop; } }\nEOF")
    sh("ip route replace default via 10.99.0.2 dev veth-awgcli")
    halves = conf.replace("Endpoint = 10.99.0.2:51820", "Endpoint = 198.51.100.2:51820").replace(
        "AllowedIPs = 0.0.0.0/0", "AllowedIPs = 0.0.0.0/1, 128.0.0.0/1")
    check("import tunnel with split default routes", c.call("SaveTunnel", oldName="", newName="awg-halves", config=halves)["ok"])
    c.events.clear()
    c.call("SetTunnelActive", name="awg-halves", active=True)
    ev = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == "awg-halves" and (e["state"] == "active" or e["error"]), 60)
    check("split-route tunnel becomes active", ev and ev["state"] == "active" and not ev["error"], ev)
    rules = sh("ip -4 rule show").stdout
    check("server pinned before awg-quick added routes",
          "route-guard prepare" in sh("systemctl cat awg-quick@awg-halves").stdout
          and "[#] ip -4 rule add to 198.51.100.2/32 table 51820" in sh("journalctl -u awg-quick@awg-halves -o cat").stdout)
    check("tunnel routes moved behind an fwmark rule", "not from all fwmark 0xca6c lookup 51820" in rules
          and "suppress_prefixlength 0" in rules, rules)
    check("encrypted packets bypass the tunnel", "dev veth-awgcli" in sh("ip route get 198.51.100.2 mark 51820").stdout)
    check("other traffic uses the tunnel", "dev awg-halves" in sh("ip route get 203.0.113.10").stdout)
    ping = sh("ping -c 3 -W 2 203.0.113.10")
    check("traffic flows with split default routes", ping.returncode == 0, ping.stdout[-200:])
    tx = int((sh("awg show awg-halves transfer").stdout.split() or ["", "", "0"])[2])
    check("no routing loop (tx stays small)", tx < 1_000_000, tx)
    check("route guard is logged", "routing the tunnel's own traffic around it" in c.call("GetLog")["result"])
    c.call("SetTunnelActive", name="awg-halves", active=False)
    c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == "awg-halves" and e["state"] == "inactive", 60)
    # "inactive" is reported once the interface is gone; ExecStopPost may still be running.
    for _ in range(50):
        rules = sh("ip -4 rule show").stdout
        if "fwmark" not in rules:
            break
        time.sleep(0.2)
    check("route guard cleaned up", "fwmark" not in rules and "suppress_prefixlength" not in rules
          and "wg-quick-awg-halves" not in sh("nft list tables").stdout
          and not os.path.exists("/run/furrbyte-amneziawg/route-guard/awg-halves"), rules)
    c.call("RemoveTunnel", name="awg-halves")
    sh(f"ip route replace {old_default}")
    sh("ip netns exec awgsrv nft delete table inet e2e; ip -n awgsrv route replace 10.99.0.0/24 dev veth-awgsrv src 10.99.0.2")
    # --- unresolvable endpoint fails fast with awg's message -------------------
    nx = conf.replace("Endpoint = 10.99.0.2:51820", "Endpoint = no-such-host.invalid:51820")
    check("import tunnel with unknown host", c.call("SaveTunnel", oldName="", newName="awg-nx", config=nx)["ok"])
    c.events.clear()
    c.call("SetTunnelActive", name="awg-nx", active=True)
    ev = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == "awg-nx" and e["error"], 60)
    check("unknown host reports the resolver error", ev is not None and "no-such-host.invalid" in ev["error"], ev)
    c.call("RemoveTunnel", name="awg-nx")

    # --- hanging DNS: cancel, then timeout --------------------------------------
    # Point the resolver at a silent address: getaddrinfo returns EAI_AGAIN and
    # awg-quick@.service (WG_ENDPOINT_RESOLUTION_RETRIES=infinity) retries forever.
    resolv_backup = open("/etc/resolv.conf").read()
    open("/etc/resolv.conf", "w").write("nameserver 10.99.0.77\noptions timeout:1 attempts:1\n")
    hang = conf.replace("Endpoint = 10.99.0.2:51820", "Endpoint = vpn.hang.test:51820")
    check("import tunnel with hanging DNS", c.call("SaveTunnel", oldName="", newName="awg-hang", config=hang)["ok"])
    c.events.clear()
    c.call("SetTunnelActive", name="awg-hang", active=True)
    ev = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == "awg-hang" and e["state"] == "activating", 10)
    time.sleep(3)
    check("still activating while DNS hangs",
          any(t["name"] == "awg-hang" and t["state"] == "activating" for t in c.call("ListTunnels")["result"]))
    c.call("SetTunnelActive", name="awg-hang", active=False)
    errors, deadline = [], time.time() + 60
    while time.time() < deadline:
        e = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == "awg-hang", 5)
        if e and e["error"]:
            errors.append(e["error"])
        if not any(t["name"] == "awg-hang" and t["state"] != "inactive" for t in c.call("ListTunnels")["result"]):
            time.sleep(2)
            break
    check("cancel during activation: inactive without error", not errors, errors)
    check("cancelled unit is stopped", sh("systemctl is-active awg-quick@awg-hang").stdout.strip() in ("inactive", "failed"))
    c.events.clear()
    t0 = time.time()
    c.call("SetTunnelActive", name="awg-hang", active=True)
    ev = c.wait_event(lambda e: e.get("event") == "TunnelStateChanged" and e["name"] == "awg-hang" and e["error"], 120)
    check("activation times out with a clear error", ev is not None and "Timed out" in ev["error"] and time.time() - t0 < 100, ev)
    check("timed-out unit is stopped", sh("systemctl is-active awg-quick@awg-hang").stdout.strip() in ("inactive", "failed"))
    c.call("RemoveTunnel", name="awg-hang")
    open("/etc/resolv.conf", "w").write(resolv_backup)

    log = c.call("GetLog")["result"]
    check("log mirrors awg-quick commands", "[#] " in log, log[-400:])
    check("log records lifecycle", "Tunnel is up" in log and "Tunnel removed" in log)

    passed = sum(1 for _, ok in RESULTS if ok)
    print(f"\n{passed}/{len(RESULTS)} checks passed")
    sys.exit(0 if passed == len(RESULTS) else 1)


if __name__ == "__main__":
    main()
