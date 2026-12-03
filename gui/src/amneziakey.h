// SPDX-License-Identifier: MIT OR Apache-2.0
// Decodes AmneziaVPN connection keys ("vpn://...") into awg-quick configs.
#pragma once

#include <QString>

namespace AmneziaKey {

struct Result {
    bool ok = false;
    QString error;       // EN, shown to the user
    QString config;      // [Interface]/[Peer] text
    QString suggestedName;
};

// Accepts a "vpn://" key, the bare base64url payload, the decoded JSON, or a
// plain .conf text. Only AmneziaWG/WireGuard containers can be imported.
Result decode(const QString &input);

bool looksLikeKey(const QString &input);

} // namespace AmneziaKey
