// SPDX-License-Identifier: MIT OR Apache-2.0
#include "amneziakey.h"

#include "awgkeys.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>

namespace AmneziaKey {

namespace {

// AmneziaVPN defaults used when a key does not carry its own resolvers.
const QString kDefaultDns1 = QStringLiteral("1.1.1.1");
const QString kDefaultDns2 = QStringLiteral("1.0.0.1");

QString jsonString(const QJsonValue &v)
{
    if (v.isString())
        return v.toString().trimmed();
    if (v.isDouble())
        return QString::number(qint64(v.toDouble()));
    return {};
}

QJsonObject parseObject(const QByteArray &bytes)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return {};
    return doc.object();
}

QString buildFromFields(const QJsonObject &last, const QString &dns1, const QString &dns2)
{
    const QString priv = jsonString(last.value(QStringLiteral("client_priv_key")));
    const QString ip = jsonString(last.value(QStringLiteral("client_ip")));
    const QString serverPub = jsonString(last.value(QStringLiteral("server_pub_key")));
    const QString host = jsonString(last.value(QStringLiteral("hostName")));
    const QString port = jsonString(last.value(QStringLiteral("port")));
    if (priv.isEmpty() || ip.isEmpty() || serverPub.isEmpty() || host.isEmpty() || port.isEmpty())
        return {};

    QStringList out;
    out << QStringLiteral("[Interface]");
    out << QStringLiteral("PrivateKey = %1").arg(priv);
    out << QStringLiteral("Address = %1").arg(ip.contains(QLatin1Char('/')) ? ip : ip + QStringLiteral("/32"));
    QStringList dns;
    for (const QString &d : {dns1, dns2})
        if (!d.isEmpty())
            dns << d;
    if (!dns.isEmpty())
        out << QStringLiteral("DNS = %1").arg(dns.join(QStringLiteral(", ")));
    const QString mtu = jsonString(last.value(QStringLiteral("mtu")));
    if (!mtu.isEmpty())
        out << QStringLiteral("MTU = %1").arg(mtu);
    for (const QString &k : AwgKeys::obfuscationKeys()) {
        const QString v = jsonString(last.value(k));
        if (!v.isEmpty())
            out << QStringLiteral("%1 = %2").arg(k, v);
    }
    out << QString();
    out << QStringLiteral("[Peer]");
    out << QStringLiteral("PublicKey = %1").arg(serverPub);
    const QString psk = jsonString(last.value(QStringLiteral("psk_key")));
    if (!psk.isEmpty())
        out << QStringLiteral("PresharedKey = %1").arg(psk);
    QStringList allowed;
    for (const QJsonValue &v : last.value(QStringLiteral("allowed_ips")).toArray())
        if (!v.toString().trimmed().isEmpty())
            allowed << v.toString().trimmed();
    if (allowed.isEmpty())
        allowed << QStringLiteral("0.0.0.0/0") << QStringLiteral("::/0");
    out << QStringLiteral("AllowedIPs = %1").arg(allowed.join(QStringLiteral(", ")));
    const QString hostPart = host.contains(QLatin1Char(':')) ? QStringLiteral("[%1]").arg(host) : host;
    out << QStringLiteral("Endpoint = %1:%2").arg(hostPart, port);
    const QString keepalive = jsonString(last.value(QStringLiteral("persistent_keep_alive")));
    out << QStringLiteral("PersistentKeepalive = %1").arg(keepalive.isEmpty() ? QStringLiteral("25") : keepalive);
    out << QString();
    return out.join(QLatin1Char('\n'));
}

Result fromAmneziaJson(const QJsonObject &root)
{
    Result r;
    QString dns1 = jsonString(root.value(QStringLiteral("dns1")));
    QString dns2 = jsonString(root.value(QStringLiteral("dns2")));
    if (dns1.isEmpty())
        dns1 = kDefaultDns1;
    if (dns2.isEmpty())
        dns2 = kDefaultDns2;

    if (root.contains(QStringLiteral("api_key")) || root.contains(QStringLiteral("auth_data"))) {
        r.error = QStringLiteral("This is an Amnezia Premium/Free subscription key. It has to be activated in the "
                                 "official AmneziaVPN app; export the AmneziaWG config from there and import that file.");
        return r;
    }

    const QJsonArray containers = root.value(QStringLiteral("containers")).toArray();
    const QString preferred = root.value(QStringLiteral("defaultContainer")).toString();
    QJsonObject chosen;
    QString chosenProto;
    for (int pass = 0; pass < 2 && chosen.isEmpty(); ++pass) {
        for (const QJsonValue &cv : containers) {
            const QJsonObject c = cv.toObject();
            if (pass == 0 && !preferred.isEmpty() && c.value(QStringLiteral("container")).toString() != preferred)
                continue;
            for (const QString &proto : {QStringLiteral("awg"), QStringLiteral("wireguard")}) {
                if (c.value(proto).isObject()) {
                    chosen = c.value(proto).toObject();
                    chosenProto = proto;
                    break;
                }
            }
            if (!chosen.isEmpty())
                break;
        }
    }
    if (chosen.isEmpty()) {
        if (root.contains(QStringLiteral("hostName")) && root.contains(QStringLiteral("password")))
            r.error = QStringLiteral("This key grants full server administration access, not a VPN connection. "
                                     "Share a connection from AmneziaVPN instead.");
        else
            r.error = QStringLiteral("The key contains no AmneziaWG or WireGuard connection (OpenVPN/XRay/Cloak "
                                     "connections are not supported by this app).");
        return r;
    }

    QJsonObject last;
    const QJsonValue lastValue = chosen.value(QStringLiteral("last_config"));
    if (lastValue.isString())
        last = parseObject(lastValue.toString().toUtf8());
    else if (lastValue.isObject())
        last = lastValue.toObject();
    if (last.isEmpty()) {
        r.error = QStringLiteral("The key does not contain a client configuration (it may describe a server "
                                 "without generated clients).");
        return r;
    }

    QString conf = last.value(QStringLiteral("config")).toString();
    if (!conf.isEmpty()) {
        conf.replace(QStringLiteral("$PRIMARY_DNS"), dns1);
        conf.replace(QStringLiteral("$SECONDARY_DNS"), dns2);
    } else {
        conf = buildFromFields(last, dns1, dns2);
    }
    if (conf.trimmed().isEmpty()) {
        r.error = QStringLiteral("The key's %1 section is incomplete.").arg(chosenProto);
        return r;
    }
    QString description = root.value(QStringLiteral("description")).toString();
    if (description.isEmpty())
        description = jsonString(root.value(QStringLiteral("hostName")));
    r.ok = true;
    r.config = conf;
    r.suggestedName = AwgKeys::sanitizeTunnelName(description.isEmpty() ? QStringLiteral("amnezia") : description);
    return r;
}

} // namespace

bool looksLikeKey(const QString &input)
{
    const QString t = input.trimmed();
    return t.startsWith(QLatin1String("vpn://"), Qt::CaseInsensitive);
}

Result decode(const QString &input)
{
    Result r;
    QString text = input.trimmed();
    if (text.isEmpty()) {
        r.error = QStringLiteral("Nothing to import.");
        return r;
    }

    if (text.contains(QLatin1String("[Interface]"), Qt::CaseInsensitive)) {
        r.ok = true;
        r.config = text + QLatin1Char('\n');
        return r;
    }

    if (text.startsWith(QLatin1Char('{'))) {
        const QJsonObject obj = parseObject(text.toUtf8());
        if (!obj.isEmpty())
            return fromAmneziaJson(obj);
    }

    if (text.startsWith(QLatin1String("vpn://"), Qt::CaseInsensitive))
        text = text.mid(6);
    // Keys are often wrapped when pasted from messengers.
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    text.remove(ws);

    const QByteArray raw = QByteArray::fromBase64(text.toLatin1(),
                                                  QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    if (raw.size() < 8) {
        r.error = QStringLiteral("This does not look like an AmneziaVPN key or a config file.");
        return r;
    }
    // AmneziaVPN uses qCompress(): 4-byte big-endian size + zlib stream.
    QByteArray json = qUncompress(raw);
    if (json.isEmpty())
        json = raw;
    const QJsonObject obj = parseObject(json);
    // The JSON may embed a config, so only treat non-JSON payloads as raw configs.
    if (obj.isEmpty() && json.contains("[Interface]")) {
        r.ok = true;
        r.config = QString::fromUtf8(json);
        return r;
    }
    if (obj.isEmpty()) {
        r.error = QStringLiteral("The key is damaged or truncated (could not decode it).");
        return r;
    }
    return fromAmneziaJson(obj);
}

} // namespace AmneziaKey
