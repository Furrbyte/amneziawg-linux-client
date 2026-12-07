# AmneziaWG for Linux (Furrbyte)

A desktop client for [AmneziaWG](https://docs.amnezia.org/documentation/amnezia-wg/) tunnels on Linux:
WireGuard with DPI-resistant obfuscation. It works the way the
[Windows client](https://github.com/amnezia-vpn/amneziawg-windows-client) does, so you never have
to type `awg-quick` in a terminal.

It ships with [Furrbyte Linux](https://github.com/Furrbyte/FurrbyteOS) and runs on any systemd + polkit
distribution with Qt 6.5+ and [amneziawg-tools](https://github.com/amnezia-vpn/amneziawg-tools).

| Tunnel status | Editor | `vpn://` import |
| --- | --- | --- |
| ![Connected tunnel](docs/screenshots/main.png) | ![Config editor](docs/screenshots/editor.png) | ![vpn:// import](docs/screenshots/import.png) |

## Features

- **Import** `.conf` files, `.zip` bundles and **AmneziaVPN `vpn://` connection keys**. You can paste a
  key, drop files onto the window, or pass them on the command line.
- **Connect and disconnect** with one click from the window or the **tray icon**. Only one tunnel is
  active at a time by default.
- **Live status**: endpoint, latest handshake, received/sent traffic, plus the AmneziaWG obfuscation
  parameters in use (Jc/Jmin/Jmax, S1–S4, H1–H4, I1–I5, AWG 3.x extras).
- **Editor** with syntax highlighting, live validation and public-key display. Adding an empty tunnel
  generates a fresh key pair.
- **Start at boot** per tunnel (`awg-quick@.service`), and an optional tray icon at login.
- **Export** all tunnels to a zip file, and a **log** of everything the service did.
- English and Russian UI (follows the system locale, or set it in the menu).

## How it works

```
furrbyte-amneziawg (Qt/QML, runs as you)
        │  JSON over /run/furrbyte-amneziawg.sock  (SO_PEERCRED)
        ▼
furrbyte-awgd (Rust, root, socket-activated)  ──pkcheck──▶  polkit
        │  validates configs, owns /etc/amnezia/amneziawg (0700/0600)
        ▼
systemctl start awg-quick@<name>  →  awg-quick  →  amneziawg.ko (or amneziawg-go)
```

- The **daemon** (`daemon/`, Rust) is the only privileged part. It strictly parses every config:
  known keys only, key/IP/endpoint formats, AmneziaWG ranges, Jmin ≤ Jmax, unique H1–H4. It **refuses
  `PreUp/PostUp/PreDown/PostDown`** because those run as root, unless an admin sets
  `AllowScripts=true` in `/etc/furrbyte/amneziawg.conf`. It never spawns a shell.
- **polkit actions** (`data/polkit/org.furrbyte.amneziawg.policy`):
  - `view` (list and status) and `toggle` (connect/disconnect) are allowed for the active local
    session, like NetworkManager connections.
  - `manage` (import, edit, export, delete, start at boot) needs admin authentication, kept for a few
    minutes.
- **DNS**: a `resolvconf` shim makes `awg-quick` use **systemd-resolved**. It sets per-link DNS with a
  `~.` routing domain, so lookups don't leak outside the tunnel. Without resolved it falls back to a
  real resolvconf, then to `/etc/resolv.conf`.
- **Routing loops**: configs made for Windows often use `AllowedIPs = 0.0.0.0/1, 128.0.0.0/1` instead
  of `0.0.0.0/0`. awg-quick puts those routes in the main table, so packets to the server go back into
  the tunnel. The AmneziaWG kernel module has no loop check and re-encrypts them forever: gigabytes
  "sent", 92 bytes received. When a server lies inside such routes, an `awg-quick@` drop-in
  (`furrbyte-awgd --route-guard`) pins the path to the server before `awg-quick up`. It then moves
  the tunnel routes into an fwmark table, the same way awg-quick handles `/0`. Full tunnels also need
  `CONFIG_NF_CONNTRACK_MARK` in the kernel.
- Hanging endpoint resolution is cut off after 45 s with a clear error, and an activation can be
  cancelled.

## Building

Requirements: CMake ≥ 3.24, Qt ≥ 6.5 (Core, Gui, Widgets, Network, Qml, Quick, QuickControls2),
zlib, Rust ≥ 1.80. At runtime you also need amneziawg-tools, polkit, systemd and the AmneziaWG kernel
module or `amneziawg-go`.

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build                       # GUI unit tests (vpn:// keys, zip)
cargo test --manifest-path daemon/Cargo.toml # config validator tests
sudo cmake --install build
sudo systemctl daemon-reload
sudo systemctl enable --now furrbyte-awgd.socket
```

For offline distro builds, vendor the crates and pass `-DCARGO_FLAGS="--frozen --offline"`.

## End-to-end tests

`tests/e2e/` starts a real AmneziaWG server (amneziawg-go, full obfuscation including I1 and H ranges)
in a network namespace and drives the daemon through its socket. It checks import and validation,
polkit denial, activation through `awg-quick@`, a handshake and traffic through a full tunnel,
systemd-resolved DNS, editing a live tunnel, rename, start at boot, cancellation, timeouts and
removal. Run it as root in a disposable systemd machine:

```sh
tests/e2e/run.sh     # 59 checks
```

## Russian quick start

Download a `.conf` or a `vpn://` key from AmneziaVPN, open **AmneziaWG** from the application menu,
then click **Добавить туннель → Импорт…** (or just drag the file onto the window), then
**Подключить**. You don't need a terminal or `sudo`. A password is requested only when importing or
editing a tunnel.

## License

MIT OR Apache-2.0. AmneziaWG and amneziawg-tools are projects of the Amnezia team; this client is not
affiliated with them. Official Amnezia services are available only at amnezia.org.
