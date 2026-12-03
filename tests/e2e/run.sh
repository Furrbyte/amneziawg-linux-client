#!/bin/bash
# Runs the daemon E2E suite from a clean state (inside the test machine, as root).
set -euo pipefail
cd "$(dirname "$0")"
for u in $(systemctl list-units --plain --no-legend 'awg-quick@*' | awk '{print $1}'); do systemctl stop "$u"; done
for u in $(systemctl list-unit-files --plain --no-legend 'awg-quick@*' 2>/dev/null | awk '$1 ~ /@.+\./ {print $1}'); do systemctl disable "$u" >/dev/null 2>&1 || true; done
rm -f /etc/amnezia/amneziawg/*.conf
# Leftovers of tunnels torn down without their config (e.g. after a crash).
for t in $(nft list tables 2>/dev/null | awk '/wg-quick-/ {print $3}'); do nft delete table ip "$t" 2>/dev/null || true; done
while ip rule show | grep -q 'lookup 51820'; do ip rule del table 51820 2>/dev/null || ip rule del table main suppress_prefixlength 0 2>/dev/null || break; done
ip rule del table main suppress_prefixlength 0 2>/dev/null || true
# The GUI test grants "tester" access; the daemon test expects it denied.
[[ -e /etc/polkit-1/rules.d/50-e2e-tester.rules ]] && mv /etc/polkit-1/rules.d/50-e2e-tester.rules /root/50-e2e-tester.rules.off
systemctl restart furrbyte-awgd.socket
./setup-server.sh /root/client.conf
python3 ./test_daemon.py /root/client.conf
