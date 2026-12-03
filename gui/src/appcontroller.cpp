// SPDX-License-Identifier: MIT OR Apache-2.0
#include "appcontroller.h"

#include "tunnelmanager.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QWindow>

namespace {

QString autostartFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
        + QStringLiteral("/autostart/org.furrbyte.amneziawg.desktop");
}

QPixmap paintIcon(int size, const QColor &top, const QColor &bottom, const QColor &badge)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal s = size / 64.0;
    p.scale(s, s);

    // Shield.
    QPainterPath shield;
    shield.moveTo(32, 4);
    shield.cubicTo(42, 9, 50, 10, 57, 10);
    shield.cubicTo(57, 34, 50, 50, 32, 60);
    shield.cubicTo(14, 50, 7, 34, 7, 10);
    shield.cubicTo(14, 10, 22, 9, 32, 4);
    shield.closeSubpath();
    QLinearGradient g(0, 4, 0, 60);
    g.setColorAt(0, top);
    g.setColorAt(1, bottom);
    p.fillPath(shield, g);
    p.setPen(QPen(QColor(255, 255, 255, 60), 1.5));
    p.drawPath(shield);

    // Stylized "A" made of tunnel waves.
    QPen pen(Qt::white, 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    QPainterPath a;
    a.moveTo(20, 46);
    a.lineTo(32, 17);
    a.lineTo(44, 46);
    p.drawPath(a);
    pen.setWidthF(4.0);
    p.setPen(pen);
    QPainterPath wave;
    wave.moveTo(22, 36);
    wave.cubicTo(27, 31, 31, 41, 36, 36);
    wave.cubicTo(38.5, 33.5, 40.5, 34.5, 42, 36);
    p.drawPath(wave);

    if (badge.isValid()) {
        p.setPen(QPen(QColor(0, 0, 0, 90), 2));
        p.setBrush(badge);
        p.drawEllipse(QPointF(51, 51), 10, 10);
    }
    return pm;
}

} // namespace

AppController::AppController(TunnelManager *manager, QObject *parent)
    : QObject(parent)
    , m_manager(manager)
{
    QSettings s;
    m_language = s.value(QStringLiteral("ui/language"), QStringLiteral("auto")).toString();
}

AppController::~AppController()
{
    delete m_menu;
}

bool AppController::ru() const
{
    if (m_language == QLatin1String("ru"))
        return true;
    if (m_language == QLatin1String("en"))
        return false;
    return QLocale().language() == QLocale::Russian || QLocale().language() == QLocale::Ukrainian
        || QLocale().language() == QLocale::Belarusian || QLocale().language() == QLocale::Kazakh;
}

void AppController::setLanguage(const QString &lang)
{
    if (lang == m_language)
        return;
    m_language = lang;
    QSettings().setValue(QStringLiteral("ui/language"), lang);
    Q_EMIT languageChanged();
    rebuildTrayMenu();
}

bool AppController::startAtLogin() const
{
    return QFileInfo::exists(autostartFile());
}

void AppController::setStartAtLogin(bool on)
{
    if (on == startAtLogin())
        return;
    if (on) {
        QDir().mkpath(QFileInfo(autostartFile()).path());
        QFile f(autostartFile());
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write("[Desktop Entry]\n"
                    "Type=Application\n"
                    "Name=AmneziaWG\n"
                    "Comment=AmneziaWG tunnel manager (tray)\n"
                    "Exec=furrbyte-amneziawg --minimized\n"
                    "Icon=org.furrbyte.amneziawg\n"
                    "Terminal=false\n"
                    "X-GNOME-Autostart-enabled=true\n"
                    "X-KDE-autostart-after=panel\n");
        }
    } else {
        QFile::remove(autostartFile());
    }
    Q_EMIT startAtLoginChanged();
}

bool AppController::trayAvailable() const
{
    return QSystemTrayIcon::isSystemTrayAvailable();
}

QString AppController::version() const
{
    return QCoreApplication::applicationVersion();
}

QString AppController::tr2(const char *en, const char *ruText) const
{
    return ru() ? QString::fromUtf8(ruText) : QString::fromUtf8(en);
}

QIcon AppController::appIcon()
{
    QIcon themed = QIcon::fromTheme(QStringLiteral("org.furrbyte.amneziawg"));
    if (!themed.isNull())
        return themed;
    QIcon icon;
    for (int sz : {16, 22, 24, 32, 48, 64, 128, 256})
        icon.addPixmap(paintIcon(sz, QColor(0x8b, 0x5c, 0xf6), QColor(0x4f, 0x46, 0xe5), QColor()));
    return icon;
}

QIcon AppController::trayIcon(const QString &state)
{
    QIcon icon;
    for (int sz : {16, 22, 24, 32, 48, 64}) {
        if (state == QLatin1String("active"))
            icon.addPixmap(paintIcon(sz, QColor(0x8b, 0x5c, 0xf6), QColor(0x4f, 0x46, 0xe5), QColor(0x22, 0xc5, 0x5e)));
        else if (state == QLatin1String("activating"))
            icon.addPixmap(paintIcon(sz, QColor(0x8b, 0x5c, 0xf6), QColor(0x4f, 0x46, 0xe5), QColor(0xf5, 0x9e, 0x0b)));
        else
            icon.addPixmap(paintIcon(sz, QColor(0x9c, 0xa3, 0xaf), QColor(0x6b, 0x72, 0x80), QColor()));
    }
    return icon;
}

void AppController::setWindow(QWindow *window)
{
    m_window = window;
}

void AppController::showWindow()
{
    if (!m_window)
        return;
    m_window->show();
    if (m_window->windowStates() & Qt::WindowMinimized)
        m_window->setWindowStates(m_window->windowStates() & ~Qt::WindowMinimized);
    m_window->raise();
    m_window->requestActivate();
}

void AppController::quit()
{
    QCoreApplication::quit();
}

void AppController::notify(const QString &title, const QString &message)
{
    if (m_tray && m_tray->isVisible())
        m_tray->showMessage(title, message, trayIcon(m_manager->globalState()), 4000);
}

QString AppController::localize(const QString &message) const
{
    if (!ru() || message.isEmpty())
        return message;
    // Ordered: specific phrases first, generic fragments last.
    static const QList<QPair<QRegularExpression, QString>> table = [] {
        const QList<QPair<const char *, const char *>> raw = {
            {"^Line (\\d+): ",
             "Строка \\1: "},
            {"Unknown key \"([^\"]+)\" in \\[(\\w+)\\]",
             "Неизвестный ключ «\\1» в секции [\\2]"},
            {"Duplicate key \"([^\"]+)\"",
             "Ключ «\\1» указан дважды"},
            {"Unknown section \\[([^\\]]*)\\]",
             "Неизвестная секция [\\1]"},
            {"Only one \\[Interface\\] section is allowed",
             "Допускается только одна секция [Interface]"},
            {"Missing \\[Interface\\] section",
             "Нет секции [Interface]"},
            {"\\[Interface\\] has no PrivateKey",
             "В секции [Interface] нет PrivateKey"},
            {"\\[Peer\\] has no PublicKey",
             "В секции [Peer] нет PublicKey"},
            {"Malformed section header",
             "Неверный заголовок секции"},
            {"Expected \"Key = Value\"",
             "Ожидается строка вида «Ключ = Значение»"},
            {"Key outside of a section",
             "Ключ вне секции"},
            {"Configuration is too large",
             "Конфигурация слишком большая"},
            {"Jmin must not be greater than Jmax",
             "Jmin не может быть больше Jmax"},
            {"H1-H4 must be unique",
             "Значения H1–H4 не должны совпадать"},
            {"must be a 32-byte base64 key",
             "должен быть 32-байтным ключом в base64"},
            {"must be a port number 0-65535",
             "должен быть номером порта 0–65535"},
            {"must be a number or \"off\"",
             "должен быть числом или «off»"},
            {"must be between 576 and 9200",
             "должен быть от 576 до 9200"},
            {"\"([^\"]+)\" is not an IP address/prefix",
             "«\\1» — не IP-адрес/префикс"},
            {"\"([^\"]+)\" is not an IP prefix",
             "«\\1» — не IP-префикс"},
            {"\"([^\"]+)\" is neither an IP address nor a search domain",
             "«\\1» — не IP-адрес и не домен поиска"},
            {"must be off, auto, main or a number",
             "должен быть off, auto, main или числом"},
            {"must be on or off",
             "должен быть on или off"},
            {"must be an integer 0-65535",
             "должен быть целым числом 0–65535"},
            {"must be a 32-bit number or range \"min-max\"",
             "должен быть 32-битным числом или диапазоном «min-max»"},
            {"must be a number or range \"min-max\" \\(0-65535\\)",
             "должен быть числом или диапазоном «min-max» (0–65535)"},
            {"must look like host:port or \\[IPv6\\]:port",
             "должен иметь вид host:port или [IPv6]:port"},
            {"must be seconds \\(0-65535\\) or \"off\"",
             "должен быть числом секунд (0–65535) или «off»"},
            {"is too long",
             "слишком длинный"},
            {"Invalid name \"([^\"]*)\": use up to 15 characters a-z, A-Z, 0-9, _ = \\+ \\. -",
             "Недопустимое имя «\\1»: до 15 символов a-z, A-Z, 0-9, _ = + . -"},
            {"PreUp/PostUp/PreDown/PostDown scripts run as root and are disabled\\. Remove them, or set AllowScripts=true in (\\S+)\\.",
             "Скрипты PreUp/PostUp/PreDown/PostDown выполняются от root и запрещены. Удалите их или включите AllowScripts=true в \\1."},
            {"A tunnel named \"([^\"]+)\" already exists\\.",
             "Туннель «\\1» уже существует."},
            {"A network interface named \"([^\"]+)\" already exists\\.",
             "Сетевой интерфейс «\\1» уже существует."},
            {"Deactivate the tunnel before renaming it\\.",
             "Отключите туннель перед переименованием."},
            {"No such tunnel: (\\S+)",
             "Туннель не найден: \\1"},
            {"awg-quick is not installed \\(package amneziawg-tools\\)\\.",
             "awg-quick не установлен (пакет amneziawg-tools)."},
            {"Starting tunnels at boot requires systemd\\.",
             "Автозапуск туннелей требует systemd."},
            {"Timed out while connecting\\. Check that the server is reachable and the endpoint is correct\\.",
             "Истекло время подключения. Проверьте доступность сервера и адрес Endpoint."},
            {"^Not authorized\\.$",
             "Недостаточно прав."},
            {"Authentication was cancelled\\.",
             "Аутентификация отменена."},
            {"Authentication is required, but no polkit agent is running\\.",
             "Требуется аутентификация, но агент polkit не запущен."},
            {"The AmneziaWG system service \\(furrbyte-awgd\\) is not running\\. Install the furrbyte-amneziawg package or run: (.*)",
             "Системная служба AmneziaWG (furrbyte-awgd) не запущена. Установите пакет furrbyte-amneziawg или выполните: \\1"},
            {"The connection to the AmneziaWG service was lost\\.",
             "Связь со службой AmneziaWG потеряна."},
            {"This is an Amnezia Premium/Free subscription key\\..*",
             "Это ключ подписки Amnezia Premium/Free. Его нужно активировать в официальном приложении AmneziaVPN, "              "затем экспортировать оттуда конфигурацию AmneziaWG и импортировать файл."},
            {"This key grants full server administration access, not a VPN connection\\..*",
             "Этот ключ даёт полный административный доступ к серверу, а не VPN-подключение. Поделитесь подключением из AmneziaVPN."},
            {"The key contains no AmneziaWG or WireGuard connection.*",
             "В ключе нет подключения AmneziaWG или WireGuard (OpenVPN/XRay/Cloak этим приложением не поддерживаются)."},
            {"The key does not contain a client configuration.*",
             "В ключе нет клиентской конфигурации."},
            {"The key is damaged or truncated.*",
             "Ключ повреждён или обрезан — не удалось его раскодировать."},
            {"This does not look like an AmneziaVPN key or a config file\\.",
             "Это не похоже на ключ AmneziaVPN или файл конфигурации."},
            {"no configuration files were found",
             "файлы конфигурации не найдены"},
            {": skipped$",
             ": пропущено"},
        };
        QList<QPair<QRegularExpression, QString>> out;
        for (const auto &r : raw)
            out.append({QRegularExpression(QString::fromUtf8(r.first), QRegularExpression::MultilineOption),
                        QString::fromUtf8(r.second)});
        return out;
    }();
    QString out = message;
    for (const auto &[re, replacement] : table)
        out.replace(re, replacement);
    return out;
}

void AppController::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;
    m_tray = new QSystemTrayIcon(this);
    m_menu = new QMenu();
    m_tray->setContextMenu(m_menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick)
            showWindow();
    });
    connect(m_manager, &TunnelManager::tunnelsChanged, this, &AppController::rebuildTrayMenu);
    connect(m_manager, &TunnelManager::serviceAvailableChanged, this, &AppController::rebuildTrayMenu);
    connect(m_manager, &TunnelManager::tunnelStateChanged, this,
            [this](const QString &name, const QString &state, const QString &error) {
                if (!error.isEmpty()) {
                    m_tray->showMessage(tr2("AmneziaWG tunnel error", "Ошибка туннеля AmneziaWG"),
                                        QStringLiteral("%1: %2").arg(name, localize(error.section(QLatin1Char('\n'), -1))),
                                        QSystemTrayIcon::Critical, 6000);
                    return;
                }
                if (state == QLatin1String("active"))
                    notify(tr2("AmneziaWG connected", "AmneziaWG подключен"),
                           ru() ? QStringLiteral("Туннель %1 подключен.").arg(name)
                                : QStringLiteral("The %1 tunnel has been activated.").arg(name));
            });
    rebuildTrayMenu();
    m_tray->show();
}

void AppController::rebuildTrayMenu()
{
    if (!m_tray)
        return;
    const QString state = m_manager->globalState();
    const QStringList active = m_manager->activeTunnels();
    if (state != m_lastGlobalState) {
        m_tray->setIcon(trayIcon(state));
        m_lastGlobalState = state;
    }
    QString stateText;
    if (!m_manager->serviceAvailable())
        stateText = tr2("Service unavailable", "Служба недоступна");
    else if (state == QLatin1String("active"))
        stateText = tr2("Connected", "Подключено");
    else if (state == QLatin1String("activating"))
        stateText = tr2("Connecting…", "Подключение…");
    else
        stateText = tr2("Disconnected", "Отключено");
    m_tray->setToolTip(QStringLiteral("AmneziaWG: %1%2")
                           .arg(stateText, active.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(active.join(QStringLiteral(", ")))));

    m_menu->clear();
    QAction *status = m_menu->addAction(QStringLiteral("%1: %2").arg(tr2("Status", "Состояние"), stateText));
    status->setEnabled(false);
    m_menu->addSeparator();

    const QVariantList tunnels = m_manager->tunnels();
    if (!tunnels.isEmpty()) {
        QMenu *target = m_menu;
        if (tunnels.size() > 10)
            target = m_menu->addMenu(tr2("&Tunnels", "&Туннели"));
        for (const QVariant &v : tunnels) {
            const QVariantMap t = v.toMap();
            const QString name = t.value(QStringLiteral("name")).toString();
            const QString s = t.value(QStringLiteral("state")).toString();
            QAction *a = target->addAction(name);
            a->setCheckable(true);
            a->setChecked(s == QLatin1String("active") || s == QLatin1String("activating"));
            a->setEnabled(s == QLatin1String("active") || s == QLatin1String("inactive"));
            connect(a, &QAction::triggered, this, [this, name]() { m_manager->toggle(name); });
        }
        m_menu->addSeparator();
    }
    connect(m_menu->addAction(QIcon::fromTheme(QStringLiteral("configure")), tr2("&Manage tunnels…", "&Управление туннелями…")),
            &QAction::triggered, this, &AppController::showWindow);
    connect(m_menu->addAction(QIcon::fromTheme(QStringLiteral("document-import")),
                              tr2("&Import tunnel(s) from file…", "&Импорт туннелей из файла…")),
            &QAction::triggered, this, [this]() {
                showWindow();
                Q_EMIT importDialogRequested();
            });
    m_menu->addSeparator();
    connect(m_menu->addAction(QIcon::fromTheme(QStringLiteral("application-exit")), tr2("E&xit", "В&ыход")),
            &QAction::triggered, this, &AppController::quit);
}

void AppController::handleArguments(const QStringList &args, bool firstInstance)
{
    bool minimized = false;
    QList<QUrl> files;
    QString key;
    for (const QString &a : args.mid(1)) {
        if (a == QLatin1String("--minimized") || a == QLatin1String("--tray"))
            minimized = true;
        else if (a.startsWith(QLatin1String("vpn://"), Qt::CaseInsensitive))
            key = a;
        else if (!a.startsWith(QLatin1String("--")))
            files << QUrl::fromUserInput(a, QDir::currentPath(), QUrl::AssumeLocalFile);
    }
    if (!minimized || !files.isEmpty() || !key.isEmpty() || !firstInstance || !m_tray)
        showWindow();
    if (!files.isEmpty())
        Q_EMIT importFilesRequested(files);
    if (!key.isEmpty())
        Q_EMIT importKeyRequested(key);
}
