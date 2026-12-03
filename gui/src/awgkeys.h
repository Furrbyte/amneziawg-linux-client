// SPDX-License-Identifier: MIT OR Apache-2.0
// Lightweight helpers shared by the GUI. Authoritative validation happens in
// furrbyte-awgd (Rust); these only drive naming and editor highlighting.
#pragma once

#include <QString>
#include <QStringList>

namespace AwgKeys {

constexpr int kMaxNameLength = 15;

bool isValidTunnelName(const QString &name);
QString sanitizeTunnelName(const QString &raw);
bool isBase64Key(const QString &value);
const QStringList &obfuscationKeys();
// Canonical spelling of a known key in [Interface] or [Peer], empty if unknown.
QString canonicalKey(bool peerSection, const QString &key);

} // namespace AwgKeys
