// SPDX-License-Identifier: MIT OR Apache-2.0
#include "daemonclient.h"

#include <QJsonDocument>

namespace {
const QString kSocketPath = QStringLiteral(FURRBYTE_AWG_SOCKET);
}

DaemonClient::DaemonClient(QObject *parent)
    : QObject(parent)
{
    m_retry.setInterval(2000);
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &DaemonClient::connectNow);
    connect(&m_socket, &QLocalSocket::connected, this, [this]() {
        m_lastError.clear();
        for (const QByteArray &line : std::as_const(m_queued))
            m_socket.write(line);
        m_queued.clear();
        Q_EMIT connectedChanged();
    });
    connect(&m_socket, &QLocalSocket::disconnected, this, [this]() {
        m_buffer.clear();
        failAll(QStringLiteral("The connection to the AmneziaWG service was lost."));
        Q_EMIT connectedChanged();
        m_retry.start();
    });
    connect(&m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError err) {
        if (err == QLocalSocket::PeerClosedError)
            return;
        m_lastError = err == QLocalSocket::ServerNotFoundError || err == QLocalSocket::ConnectionRefusedError
            ? QStringLiteral("The AmneziaWG system service (furrbyte-awgd) is not running. "
                             "Install the furrbyte-amneziawg package or run: systemctl enable --now furrbyte-awgd.socket")
            : m_socket.errorString();
        if (m_socket.state() == QLocalSocket::UnconnectedState) {
            failAll(m_lastError);
            Q_EMIT connectedChanged();
            m_retry.start();
        }
    });
    connect(&m_socket, &QLocalSocket::readyRead, this, &DaemonClient::onReadyRead);
    connectNow();
}

void DaemonClient::connectNow()
{
    if (m_socket.state() != QLocalSocket::UnconnectedState)
        return;
    m_socket.connectToServer(kSocketPath);
}

void DaemonClient::call(const QString &method, const QJsonObject &params, Ok ok, Fail fail, bool interactive)
{
    const qint64 id = m_nextId++;
    QJsonObject req{{QStringLiteral("id"), id},
                    {QStringLiteral("method"), method},
                    {QStringLiteral("params"), params},
                    {QStringLiteral("interactive"), interactive}};
    m_pending.insert(id, Pending{std::move(ok), std::move(fail)});
    const QByteArray line = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    if (isConnected()) {
        m_socket.write(line);
    } else {
        m_queued << line;
        if (m_socket.state() == QLocalSocket::UnconnectedState) {
            m_retry.stop();
            connectNow();
        }
    }
}

void DaemonClient::onReadyRead()
{
    m_buffer += m_socket.readAll();
    qsizetype nl;
    while ((nl = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(nl);
        m_buffer.remove(0, nl + 1);
        const QJsonObject obj = QJsonDocument::fromJson(line).object();
        if (obj.isEmpty())
            continue;
        if (obj.contains(QStringLiteral("event"))) {
            Q_EMIT event(obj);
            continue;
        }
        const qint64 id = obj.value(QStringLiteral("id")).toInteger(-1);
        const Pending p = m_pending.take(id);
        if (obj.value(QStringLiteral("ok")).toBool()) {
            if (p.ok)
                p.ok(obj.value(QStringLiteral("result")));
        } else if (p.fail) {
            p.fail(obj.value(QStringLiteral("code")).toString(), obj.value(QStringLiteral("error")).toString());
        }
    }
}

void DaemonClient::failAll(const QString &error)
{
    const auto pending = std::exchange(m_pending, {});
    m_queued.clear();
    for (const Pending &p : pending)
        if (p.fail)
            p.fail(QStringLiteral("Disconnected"), error);
}
