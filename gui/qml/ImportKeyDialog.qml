// SPDX-License-Identifier: MIT OR Apache-2.0
// Paste an AmneziaVPN "vpn://" key (or raw config text) and import it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: dlg
    property var decoded: ({ ok: false, error: "", config: "", name: "" })
    property bool importing: false

    function t(en, ruText) { return app.ru ? ruText : en }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 40, 640)
    height: Math.min(parent.height - 40, 480)
    modal: true
    title: t("Import from vpn:// key", "Импорт по ключу vpn://")

    function openWith(text) {
        importing = false
        keyArea.text = text !== "" ? text : (awg.clipboardText().trim().startsWith("vpn://") ? awg.clipboardText().trim() : "")
        decode()
        open()
        keyArea.forceActiveFocus()
    }

    function decode() {
        decoded = keyArea.text.trim() === "" ? ({ ok: false, error: "", config: "", name: "" }) : awg.decodeImport(keyArea.text)
        if (decoded.ok) nameField.text = decoded.name
    }

    Connections {
        target: awg
        function onImportFinished(imported, total, errors, lastName) {
            if (!dlg.importing) return
            dlg.importing = false
            if (imported > 0) dlg.close()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            opacity: 0.75
            text: dlg.t("Paste the connection key shared from AmneziaVPN (starts with vpn://) or the text of a .conf file.",
                        "Вставьте ключ подключения из AmneziaVPN (начинается с vpn://) или текст файла .conf.")
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextArea {
                id: keyArea
                wrapMode: TextEdit.WrapAnywhere
                font.family: "monospace"
                placeholderText: "vpn://AAAA…"
                selectByMouse: true
                onTextChanged: decodeTimer.restart()
            }
        }
        Timer { id: decodeTimer; interval: 250; onTriggered: dlg.decode() }
        RowLayout {
            Layout.fillWidth: true
            Button {
                icon.name: "edit-paste"
                text: dlg.t("Paste from clipboard", "Вставить из буфера")
                onClicked: keyArea.text = awg.clipboardText()
            }
            Item { Layout.fillWidth: true }
            Label { text: dlg.t("Tunnel name:", "Имя туннеля:"); visible: dlg.decoded.ok }
            TextField {
                id: nameField
                visible: dlg.decoded.ok
                maximumLength: 15
                validator: RegularExpressionValidator { regularExpression: /[a-zA-Z0-9_=+.\-]{0,15}/ }
                Layout.preferredWidth: 170
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            visible: text !== ""
            color: dlg.decoded.ok ? root.okColor : root.errColor
            text: dlg.decoded.ok ? dlg.t("Key decoded: AmneziaWG configuration found.", "Ключ распознан: найдена конфигурация AmneziaWG.")
                                 : app.localize(dlg.decoded.error)
        }
    }

    footer: Pane {
        RowLayout {
            anchors.fill: parent
            BusyIndicator { running: dlg.importing; visible: running; Layout.preferredHeight: 28; Layout.preferredWidth: 28 }
            Item { Layout.fillWidth: true }
            Button {
                text: dlg.t("&Import", "&Импортировать")
                highlighted: true
                enabled: dlg.decoded.ok && awg.isValidName(nameField.text) && !dlg.importing
                onClicked: {
                    dlg.importing = true
                    awg.importConfigs([{ name: nameField.text, config: dlg.decoded.config, source: nameField.text }])
                }
            }
            Button {
                text: dlg.t("Cancel", "Отмена")
                onClicked: dlg.close()
            }
        }
    }
}
