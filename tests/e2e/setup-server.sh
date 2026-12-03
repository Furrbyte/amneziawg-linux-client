#!/bin/bash
# Creates a disposable AmneziaWG server in network namespace "awgsrv" reachable
# at 10.99.0.2:51820 over a veth pair, using amneziawg-go (userspace) so no
# kernel module is required. Writes a matching client config to $1.
#
# Usage: setup-server.sh /path/to/client.conf [teardown]
set -euo pipefail

CLIENT_CONF="${1:?client config output path}"
NS=awgsrv

teardown() {
	ip netns pids "$NS" 2>/dev/null | xargs -r kill 2>/dev/null || true
	ip netns del "$NS" 2>/dev/null || true
	ip link del veth-awgcli 2>/dev/null || true
}
if [[ ${2:-} == teardown ]]; then
	teardown
	exit 0
fi
teardown

SRV_PRIV="$(awg genkey)"; SRV_PUB="$(awg pubkey <<<"$SRV_PRIV")"
CLI_PRIV="$(awg genkey)"; CLI_PUB="$(awg pubkey <<<"$CLI_PRIV")"
PSK="$(awg genpsk)"

ip netns add "$NS"
ip link add veth-awgcli type veth peer name veth-awgsrv
ip link set veth-awgsrv netns "$NS"
ip addr add 10.99.0.1/24 dev veth-awgcli
ip link set veth-awgcli up
ip -n "$NS" addr add 10.99.0.2/24 dev veth-awgsrv
ip -n "$NS" link set veth-awgsrv up
ip -n "$NS" link set lo up
# A "remote internet" address that is only reachable through the tunnel.
ip -n "$NS" addr add 203.0.113.10/32 dev lo

# Obfuscation parameters: must be identical on both sides (Jc/Jmin/Jmax may differ).
OBF="Jc = 5
Jmin = 40
Jmax = 90
S1 = 37
S2 = 61
S3 = 18
S4 = 7
H1 = 1012345671-1012345690
H2 = 1112345671-1112345690
H3 = 1212345671-1212345690
H4 = 1312345671-1312345690
I1 = <b 0xc6000000010843290a47ba8ba2ed000044d0><r 64>"

SRV_CONF="$(mktemp)"
cat >"$SRV_CONF" <<EOF
[Interface]
PrivateKey = $SRV_PRIV
ListenPort = 51820
$OBF

[Peer]
PublicKey = $CLI_PUB
PresharedKey = $PSK
AllowedIPs = 10.66.0.2/32
EOF

# Run amneziawg-go in the foreground as a detached child of this namespace.
ip netns exec "$NS" env WG_PROCESS_FOREGROUND=1 setsid amneziawg-go awg-srv0 </dev/null >/tmp/awg-srv0.log 2>&1 &
for _ in $(seq 50); do
	ip -n "$NS" link show awg-srv0 >/dev/null 2>&1 && [[ -S /run/amneziawg/awg-srv0.sock ]] && break
	sleep 0.1
done
ip netns exec "$NS" awg setconf awg-srv0 "$SRV_CONF"
rm -f "$SRV_CONF"
ip -n "$NS" addr add 10.66.0.1/24 dev awg-srv0
ip -n "$NS" link set awg-srv0 mtu 1380 up

cat >"$CLIENT_CONF" <<EOF
[Interface]
PrivateKey = $CLI_PRIV
Address = 10.66.0.2/32
DNS = 10.66.0.1
MTU = 1380
$OBF

[Peer]
PublicKey = $SRV_PUB
PresharedKey = $PSK
AllowedIPs = 0.0.0.0/0
Endpoint = 10.99.0.2:51820
PersistentKeepalive = 25
EOF
chmod 600 "$CLIENT_CONF"
echo "server up: $SRV_PUB"
