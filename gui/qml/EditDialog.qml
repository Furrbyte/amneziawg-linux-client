// SPDX-License-Identifier: MIT OR Apache-2.0
// Create/edit a tunnel: name + raw config with syntax highlighting and live validation.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.furrbyte.amneziawg

Dialog {
    id: dlg
    property string originalName: ""
    property string publicKey: ""
    property string validationError: ""
    property bool hasScripts: false
    property string saveError: ""
    property bool waitingForConfig: false
    signal saved(string name)

    function t(en, ruText) { return app.ru ? ruText : en }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 40, 780)
    height: Math.min(parent.height - 40, 620)
    modal: true
    title: originalName === "" ? t("Create new tunnel", "Новый туннель") : t("Edit tunnel", "Редактирование туннеля")
    closePolicy: Popup.CloseOnEscape

    function createNew() {
        const kp = awg.generateKeypair()
        originalName = ""
        nameField.text = awg.uniqueName("awg0")
        editor.text = awg.emptyTunnelTemplate(kp.privateKey || "")
        resetState()
        open()
        nameField.forceActiveFocus()
        nameField.selectAll()
    }

    function editExisting(name) {
        waitingForConfig = true
        awg.fetchConfig(name)   // may ask for the admin password (the file holds the private key)
    }

    function resetState() {
        saveError = ""
        validationError = ""
        hasScripts = false
        updatePublicKey()
        validateTimer.restart()
    }

    function updatePublicKey() {
        const m = editor.text.match(/^\s*PrivateKey\s*=\s*([A-Za-z0-9+\/=]{44})\s*$/mi)
        publicKey = m ? awg.publicKeyFor(m[1]) : ""
    }

    Connections {
        target: awg
        function onConfigFetched(name, text) {
            if (!dlg.waitingForConfig) return
            dlg.waitingForConfig = false
            dlg.originalName = name
            nameField.text = name
            editor.text = text
            dlg.resetState()
            dlg.open()
            editor.forceActiveFocus()
        }
        function onOperationFailed(op, msg) { if (op === "edit") dlg.waitingForConfig = false }
        function onValidationResult(text, result) {
            if (text !== editor.text) return
            dlg.validationError = result.ok ? "" : result.error
            dlg.hasScripts = !!result.hasScripts
        }
        function onSaveFinished(ok, error, name) {
            if (!dlg.visible) return
            if (ok) {
                dlg.saved(name)
                dlg.close()
            } else {
                dlg.saveError = error
            }
        }
    }

    Timer {
        id: validateTimer
        interval: 350
        onTriggered: { awg.validate(editor.text); dlg.updatePublicKey() }
    }

    SystemPalette { id: sysPal }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        GridLayout {
            columns: 2
            columnSpacing: 12
            rowSpacing: 6
            Layout.fillWidth: true
            Label { text: dlg.t("Name:", "Имя:") }
            TextField {
                id: nameField
                Layout.fillWidth: true
                maximumLength: 15
                validator: RegularExpressionValidator { regularExpression: /[a-zA-Z0-9_=+.\-]{0,15}/ }
                placeholderText: dlg.t("up to 15 characters: a-z 0-9 _ = + . -", "до 15 символов: a-z 0-9 _ = + . -")
            }
            Label { text: dlg.t("Public key:", "Открытый ключ:") }
            RowLayout {
                Layout.fillWidth: true
                TextField {
                    Layout.fillWidth: true
                    readOnly: true
                    text: dlg.publicKey
                    font.family: "monospace"
                    placeholderText: dlg.t("(derived from PrivateKey)", "(вычисляется из PrivateKey)")
                }
                ToolButton {
                    icon.name: "edit-copy"
                    text: icon.name === "" ? "⧉" : ""
                    enabled: dlg.publicKey !== ""
                    onClicked: awg.copyToClipboard(dlg.publicKey)
                    ToolTip.visible: hovered
                    ToolTip.text: dlg.t("Copy public key (give it to the server admin)", "Скопировать открытый ключ (передайте администратору сервера)")
                }
            }
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextArea {
                id: editor
                font.family: "monospace"
                wrapMode: TextEdit.NoWrap
                selectByMouse: true
                persistentSelection: true
                tabStopDistance: 32
                onTextChanged: validateTimer.restart()
                background: Rectangle {
                    color: sysPal.base
                    border.color: dlg.validationError !== "" ? root.errColor : sysPal.mid
                    border.width: 1
                    radius: 3
                }
            }
        }

        ConfigHighlighter {
            document: editor.textDocument
            dark: sysPal.base.hslLightness < 0.5
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            visible: text !== ""
            color: root.errColor
            text: app.localize(dlg.saveError !== "" ? dlg.saveError : dlg.validationError)
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            visible: dlg.hasScripts && !awg.info.allowScripts
            color: root.warnColor
            text: dlg.t("PreUp/PostUp/PreDown/PostDown scripts run as root and are disabled. Remove them to save this tunnel.",
                        "Скрипты PreUp/PostUp/PreDown/PostDown выполняются от root и запрещены. Удалите их, чтобы сохранить туннель.")
        }
    }

    // Plain buttons: Save must keep the dialog open until the daemon accepts the config.
    footer: Pane {
        RowLayout {
            anchors.fill: parent
            Item { Layout.fillWidth: true }
            Button {
                text: dlg.t("&Save", "&Сохранить")
                highlighted: true
                enabled: awg.isValidName(nameField.text) && !awg.busy
                onClicked: {
                    dlg.saveError = ""
                    awg.saveTunnel(dlg.originalName, nameField.text, editor.text)
                }
            }
            Button {
                text: dlg.t("Cancel", "Отмена")
                onClicked: dlg.close()
            }
        }
    }
}
