// SPDX-License-Identifier: MIT OR Apache-2.0
// GUI-side model: talks to furrbyte-awgd over its Unix socket.
#pragma once

#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class DaemonClient;
class QJsonObject;
class QJsonValue;

class TunnelManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool serviceAvailable READ serviceAvailable NOTIFY serviceAvailableChanged)
    Q_PROPERTY(QString serviceError READ serviceError NOTIFY serviceAvailableChanged)
    Q_PROPERTY(QVariantList tunnels READ tunnels NOTIFY tunnelsChanged)
    Q_PROPERTY(QVariantMap info READ info NOTIFY infoChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logTextChanged)
    Q_PROPERTY(QString globalState READ globalState NOTIFY tunnelsChanged)
    Q_PROPERTY(QStringList activeTunnels READ activeTunnels NOTIFY tunnelsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    explicit TunnelManager(QObject *parent = nullptr);

    bool serviceAvailable() const { return m_serviceAvailable; }
    QString serviceError() const { return m_serviceError; }
    QVariantList tunnels() const { return m_tunnels; }
    QVariantMap info() const { return m_info; }
    QString logText() const { return m_log; }
    QString globalState() const;
    QStringList activeTunnels() const;
    bool busy() const { return m_busy > 0; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void loadTunnel(const QString &name);
    Q_INVOKABLE void loadStatus(const QString &name);
    Q_INVOKABLE void loadLog();
    Q_INVOKABLE void setActive(const QString &name, bool active);
    Q_INVOKABLE void toggle(const QString &name);
    Q_INVOKABLE void fetchConfig(const QString &name);
    Q_INVOKABLE void saveTunnel(const QString &oldName, const QString &newName, const QString &text);
    Q_INVOKABLE void removeTunnels(const QStringList &names);
    Q_INVOKABLE void setAutostart(const QString &name, bool enabled);

    // Import: files (.conf/.zip/.vpn/.txt), or pasted text (vpn:// key or config).
    Q_INVOKABLE void importFiles(const QList<QUrl> &urls);
    Q_INVOKABLE QVariantMap decodeImport(const QString &text) const;
    Q_INVOKABLE void importConfigs(const QVariantList &items); // [{name, config}]
    Q_INVOKABLE void exportZip(const QUrl &target);
    Q_INVOKABLE bool saveLog(const QUrl &target) const;

    // Editor helpers.
    Q_INVOKABLE void validate(const QString &text); // -> validationResult
    Q_INVOKABLE QVariantMap generateKeypair() const;
    Q_INVOKABLE QString publicKeyFor(const QString &privateKey) const;
    Q_INVOKABLE QString emptyTunnelTemplate(const QString &privateKey) const;
    Q_INVOKABLE bool isValidName(const QString &name) const;
    Q_INVOKABLE QString uniqueName(const QString &base) const;
    Q_INVOKABLE QString readTextFile(const QUrl &url) const;

    Q_INVOKABLE QString clipboardText() const;
    Q_INVOKABLE void copyToClipboard(const QString &text) const;
    Q_INVOKABLE QString formatBytes(qint64 bytes) const;

Q_SIGNALS:
    void serviceAvailableChanged();
    void tunnelsChanged();
    void infoChanged();
    void logTextChanged();
    void busyChanged();

    void tunnelLoaded(const QString &name, const QVariantMap &details);
    void statusLoaded(const QString &name, const QVariantMap &status);
    void tunnelStateChanged(const QString &name, const QString &state, const QString &error);
    void configFetched(const QString &name, const QString &text);
    void saveFinished(bool ok, const QString &error, const QString &name);
    void importFinished(int imported, int total, const QStringList &errors, const QString &lastName);
    void exportFinished(bool ok, const QString &message);
    void operationFailed(const QString &operation, const QString &message);
    void validationResult(const QString &text, const QVariantMap &result);

private:
    using Ok = std::function<void(const QJsonValue &)>;
    using Fail = std::function<void(const QString &)>;
    void call(const QString &method, const QJsonObject &params, Ok ok, Fail fail, bool interactive = false);
    void onConnectedChanged();
    void onEvent(const QJsonObject &event);
    void onTunnelsChanged();
    void importNext(QList<QVariantMap> queue, int imported, int total, QStringList errors, QString lastName);
    void exportNext(QStringList names, QList<QPair<QString, QByteArray>> collected, QUrl target);
    void setServiceAvailable(bool ok, const QString &error = {});
    DaemonClient *m_client = nullptr;
    void beginBusy();
    void endBusy();

    bool m_serviceAvailable = false;
    QString m_serviceError;
    QVariantList m_tunnels;
    QVariantMap m_info;
    QString m_log;
    int m_busy = 0;
};
