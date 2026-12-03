// SPDX-License-Identifier: MIT OR Apache-2.0
// JSON-lines client for furrbyte-awgd's Unix socket.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>
#include <functional>

class DaemonClient : public QObject
{
    Q_OBJECT

public:
    using Ok = std::function<void(const QJsonValue &result)>;
    using Fail = std::function<void(const QString &code, const QString &error)>;

    explicit DaemonClient(QObject *parent = nullptr);

    bool isConnected() const { return m_socket.state() == QLocalSocket::ConnectedState; }
    QString lastError() const { return m_lastError; }

    // `interactive` lets polkit show a password dialog (admin-only actions).
    void call(const QString &method, const QJsonObject &params, Ok ok, Fail fail = {}, bool interactive = false);

Q_SIGNALS:
    void connectedChanged();
    void event(const QJsonObject &event);

private:
    void connectNow();
    void onReadyRead();
    void failAll(const QString &error);

    struct Pending {
        Ok ok;
        Fail fail;
    };
    QLocalSocket m_socket;
    QTimer m_retry;
    QHash<qint64, Pending> m_pending;
    QList<QByteArray> m_queued; // requests issued while (re)connecting
    qint64 m_nextId = 1;
    QByteArray m_buffer;
    QString m_lastError;
};
