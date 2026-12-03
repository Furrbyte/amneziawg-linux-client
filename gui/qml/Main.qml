// SPDX-License-Identifier: MIT OR Apache-2.0
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: root
    width: 980
    height: 660
    minimumWidth: 760
    minimumHeight: 520
    visible: false
    title: "AmneziaWG"

    readonly property bool ru: app.ru
    property string selected: ""
    property var selectedNames: []          // multi-selection for delete
    readonly property color accent: "#6d4fe0"
    readonly property color okColor: "#16a34a"
    readonly property color warnColor: "#d97706"
    readonly property color errColor: "#dc2626"

    function t(en, ruText) { return ru ? ruText : en }

    function stateText(s) {
        switch (s) {
        case "active": return t("Active", "Подключено")
        case "activating": return t("Activating…", "Подключение…")
        case "deactivating": return t("Deactivating…", "Отключение…")
        default: return t("Inactive", "Отключено")
        }
    }
    function stateColor(s) {
        if (s === "active") return okColor
        if (s === "activating" || s === "deactivating") return warnColor
        return "#9ca3af"
    }
    function showError(title, message) {
        errorDialog.title = title
        errorDialog.message = app.localize(message)
        errorDialog.open()
    }
    function tunnelState(name) {
        for (const t of awg.tunnels) if (t.name === name) return t.state
        return "inactive"
    }
    function ensureSelection() {
        const names = awg.tunnels.map(t => t.name)
        if (names.length === 0) { selected = ""; return }
        if (names.indexOf(selected) < 0) selected = names[0]
    }

    onClosing: function(close) {
        // Like the Windows client: closing the window keeps the tray icon running.
        if (app.trayAvailable) {
            close.accepted = false
            root.hide()
        }
    }

    Connections {
        target: awg
        function onTunnelsChanged() { root.ensureSelection() }
        function onTunnelStateChanged(name, state, error) {
            if (error !== "")
                root.showError(root.t("Failed to activate tunnel", "Не удалось подключить туннель") + " ‘" + name + "’", error)
        }
        function onOperationFailed(operation, message) {
            const titles = {
                "activate": root.t("Failed to activate tunnel", "Не удалось подключить туннель"),
                "deactivate": root.t("Failed to deactivate tunnel", "Не удалось отключить туннель"),
                "edit": root.t("Unable to open the tunnel for editing", "Не удалось открыть туннель для редактирования"),
                "remove": root.t("Unable to delete tunnel", "Не удалось удалить туннель"),
                "autostart": root.t("Unable to change start at boot", "Не удалось изменить автозапуск")
            }
            root.showError(titles[operation] || root.t("Error", "Ошибка"), message)
        }
        function onImportFinished(imported, total, errors, lastName) {
            if (lastName !== "") root.selected = lastName
            if (errors.length === 0) {
                app.notify(root.t("Imported tunnels", "Туннели импортированы"),
                           root.t("Imported %1 tunnel(s)", "Импортировано туннелей: %1").arg(imported))
                return
            }
            root.showError(root.t("Imported %1 of %2 tunnels", "Импортировано %1 из %2").arg(imported).arg(total),
                           errors.join("\n"))
        }
        function onExportFinished(ok, message) {
            if (!ok) root.showError(root.t("Export failed", "Не удалось экспортировать"), message)
            else app.notify("AmneziaWG", root.t("Exported %1 tunnel(s)", "Экспортировано туннелей: %1").arg(message))
        }
    }

    Connections {
        target: app
        function onImportFilesRequested(urls) { awg.importFiles(urls) }
        function onImportKeyRequested(key) { importKeyDialog.openWith(key) }
        function onImportDialogRequested() { importFileDialog.open() }
    }

    Component.onCompleted: ensureSelection()

    // ------------------------------------------------------------------ header
    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 4
            spacing: 8
            TabBar {
                id: tabs
                Layout.alignment: Qt.AlignBottom
                TabButton { text: root.t("Tunnels", "Туннели"); width: implicitWidth + 24 }
                TabButton {
                    text: root.t("Log", "Журнал"); width: implicitWidth + 24
                    onClicked: awg.loadLog()
                }
            }
            Item { Layout.fillWidth: true }
            BusyIndicator {
                running: awg.busy
                visible: awg.busy
                Layout.preferredHeight: 28
                Layout.preferredWidth: 28
            }
            ToolButton {
                icon.name: "application-menu"
                text: icon.name === "" ? "☰" : ""
                display: AbstractButton.IconOnly
                ToolTip.visible: hovered
                ToolTip.text: root.t("Settings", "Настройки")
                onClicked: settingsMenu.popup()
                Menu {
                    id: settingsMenu
                    Menu {
                        title: root.t("Language", "Язык")
                        Repeater {
                            model: [["auto", "Auto / Авто"], ["en", "English"], ["ru", "Русский"]]
                            MenuItem {
                                required property var modelData
                                text: modelData[1]
                                checkable: true
                                checked: app.language === modelData[0]
                                onTriggered: app.language = modelData[0]
                            }
                        }
                    }
                    MenuItem {
                        text: root.t("Start minimized at login", "Запускать в трее при входе")
                        checkable: true
                        checked: app.startAtLogin
                        onTriggered: app.startAtLogin = checked
                    }
                    MenuSeparator {}
                    MenuItem {
                        text: root.t("About AmneziaWG…", "О программе…")
                        onTriggered: aboutDialog.open()
                    }
                    MenuItem {
                        text: root.t("Exit", "Выход")
                        onTriggered: app.quit()
                    }
                }
            }
        }
    }

    footer: Rectangle {
        visible: !awg.serviceAvailable
        height: visible ? banner.implicitHeight + 16 : 0
        color: "#fde8e8"
        RowLayout {
            id: banner
            anchors.fill: parent
            anchors.margins: 8
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: "#7f1d1d"
                text: root.t("AmneziaWG service is not available. ", "Служба AmneziaWG недоступна. ")
                      + (awg.serviceError !== "" ? app.localize(awg.serviceError) : "")
            }
            Button {
                text: root.t("Retry", "Повторить")
                onClicked: awg.refresh()
            }
        }
    }

    // ------------------------------------------------------------------ pages
    StackLayout {
        anchors.fill: parent
        currentIndex: tabs.currentIndex

        // ===================== Tunnels =====================
        RowLayout {
            spacing: 0

            // ---- tunnel list
            Pane {
                Layout.preferredWidth: 270
                Layout.fillHeight: true
                padding: 0
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    ListView {
                        id: tunnelList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: awg.tunnels
                        currentIndex: {
                            for (let i = 0; i < awg.tunnels.length; ++i)
                                if (awg.tunnels[i].name === root.selected) return i
                            return -1
                        }
                        ScrollBar.vertical: ScrollBar {}
                        delegate: ItemDelegate {
                            id: row
                            required property var modelData
                            required property int index
                            width: ListView.view.width
                            highlighted: modelData.name === root.selected
                            onClicked: root.selected = modelData.name
                            onDoubleClicked: awg.toggle(modelData.name)
                            contentItem: RowLayout {
                                spacing: 10
                                Rectangle {
                                    width: 12; height: 12; radius: 6
                                    color: root.stateColor(row.modelData.state)
                                    border.color: Qt.darker(color, 1.3)
                                    SequentialAnimation on opacity {
                                        running: row.modelData.state === "activating" || row.modelData.state === "deactivating"
                                        loops: Animation.Infinite
                                        alwaysRunToEnd: true
                                        NumberAnimation { to: 0.25; duration: 450 }
                                        NumberAnimation { to: 1.0; duration: 450 }
                                    }
                                }
                                ColumnLayout {
                                    spacing: 0
                                    Layout.fillWidth: true
                                    Label {
                                        text: row.modelData.name
                                        font.bold: row.modelData.state === "active"
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                    Label {
                                        text: root.stateText(row.modelData.state)
                                              + (row.modelData.autostart ? " · " + root.t("at boot", "при загрузке") : "")
                                        opacity: 0.65
                                        font.pointSize: Math.max(7, Qt.application.font.pointSize - 1)
                                    }
                                }
                            }
                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                onTapped: { root.selected = row.modelData.name; rowMenu.popup() }
                            }
                            Menu {
                                id: rowMenu
                                MenuItem {
                                    text: row.modelData.state === "inactive" ? root.t("&Activate", "&Подключить") : root.t("&Deactivate", "&Отключить")
                                    onTriggered: awg.toggle(row.modelData.name)
                                }
                                MenuItem {
                                    text: root.t("&Edit…", "&Редактировать…")
                                    onTriggered: editDialog.editExisting(row.modelData.name)
                                }
                                MenuSeparator {}
                                MenuItem {
                                    text: root.t("&Remove", "&Удалить")
                                    onTriggered: { deleteDialog.names = [row.modelData.name]; deleteDialog.open() }
                                }
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            visible: tunnelList.count === 0
                            width: parent.width - 32
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            opacity: 0.6
                            text: root.t("No tunnels yet", "Туннелей пока нет")
                        }
                    }

                    ToolSeparator { orientation: Qt.Horizontal; Layout.fillWidth: true }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 6
                        spacing: 4
                        Button {
                            Layout.fillWidth: true
                            text: root.t("Add Tunnel", "Добавить туннель") + "  ▾"
                            icon.name: "list-add"
                            onClicked: addMenu.popup(this, 0, height)
                            Menu {
                                id: addMenu
                                MenuItem {
                                    text: root.t("&Import tunnel(s) from file…", "&Импорт туннелей из файла…")
                                    icon.name: "document-import"
                                    onTriggered: importFileDialog.open()
                                }
                                MenuItem {
                                    text: root.t("Import from &vpn:// key…", "Импорт по ключу &vpn://…")
                                    icon.name: "edit-paste"
                                    onTriggered: importKeyDialog.openWith("")
                                }
                                MenuItem {
                                    text: root.t("Add &empty tunnel…", "Создать &пустой туннель…")
                                    icon.name: "document-new"
                                    onTriggered: editDialog.createNew()
                                }
                            }
                        }
                        ToolButton {
                            icon.name: "edit-delete"
                            text: icon.name === "" ? "✕" : ""
                            enabled: root.selected !== ""
                            ToolTip.visible: hovered
                            ToolTip.text: root.t("Remove selected tunnel", "Удалить выбранный туннель")
                            onClicked: { deleteDialog.names = [root.selected]; deleteDialog.open() }
                        }
                        ToolButton {
                            icon.name: "document-export"
                            text: icon.name === "" ? "⇩" : ""
                            enabled: awg.tunnels.length > 0
                            ToolTip.visible: hovered
                            ToolTip.text: root.t("Export all tunnels to zip", "Экспорт всех туннелей в zip")
                            onClicked: exportDialog.open()
                        }
                    }
                }
            }

            ToolSeparator { orientation: Qt.Vertical; Layout.fillHeight: true; padding: 0 }

            // ---- details / welcome
            Loader {
                Layout.fillWidth: true
                Layout.fillHeight: true
                sourceComponent: root.selected === "" ? welcome : details
            }
        }

        // ===================== Log =====================
        ColumnLayout {
            spacing: 6
            ScrollView {
                id: logScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 8
                TextArea {
                    id: logArea
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.NoWrap
                    font.family: "monospace"
                    text: awg.logText
                    onTextChanged: cursorPosition = length
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 8
                Layout.topMargin: 0
                Item { Layout.fillWidth: true }
                Button {
                    text: root.t("&Copy", "&Копировать")
                    icon.name: "edit-copy"
                    onClicked: awg.copyToClipboard(awg.logText)
                }
                Button {
                    text: root.t("&Save…", "&Сохранить…")
                    icon.name: "document-save"
                    onClicked: saveLogDialog.open()
                }
            }
        }
    }

    // ------------------------------------------------------------------ components
    Component {
        id: welcome
        Item {
            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 460)
                spacing: 14
                Image {
                    Layout.alignment: Qt.AlignHCenter
                    source: "icons/org.furrbyte.amneziawg.svg"
                    sourceSize.width: 96
                    sourceSize.height: 96
                    visible: status === Image.Ready
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: "AmneziaWG"
                    font.pointSize: Qt.application.font.pointSize * 2
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    opacity: 0.75
                    text: root.t("Import a .conf/.zip file exported by AmneziaVPN or your server, or paste a vpn:// connection key.",
                                 "Импортируйте файл .conf/.zip из AmneziaVPN или от вашего сервера, либо вставьте ключ подключения vpn://.")
                }
                Button {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 300
                    highlighted: true
                    icon.name: "document-import"
                    text: root.t("Import tunnel(s) from file", "Импортировать из файла")
                    onClicked: importFileDialog.open()
                }
                Button {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 300
                    icon.name: "edit-paste"
                    text: root.t("Paste vpn:// key", "Вставить ключ vpn://")
                    onClicked: importKeyDialog.openWith("")
                }
                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    opacity: 0.55
                    font.pointSize: Math.max(7, Qt.application.font.pointSize - 1)
                    text: root.t("Ensure that you obtained the configuration from a trusted source. You can also drag and drop files onto this window.",
                                 "Убедитесь, что конфигурация получена из доверенного источника. Файлы можно просто перетащить в это окно.")
                }
            }
        }
    }

    Component {
        id: details
        TunnelDetails {
            name: root.selected
            onEditRequested: editDialog.editExisting(root.selected)
        }
    }

    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list", "text/plain"]
        onDropped: function(drop) {
            if (drop.hasUrls) {
                awg.importFiles(drop.urls)
                drop.acceptProposedAction()
            } else if (drop.hasText) {
                importKeyDialog.openWith(drop.text)
                drop.acceptProposedAction()
            }
        }
        Rectangle {
            anchors.fill: parent
            visible: parent.containsDrag
            color: Qt.rgba(0.43, 0.31, 0.88, 0.12)
            border.color: root.accent
            border.width: 2
            radius: 6
            Label {
                anchors.centerIn: parent
                text: root.t("Drop configuration files to import", "Отпустите файлы для импорта")
                font.pointSize: Qt.application.font.pointSize * 1.4
            }
        }
    }

    // ------------------------------------------------------------------ dialogs
    FileDialog {
        id: importFileDialog
        title: root.t("Import tunnel(s) from file", "Импорт туннелей из файла")
        fileMode: FileDialog.OpenFiles
        nameFilters: [root.t("Configuration files (*.conf *.zip *.vpn *.txt)", "Файлы конфигурации (*.conf *.zip *.vpn *.txt)"),
                      root.t("All files (*)", "Все файлы (*)")]
        onAccepted: awg.importFiles(selectedFiles)
    }

    FileDialog {
        id: exportDialog
        title: root.t("Export tunnels to zip", "Экспорт туннелей в zip")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "zip"
        currentFolder: StandardPaths.writableLocation(StandardPaths.DocumentsLocation)
        selectedFile: StandardPaths.writableLocation(StandardPaths.DocumentsLocation) + "/amneziawg-tunnels.zip"
        nameFilters: [root.t("ZIP archives (*.zip)", "ZIP-архивы (*.zip)")]
        onAccepted: awg.exportZip(selectedFile)
    }

    FileDialog {
        id: saveLogDialog
        title: root.t("Save log", "Сохранить журнал")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "txt"
        nameFilters: [root.t("Text files (*.txt)", "Текстовые файлы (*.txt)")]
        onAccepted: {
            if (!awg.saveLog(selectedFile))
                root.showError(root.t("Unable to save the log", "Не удалось сохранить журнал"), selectedFile.toString())
        }
    }

    EditDialog {
        id: editDialog
        onSaved: function(name) { root.selected = name }
    }

    ImportKeyDialog {
        id: importKeyDialog
    }

    Dialog {
        id: deleteDialog
        property var names: []
        anchors.centerIn: parent
        modal: true
        title: names.length === 1 ? root.t("Delete tunnel ‘%1’", "Удалить туннель «%1»").arg(names[0])
                                   : root.t("Delete %1 tunnels", "Удалить туннели: %1").arg(names.length)
        standardButtons: Dialog.Yes | Dialog.No
        Label {
            width: 380
            wrapMode: Text.Wrap
            text: root.t("Are you sure? You cannot undo this action.", "Вы уверены? Это действие нельзя отменить.")
        }
        onAccepted: awg.removeTunnels(names)
    }

    Dialog {
        id: errorDialog
        property string message: ""
        anchors.centerIn: parent
        modal: true
        width: Math.min(root.width - 40, 560)
        standardButtons: Dialog.Ok
        ColumnLayout {
            width: parent.width
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(errText.implicitHeight + 8, 260)
                TextArea {
                    id: errText
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    text: errorDialog.message
                    background: null
                }
            }
        }
    }

    Dialog {
        id: aboutDialog
        anchors.centerIn: parent
        modal: true
        title: root.t("About AmneziaWG", "О программе AmneziaWG")
        standardButtons: Dialog.Close
        ColumnLayout {
            spacing: 6
            Label { text: "Furrbyte AmneziaWG " + app.version; font.bold: true }
            Label {
                text: root.t("Service", "Служба") + ": " + (awg.info.version ? "furrbyte-awgd " + awg.info.version : "—")
            }
            Label {
                text: root.t("Kernel module", "Модуль ядра") + ": " + ({
                    "loaded": root.t("loaded", "загружен"),
                    "available": root.t("available", "установлен"),
                    "missing": root.t("not installed", "не установлен")
                }[awg.info.kernelModule] || "—")
                      + (awg.info.userspace ? " · amneziawg-go" : "")
            }
            Label {
                Layout.preferredWidth: 380
                wrapMode: Text.Wrap
                opacity: 0.7
                text: root.t("A native Linux client for AmneziaWG — WireGuard with DPI-resistant obfuscation. Not affiliated with Amnezia; official Amnezia services are available only at amnezia.org.",
                             "Нативный Linux-клиент для AmneziaWG — WireGuard с обфускацией против DPI. Не связан с командой Amnezia; официальные сервисы Amnezia доступны только на amnezia.org.")
            }
        }
    }
}
