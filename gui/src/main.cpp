// SPDX-License-Identifier: MIT OR Apache-2.0
// Furrbyte AmneziaWG — desktop client for AmneziaWG tunnels.
#include "appcontroller.h"
#include "tunnelmanager.h"

#include <QApplication>
#include <QDataStream>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>

#include <unistd.h>

namespace {

QString instanceName()
{
    return QStringLiteral("furrbyte-amneziawg-gui-%1").arg(::getuid());
}

// Forwards our arguments to a running instance; true if one answered.
bool forwardToRunningInstance(const QStringList &args)
{
    QLocalSocket socket;
    socket.connectToServer(instanceName());
    if (!socket.waitForConnected(500))
        return false;
    // The running instance has another working directory: send absolute paths.
    QStringList absolute;
    for (const QString &a : args)
        absolute << (absolute.isEmpty() || a.startsWith(QLatin1String("--")) || a.contains(QLatin1String("://"))
                         ? a
                         : QFileInfo(a).absoluteFilePath());
    QByteArray payload;
    QDataStream out(&payload, QIODevice::WriteOnly);
    out << absolute;
    socket.write(payload);
    socket.waitForBytesWritten(1000);
    socket.disconnectFromServer();
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication::setOrganizationName(QStringLiteral("Furrbyte"));
    QApplication::setOrganizationDomain(QStringLiteral("furrbyte.org"));
    QApplication::setApplicationName(QStringLiteral("furrbyte-amneziawg"));
    QApplication::setApplicationDisplayName(QStringLiteral("AmneziaWG"));
    QApplication::setApplicationVersion(QStringLiteral(FURRBYTE_AWG_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("org.furrbyte.amneziawg"));
    QApplication app(argc, argv);

    if (forwardToRunningInstance(app.arguments()))
        return 0;

    if (QQuickStyle::name().isEmpty() && qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        // Plasma provides org.kde.desktop through its platform theme; elsewhere use Fusion.
        if (qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains(QLatin1String("KDE"), Qt::CaseInsensitive))
            QQuickStyle::setStyle(QStringLiteral("org.kde.desktop"));
        else
            QQuickStyle::setStyle(QStringLiteral("Fusion"));
    }
    QApplication::setWindowIcon(AppController::appIcon());

    TunnelManager manager;
    AppController controller(&manager);

    QLocalServer::removeServer(instanceName());
    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    server.listen(instanceName());
    QObject::connect(&server, &QLocalServer::newConnection, &controller, [&server, &controller]() {
        while (QLocalSocket *s = server.nextPendingConnection()) {
            QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            QObject::connect(s, &QLocalSocket::readyRead, &controller, [s, &controller]() {
                QStringList args;
                const QByteArray data = s->readAll();
                QDataStream in(data);
                in >> args;
                controller.handleArguments(args, false);
            });
        }
    });

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("awg"), &manager);
    engine.rootContext()->setContextProperty(QStringLiteral("app"), &controller);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, []() { QCoreApplication::exit(1); },
                     Qt::QueuedConnection);
    engine.loadFromModule("org.furrbyte.amneziawg", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    controller.setWindow(window);
    controller.setupTray();
    // With a tray icon, closing the window keeps tunnels manageable from the panel.
    app.setQuitOnLastWindowClosed(!controller.trayAvailable());
    controller.handleArguments(app.arguments(), true);
    return app.exec();
}
