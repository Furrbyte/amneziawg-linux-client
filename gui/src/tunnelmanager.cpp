// SPDX-License-Identifier: MIT OR Apache-2.0
#include "tunnelmanager.h"

#include "amneziakey.h"
#include "awgkeys.h"
#include "daemonclient.h"
#include "ziparchive.h"

#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

constexpr qint64 kMaxConfigBytes = 256 * 1024;

QString awgTool()
{
    QString p = QStandardPaths::findExecutable(QStringLiteral("awg"));
    if (p.isEmpty())
        p = QStandardPaths::findExecutable(QStringLiteral("awg"), {QStringLiteral("/usr/bin"), QStringLiteral("/usr/sbin")});
    return p;
}

QString runAwg(const QStringList &args, const QByteArray &input = {})
{
    const QString tool = awgTool();
    if (tool.isEmpty())
        return {};
    QProcess p;
    p.start(tool, args);
    if (!p.waitForStarted(3000))
        return {};
    if (!input.isEmpty())
        p.write(input);
    p.closeWriteChannel();
    if (!p.waitForFinished(5000) || p.exitCode() != 0)
        return {};
    return QString::fromLatin1(p.readAllStandardOutput()).trimmed();
}

QJsonObject params(std::initializer_list<QPair<QString, QJsonValue>> list)
{
    QJsonObject o;
    for (const auto &kv : list)
        o.insert(kv.first, kv.second);
    return o;
}

} // namespace

TunnelManager::TunnelManager(QObject *parent)
    : QObject(parent)
    , m_client(new DaemonClient(this))
{
    connect(m_client, &DaemonClient::connectedChanged, this, &TunnelManager::onConnectedChanged);
    connect(m_client, &DaemonClient::event, this, &TunnelManager::onEvent);
    onConnectedChanged();
}

void TunnelManager::beginBusy()
{
    if (m_busy++ == 0)
        Q_EMIT busyChanged();
}

void TunnelManager::endBusy()
{
    if (m_busy > 0 && --m_busy == 0)
        Q_EMIT busyChanged();
}

void TunnelManager::setServiceAvailable(bool ok, const QString &error)
{
    if (ok == m_serviceAvailable && error == m_serviceError)
        return;
    m_serviceAvailable = ok;
    m_serviceError = error;
    Q_EMIT serviceAvailableChanged();
}

void TunnelManager::onConnectedChanged()
{
    if (!m_client->isConnected()) {
        setServiceAvailable(false, m_client->lastError());
        return;
    }
    setServiceAvailable(true);
    call(QStringLiteral("Subscribe"), {}, nullptr, nullptr);
    refresh();
    loadLog();
}

void TunnelManager::call(const QString &method, const QJsonObject &p, Ok ok, Fail fail, bool interactive)
{
    m_client->call(
        method, p,
        [ok](const QJsonValue &result) {
            if (ok)
                ok(result);
        },
        [this, fail](const QString &code, const QString &error) {
            if (code == QLatin1String("Disconnected"))
                setServiceAvailable(false, error);
            if (fail)
                fail(error);
        },
        interactive);
}

QString TunnelManager::globalState() const
{
    bool activating = false;
    for (const QVariant &v : m_tunnels) {
        const QString s = v.toMap().value(QStringLiteral("state")).toString();
        if (s == QLatin1String("active"))
            return s;
        if (s == QLatin1String("activating") || s == QLatin1String("deactivating"))
            activating = true;
    }
    return activating ? QStringLiteral("activating") : QStringLiteral("inactive");
}

QStringList TunnelManager::activeTunnels() const
{
    QStringList out;
    for (const QVariant &v : m_tunnels) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("state")).toString() == QLatin1String("active"))
            out << m.value(QStringLiteral("name")).toString();
    }
    return out;
}

void TunnelManager::refresh()
{
    onTunnelsChanged();
    call(QStringLiteral("GetInfo"), {},
         [this](const QJsonValue &r) {
             m_info = r.toObject().toVariantMap();
             Q_EMIT infoChanged();
         },
         nullptr);
}

void TunnelManager::onTunnelsChanged()
{
    call(QStringLiteral("ListTunnels"), {},
         [this](const QJsonValue &r) {
             m_tunnels = r.toArray().toVariantList();
             Q_EMIT tunnelsChanged();
         },
         nullptr);
}

void TunnelManager::onEvent(const QJsonObject &e)
{
    const QString type = e.value(QStringLiteral("event")).toString();
    if (type == QLatin1String("TunnelsChanged")) {
        onTunnelsChanged();
    } else if (type == QLatin1String("TunnelStateChanged")) {
        const QString name = e.value(QStringLiteral("name")).toString();
        const QString state = e.value(QStringLiteral("state")).toString();
        for (QVariant &v : m_tunnels) {
            QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("name")).toString() == name) {
                m.insert(QStringLiteral("state"), state);
                v = m;
            }
        }
        Q_EMIT tunnelsChanged();
        Q_EMIT tunnelStateChanged(name, state, e.value(QStringLiteral("error")).toString());
    } else if (type == QLatin1String("LogAppended")) {
        if (!m_log.isEmpty())
            m_log += QLatin1Char('\n');
        m_log += e.value(QStringLiteral("line")).toString();
        Q_EMIT logTextChanged();
    }
}

void TunnelManager::loadTunnel(const QString &name)
{
    call(QStringLiteral("GetTunnel"), params({{QStringLiteral("name"), name}}),
         [this, name](const QJsonValue &r) { Q_EMIT tunnelLoaded(name, r.toObject().toVariantMap()); },
         [this, name](const QString &err) {
             QVariantMap m;
             m.insert(QStringLiteral("name"), name);
             m.insert(QStringLiteral("error"), err);
             Q_EMIT tunnelLoaded(name, m);
         });
}

void TunnelManager::loadStatus(const QString &name)
{
    call(QStringLiteral("GetStatus"), params({{QStringLiteral("name"), name}}),
         [this, name](const QJsonValue &r) { Q_EMIT statusLoaded(name, r.toObject().toVariantMap()); }, nullptr);
}

void TunnelManager::loadLog()
{
    call(QStringLiteral("GetLog"), {},
         [this](const QJsonValue &r) {
             m_log = r.toString();
             Q_EMIT logTextChanged();
         },
         nullptr);
}

void TunnelManager::setActive(const QString &name, bool active)
{
    call(QStringLiteral("SetTunnelActive"), params({{QStringLiteral("name"), name}, {QStringLiteral("active"), active}}),
         nullptr,
         [this, active](const QString &err) {
             Q_EMIT operationFailed(active ? QStringLiteral("activate") : QStringLiteral("deactivate"), err);
         },
         true);
}

void TunnelManager::toggle(const QString &name)
{
    for (const QVariant &v : m_tunnels) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("name")).toString() == name) {
            setActive(name, m.value(QStringLiteral("state")).toString() == QLatin1String("inactive"));
            return;
        }
    }
}

void TunnelManager::fetchConfig(const QString &name)
{
    beginBusy();
    call(QStringLiteral("GetTunnelConfig"), params({{QStringLiteral("name"), name}}),
         [this, name](const QJsonValue &r) {
             endBusy();
             Q_EMIT configFetched(name, r.toString());
         },
         [this](const QString &err) {
             endBusy();
             Q_EMIT operationFailed(QStringLiteral("edit"), err);
         },
         true);
}

void TunnelManager::saveTunnel(const QString &oldName, const QString &newName, const QString &text)
{
    beginBusy();
    call(QStringLiteral("SaveTunnel"),
         params({{QStringLiteral("oldName"), oldName}, {QStringLiteral("newName"), newName}, {QStringLiteral("config"), text}}),
         [this, newName](const QJsonValue &) {
             endBusy();
             Q_EMIT saveFinished(true, QString(), newName);
             onTunnelsChanged();
         },
         [this, newName](const QString &err) {
             endBusy();
             Q_EMIT saveFinished(false, err, newName);
         },
         true);
}

void TunnelManager::removeTunnels(const QStringList &names)
{
    if (names.isEmpty())
        return;
    QStringList rest = names;
    const QString name = rest.takeFirst();
    beginBusy();
    call(QStringLiteral("RemoveTunnel"), params({{QStringLiteral("name"), name}}),
         [this, rest](const QJsonValue &) {
             endBusy();
             removeTunnels(rest);
         },
         [this](const QString &err) {
             endBusy();
             Q_EMIT operationFailed(QStringLiteral("remove"), err);
         },
         true);
}

void TunnelManager::setAutostart(const QString &name, bool enabled)
{
    call(QStringLiteral("SetAutostart"), params({{QStringLiteral("name"), name}, {QStringLiteral("enabled"), enabled}}),
         [this](const QJsonValue &) { onTunnelsChanged(); },
         [this](const QString &err) {
             onTunnelsChanged();
             Q_EMIT operationFailed(QStringLiteral("autostart"), err);
         },
         true);
}

// ---------------------------------------------------------------------------
// Import / export

QVariantMap TunnelManager::decodeImport(const QString &text) const
{
    QVariantMap out;
    const AmneziaKey::Result r = AmneziaKey::decode(text);
    out.insert(QStringLiteral("ok"), r.ok);
    out.insert(QStringLiteral("error"), r.error);
    out.insert(QStringLiteral("config"), r.config);
    out.insert(QStringLiteral("name"), uniqueName(r.suggestedName.isEmpty() ? QStringLiteral("amnezia") : r.suggestedName));
    return out;
}

void TunnelManager::importFiles(const QList<QUrl> &urls)
{
    QList<QVariantMap> queue;
    QStringList errors;
    QStringList reserved;
    auto add = [&](const QString &baseName, const QByteArray &data) {
        const QString text = QString::fromUtf8(data);
        const AmneziaKey::Result r = AmneziaKey::decode(text);
        if (!r.ok) {
            errors << QStringLiteral("%1: %2").arg(baseName, r.error);
            return;
        }
        // File names win over names embedded in keys, as in the Windows client.
        QString base = r.suggestedName.isEmpty() || text.contains(QLatin1String("[Interface]"))
            ? AwgKeys::sanitizeTunnelName(QFileInfo(baseName).completeBaseName())
            : r.suggestedName;
        QString name = uniqueName(base);
        for (int i = 2; reserved.contains(name); ++i)
            name = uniqueName(base.left(AwgKeys::kMaxNameLength - 2) + QString::number(i));
        reserved << name;
        QVariantMap item;
        item.insert(QStringLiteral("name"), name);
        item.insert(QStringLiteral("config"), r.config);
        item.insert(QStringLiteral("source"), baseName);
        queue << item;
    };

    for (const QUrl &url : urls) {
        const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            errors << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), f.errorString());
            continue;
        }
        if (f.size() > 16 * 1024 * 1024) {
            errors << QStringLiteral("%1: file is too large").arg(QFileInfo(path).fileName());
            continue;
        }
        const QByteArray data = f.readAll();
        if (path.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive) || data.startsWith("PK\x03\x04")) {
            QList<ZipArchive::Entry> entries;
            QString err;
            if (!ZipArchive::read(data, &entries, &err)) {
                errors << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), err);
                continue;
            }
            int found = 0;
            for (const auto &e : entries) {
                if (!e.first.endsWith(QLatin1String(".conf"), Qt::CaseInsensitive))
                    continue;
                ++found;
                add(QFileInfo(e.first).fileName(), e.second);
            }
            if (!found)
                errors << QStringLiteral("%1: no configuration files were found").arg(QFileInfo(path).fileName());
            continue;
        }
        add(QFileInfo(path).fileName(), data);
    }
    const int total = queue.size() + errors.size();
    if (queue.isEmpty()) {
        Q_EMIT importFinished(0, total, errors, QString());
        return;
    }
    beginBusy();
    importNext(queue, 0, total, errors, QString());
}

void TunnelManager::importConfigs(const QVariantList &items)
{
    QList<QVariantMap> queue;
    for (const QVariant &v : items)
        queue << v.toMap();
    if (queue.isEmpty())
        return;
    beginBusy();
    importNext(queue, 0, queue.size(), {}, QString());
}

void TunnelManager::importNext(QList<QVariantMap> queue, int imported, int total, QStringList errors, QString lastName)
{
    if (queue.isEmpty()) {
        endBusy();
        onTunnelsChanged();
        Q_EMIT importFinished(imported, total, errors, lastName);
        return;
    }
    const QVariantMap item = queue.takeFirst();
    const QString name = item.value(QStringLiteral("name")).toString();
    const QString label = item.value(QStringLiteral("source"), name).toString();
    call(QStringLiteral("SaveTunnel"),
         params({{QStringLiteral("oldName"), QString()},
                 {QStringLiteral("newName"), name},
                 {QStringLiteral("config"), item.value(QStringLiteral("config")).toString()}}),
         [=, this](const QJsonValue &) { importNext(queue, imported + 1, total, errors, name); },
         [=, this](const QString &err) mutable {
             errors << QStringLiteral("%1: %2").arg(label, err);
             // Stop asking for a password again after the user cancelled.
             if (err.contains(QLatin1String("cancelled")) || err.contains(QLatin1String("Not authorized"))) {
                 for (const QVariantMap &rest : queue)
                     errors << QStringLiteral("%1: skipped").arg(rest.value(QStringLiteral("source"), rest.value(QStringLiteral("name"))).toString());
                 queue.clear();
             }
             importNext(queue, imported, total, errors, lastName);
         },
         true);
}

void TunnelManager::exportZip(const QUrl &target)
{
    QStringList names;
    for (const QVariant &v : m_tunnels)
        names << v.toMap().value(QStringLiteral("name")).toString();
    if (names.isEmpty()) {
        Q_EMIT exportFinished(false, QStringLiteral("There are no tunnels to export."));
        return;
    }
    beginBusy();
    exportNext(names, {}, target);
}

void TunnelManager::exportNext(QStringList names, QList<QPair<QString, QByteArray>> collected, QUrl target)
{
    if (names.isEmpty()) {
        endBusy();
        QSaveFile out(target.isLocalFile() ? target.toLocalFile() : target.toString());
        if (!out.open(QIODevice::WriteOnly)) {
            Q_EMIT exportFinished(false, out.errorString());
            return;
        }
        out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        out.write(ZipArchive::write(collected));
        if (!out.commit()) {
            Q_EMIT exportFinished(false, out.errorString());
            return;
        }
        Q_EMIT exportFinished(true, QString::number(collected.size()));
        return;
    }
    const QString name = names.takeFirst();
    call(QStringLiteral("GetTunnelConfig"), params({{QStringLiteral("name"), name}}),
         [=, this](const QJsonValue &r) mutable {
             collected.append({name + QStringLiteral(".conf"), r.toString().toUtf8()});
             exportNext(names, collected, target);
         },
         [this](const QString &err) {
             endBusy();
             Q_EMIT exportFinished(false, err);
         },
         true);
}

bool TunnelManager::saveLog(const QUrl &target) const
{
    QSaveFile out(target.isLocalFile() ? target.toLocalFile() : target.toString());
    if (!out.open(QIODevice::WriteOnly))
        return false;
    out.write(m_log.toUtf8() + '\n');
    return out.commit();
}

// ---------------------------------------------------------------------------
// Helpers

void TunnelManager::validate(const QString &text)
{
    call(QStringLiteral("Validate"), params({{QStringLiteral("config"), text}}),
         [this, text](const QJsonValue &r) { Q_EMIT validationResult(text, r.toObject().toVariantMap()); }, nullptr);
}

QVariantMap TunnelManager::generateKeypair() const
{
    QVariantMap out;
    const QString priv = runAwg({QStringLiteral("genkey")});
    out.insert(QStringLiteral("privateKey"), priv);
    out.insert(QStringLiteral("publicKey"), priv.isEmpty() ? QString() : publicKeyFor(priv));
    return out;
}

QString TunnelManager::publicKeyFor(const QString &privateKey) const
{
    if (!AwgKeys::isBase64Key(privateKey.trimmed()))
        return {};
    return runAwg({QStringLiteral("pubkey")}, privateKey.trimmed().toLatin1() + '\n');
}

QString TunnelManager::emptyTunnelTemplate(const QString &privateKey) const
{
    return QStringLiteral(
               "[Interface]\n"
               "PrivateKey = %1\n"
               "# Address = 10.8.1.2/32\n"
               "# DNS = 1.1.1.1, 1.0.0.1\n"
               "# AmneziaWG obfuscation, must match the server (Jc/Jmin/Jmax may differ):\n"
               "# Jc = 4\n"
               "# Jmin = 40\n"
               "# Jmax = 70\n"
               "# S1 = 0\n"
               "# S2 = 0\n"
               "# H1 = 1\n"
               "# H2 = 2\n"
               "# H3 = 3\n"
               "# H4 = 4\n"
               "\n"
               "# [Peer]\n"
               "# PublicKey = <server public key>\n"
               "# AllowedIPs = 0.0.0.0/0, ::/0\n"
               "# Endpoint = vpn.example.com:51820\n"
               "# PersistentKeepalive = 25\n")
        .arg(privateKey);
}

bool TunnelManager::isValidName(const QString &name) const
{
    return AwgKeys::isValidTunnelName(name);
}

QString TunnelManager::uniqueName(const QString &base) const
{
    QStringList existing;
    for (const QVariant &v : m_tunnels)
        existing << v.toMap().value(QStringLiteral("name")).toString();
    QString b = AwgKeys::sanitizeTunnelName(base);
    if (!existing.contains(b))
        return b;
    for (int i = 2; i < 1000; ++i) {
        const QString suffix = QString::number(i);
        const QString candidate = b.left(AwgKeys::kMaxNameLength - suffix.size()) + suffix;
        if (!existing.contains(candidate))
            return candidate;
    }
    return b;
}

QString TunnelManager::readTextFile(const QUrl &url) const
{
    QFile f(url.isLocalFile() ? url.toLocalFile() : url.toString());
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxConfigBytes)
        return {};
    return QString::fromUtf8(f.readAll());
}

QString TunnelManager::clipboardText() const
{
    return QGuiApplication::clipboard()->text();
}

void TunnelManager::copyToClipboard(const QString &text) const
{
    QGuiApplication::clipboard()->setText(text);
}

QString TunnelManager::formatBytes(qint64 bytes) const
{
    const bool ru = QLocale().language() == QLocale::Russian;
    static const char *en[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    static const char *rus[] = {"Б", "КиБ", "МиБ", "ГиБ", "ТиБ"};
    double v = double(bytes);
    int unit = 0;
    while (v >= 1024.0 && unit < 4) {
        v /= 1024.0;
        ++unit;
    }
    const QString num = unit == 0 ? QString::number(bytes) : QLocale().toString(v, 'f', 2);
    return num + QLatin1Char(' ') + QString::fromUtf8(ru ? rus[unit] : en[unit]);
}
