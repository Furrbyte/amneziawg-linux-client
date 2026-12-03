// SPDX-License-Identifier: MIT OR Apache-2.0
#include "awgkeys.h"

#include <QRegularExpression>

namespace AwgKeys {

namespace {

const QStringList kInterface = {
    QStringLiteral("PrivateKey"), QStringLiteral("ListenPort"), QStringLiteral("FwMark"),
    QStringLiteral("Address"),    QStringLiteral("DNS"),        QStringLiteral("MTU"),
    QStringLiteral("Table"),      QStringLiteral("PreUp"),      QStringLiteral("PostUp"),
    QStringLiteral("PreDown"),    QStringLiteral("PostDown"),   QStringLiteral("SaveConfig"),
};

const QStringList kPeer = {
    QStringLiteral("PublicKey"), QStringLiteral("PresharedKey"),        QStringLiteral("AllowedIPs"),
    QStringLiteral("Endpoint"),  QStringLiteral("PersistentKeepalive"), QStringLiteral("AdvancedSecurity"),
};

} // namespace

const QStringList &obfuscationKeys()
{
    static const QStringList keys = {
        QStringLiteral("Jc"), QStringLiteral("Jmin"), QStringLiteral("Jmax"),
        QStringLiteral("S1"), QStringLiteral("S2"), QStringLiteral("S3"), QStringLiteral("S4"),
        QStringLiteral("H1"), QStringLiteral("H2"), QStringLiteral("H3"), QStringLiteral("H4"),
        QStringLiteral("I1"), QStringLiteral("I2"), QStringLiteral("I3"), QStringLiteral("I4"), QStringLiteral("I5"),
        QStringLiteral("HeaderProtectionKey"), QStringLiteral("ContentPaddingAddition"),
        QStringLiteral("RekeyAfterTime"), QStringLiteral("RekeyTimeout"), QStringLiteral("RejectAfterTime"),
        QStringLiteral("KeepaliveTimeout"), QStringLiteral("MaxHandshakeAttempts"),
        QStringLiteral("RandomTrailers"), QStringLiteral("DisableCookies"),
    };
    return keys;
}

bool isValidTunnelName(const QString &name)
{
    static const QRegularExpression re(QStringLiteral("^[a-zA-Z0-9_=+.-]{1,15}$"));
    return re.match(name).hasMatch() && name != QLatin1String(".") && name != QLatin1String("..");
}

QString sanitizeTunnelName(const QString &raw)
{
    QString out;
    for (const QChar c : raw.trimmed()) {
        const bool ok = (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
            || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || QStringLiteral("_=+.-").contains(c);
        if (ok)
            out += c;
        else if (!out.endsWith(QLatin1Char('_')))
            out += QLatin1Char('_');
    }
    while (out.startsWith(QLatin1Char('_')) || out.startsWith(QLatin1Char('.')))
        out.remove(0, 1);
    out = out.left(kMaxNameLength);
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("awg0") : out;
}

bool isBase64Key(const QString &value)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw480]=$"));
    return re.match(value).hasMatch();
}

QString canonicalKey(bool peerSection, const QString &key)
{
    const QStringList lists[] = {peerSection ? kPeer : kInterface, peerSection ? QStringList() : obfuscationKeys()};
    for (const QStringList &list : lists)
        for (const QString &k : list)
            if (k.compare(key, Qt::CaseInsensitive) == 0)
                return k;
    return {};
}

} // namespace AwgKeys
