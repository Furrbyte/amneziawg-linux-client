// SPDX-License-Identifier: MIT OR Apache-2.0
// App-level state for QML: language, login autostart, single-instance requests, tray.
#pragma once

#include <QIcon>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>

class QMenu;
class QSystemTrayIcon;
class QWindow;
class TunnelManager;

class AppController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool ru READ ru NOTIFY languageChanged)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY startAtLoginChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable CONSTANT)
    Q_PROPERTY(QString version READ version CONSTANT)

public:
    AppController(TunnelManager *manager, QObject *parent = nullptr);
    ~AppController() override;

    bool ru() const;
    QString language() const { return m_language; }
    void setLanguage(const QString &lang);
    bool startAtLogin() const;
    void setStartAtLogin(bool on);
    bool trayAvailable() const;
    QString version() const;

    void setWindow(QWindow *window);
    void setupTray();
    // Handles a command line from this or a second instance.
    void handleArguments(const QStringList &args, bool firstInstance);

    Q_INVOKABLE void showWindow();
    Q_INVOKABLE void quit();
    Q_INVOKABLE void notify(const QString &title, const QString &message);
    // Translates daemon/importer messages (English) when the UI is Russian.
    Q_INVOKABLE QString localize(const QString &message) const;

    static QIcon appIcon();
    static QIcon trayIcon(const QString &state);

Q_SIGNALS:
    void languageChanged();
    void startAtLoginChanged();
    void importFilesRequested(const QList<QUrl> &urls);
    void importKeyRequested(const QString &key);
    void importDialogRequested();

private:
    void rebuildTrayMenu();
    QString tr2(const char *en, const char *ru) const;

    TunnelManager *m_manager;
    QPointer<QWindow> m_window;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QString m_language;
    QString m_lastGlobalState;
};
