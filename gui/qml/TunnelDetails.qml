// SPDX-License-Identifier: MIT OR Apache-2.0
// Right-hand pane: interface, obfuscation and peer details of one tunnel (like the Windows client).
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: view
    property string name: ""
    property var info: ({})
    property var status: ({})
    readonly property string state: {
        for (const t of awg.tunnels) if (t.name === name) return t.state
        return "inactive"
    }
    readonly property bool autostart: {
        for (const t of awg.tunnels) if (t.name === name) return !!t.autostart
        return false
    }
    readonly property var iface: info.interface || ({})
    readonly property var obf: iface.Obfuscation || ({})
    readonly property var obfKeys: Object.keys(obf)
    signal editRequested()

    function t(en, ruText) { return app.ru ? ruText : en }
    SystemPalette { id: sysPal }
    contentWidth: availableWidth
    clip: true

    function reload() {
        if (name !== "") awg.loadTunnel(name)
        if (name !== "" && state === "active") awg.loadStatus(name)
    }
    onNameChanged: { info = ({}); status = ({}); reload() }
    onStateChanged: reload()
    Component.onCompleted: reload()

    Connections {
        target: awg
        function onTunnelLoaded(n, details) { if (n === view.name) view.info = details }
        function onStatusLoaded(n, st) { if (n === view.name) view.status = st }
        function onSaveFinished(ok, error, n) { if (ok && n === view.name) view.reload() }
        function onServiceAvailableChanged() { if (awg.serviceAvailable) view.reload() }
    }

    Timer {
        interval: 1000
        repeat: true
        running: view.state === "active" && view.visible && Qt.application.state === Qt.ApplicationActive
        onTriggered: awg.loadStatus(view.name)
    }

    // QVariantList arrives as a sequence wrapper, not a JS Array.
    function list(v) {
        if (v === undefined || v === null) return ""
        if (typeof v === "string") return v
        const out = []
        for (let i = 0; i < v.length; ++i) out.push(v[i])
        return out.join(", ")
    }

    function ago(ts, now) {
        if (!ts) return t("never", "не было")
        let s = Math.max(0, now - ts)
        const d = Math.floor(s / 86400); s -= d * 86400
        const h = Math.floor(s / 3600); s -= h * 3600
        const m = Math.floor(s / 60); s -= m * 60
        const parts = []
        if (d) parts.push(d + (app.ru ? " д" : (d === 1 ? " day" : " days")))
        if (h) parts.push(h + (app.ru ? " ч" : (h === 1 ? " hour" : " hours")))
        if (m) parts.push(m + (app.ru ? " мин" : (m === 1 ? " minute" : " minutes")))
        if (s || parts.length === 0) parts.push(s + (app.ru ? " с" : (s === 1 ? " second" : " seconds")))
        return parts.join(", ") + (app.ru ? " назад" : " ago")
    }

    function runtimePeer(pub) {
        const peers = status.peers || []
        for (const p of peers) if (p.publicKey === pub) return p
        return null
    }

    component InfoRow: RowLayout {
        id: r
        property string label
        property string value
        property bool copyable: false
        property color valueColor: sysPal.text
        visible: value !== ""
        Layout.fillWidth: true
        spacing: 12
        Label {
            text: r.label
            Layout.preferredWidth: 190
            Layout.alignment: Qt.AlignTop
            horizontalAlignment: Text.AlignRight
            opacity: 0.7
        }
        TextEdit {
            text: r.value
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            color: r.valueColor
            selectionColor: sysPal.highlight
            selectedTextColor: sysPal.highlightedText
            font: Qt.application.font
            Layout.fillWidth: true
        }
        ToolButton {
            visible: r.copyable
            icon.name: "edit-copy"
            text: icon.name === "" ? "⧉" : ""
            display: AbstractButton.IconOnly
            implicitHeight: 24
            implicitWidth: 24
            ToolTip.visible: hovered
            ToolTip.text: view.t("Copy", "Копировать")
            onClicked: awg.copyToClipboard(r.value)
        }
    }

    ColumnLayout {
        width: view.availableWidth
        spacing: 12

        // ---- header
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.bottomMargin: 0
            spacing: 12
            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                Label {
                    text: view.name
                    font.pointSize: Qt.application.font.pointSize * 1.6
                    font.bold: true
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                RowLayout {
                    spacing: 6
                    Rectangle {
                        width: 10; height: 10; radius: 5
                        color: root.stateColor(view.state)
                    }
                    Label { text: root.stateText(view.state); opacity: 0.8 }
                }
            }
            Button {
                id: toggleButton
                highlighted: view.state === "inactive"
                enabled: awg.serviceAvailable && view.info.valid !== false && view.state !== "deactivating"
                icon.name: view.state === "inactive" ? "network-connect" : "network-disconnect"
                text: view.state === "inactive" ? view.t("&Activate", "&Подключить")
                     : view.state === "activating" ? view.t("&Cancel", "&Отмена")
                     : view.t("&Deactivate", "&Отключить")
                Layout.preferredWidth: Math.max(implicitWidth, 150)
                onClicked: awg.setActive(view.name, view.state === "inactive")
            }
        }

        Label {
            visible: view.info.error !== undefined && view.info.error !== ""
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            wrapMode: Text.Wrap
            color: root.errColor
            text: (view.info.valid === false ? view.t("This configuration is invalid: ", "Конфигурация повреждена: ") : "")
                  + app.localize(view.info.error || "")
        }

        // ---- interface
        GroupBox {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            title: view.t("Interface: %1", "Интерфейс: %1").arg(view.name)
            ColumnLayout {
                anchors.fill: parent
                spacing: 6
                InfoRow { label: view.t("Public key:", "Открытый ключ:"); value: view.info.publicKey || ""; copyable: true }
                InfoRow { label: view.t("Listen port:", "Порт:"); value: view.status.listenPort || view.iface.ListenPort || "" }
                InfoRow { label: "MTU:"; value: view.iface.MTU || "" }
                InfoRow { label: view.t("Addresses:", "Адреса:"); value: view.list(view.iface.Address) }
                InfoRow { label: view.t("DNS servers:", "DNS-серверы:"); value: view.list(view.iface.DNS) }
                InfoRow { label: view.t("Table:", "Таблица маршрутов:"); value: view.iface.Table || "" }
                InfoRow { label: "FwMark:"; value: view.iface.FwMark || "" }
                InfoRow {
                    label: view.t("Scripts:", "Скрипты:")
                    value: (view.iface.Scripts || []).length === 0 ? ""
                           : view.list(view.iface.Scripts) + (awg.info.allowScripts ? "" : view.t(" (disabled by policy)", " (запрещены политикой)"))
                }
            }
        }

        // ---- AmneziaWG obfuscation
        GroupBox {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            title: view.t("AmneziaWG obfuscation", "Обфускация AmneziaWG")
            ColumnLayout {
                anchors.fill: parent
                spacing: 6
                Label {
                    visible: view.obfKeys.length === 0
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    opacity: 0.7
                    text: view.t("Not used — this tunnel behaves like plain WireGuard.",
                                 "Не используется — туннель работает как обычный WireGuard.")
                }
                InfoRow {
                    label: view.t("Junk packets (Jc, Jmin–Jmax):", "Мусорные пакеты (Jc, Jmin–Jmax):")
                    value: view.obf.Jc !== undefined ? view.obf.Jc + " × " + (view.obf.Jmin || "?") + "–" + (view.obf.Jmax || "?") + view.t(" bytes", " байт") : ""
                }
                InfoRow {
                    label: view.t("Padding (S1–S4):", "Паддинг (S1–S4):")
                    value: ["S1", "S2", "S3", "S4"].filter(k => view.obf[k] !== undefined).map(k => k + "=" + view.obf[k]).join("  ")
                }
                InfoRow {
                    label: view.t("Magic headers (H1–H4):", "Заголовки (H1–H4):")
                    value: ["H1", "H2", "H3", "H4"].filter(k => view.obf[k] !== undefined).map(k => k + "=" + view.obf[k]).join("  ")
                }
                InfoRow {
                    label: view.t("Signature packets:", "Пакеты-имитации:")
                    value: ["I1", "I2", "I3", "I4", "I5"].filter(k => view.obf[k] !== undefined).join(", ")
                }
                Repeater {
                    model: ["HeaderProtectionKey", "ContentPaddingAddition", "RekeyAfterTime", "RekeyTimeout", "RejectAfterTime",
                            "KeepaliveTimeout", "MaxHandshakeAttempts", "RandomTrailers", "DisableCookies"]
                    InfoRow {
                        required property string modelData
                        label: modelData + ":"
                        value: view.obf[modelData] !== undefined ? (view.obf[modelData] === "enabled" ? view.t("enabled", "включено") : view.obf[modelData]) : ""
                    }
                }
            }
        }

        // ---- peers
        Repeater {
            model: view.info.peers || []
            GroupBox {
                id: peerBox
                required property var modelData
                readonly property var rt: view.runtimePeer(modelData.PublicKey)
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                title: view.t("Peer", "Пир")
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 6
                    InfoRow { label: view.t("Public key:", "Открытый ключ:"); value: peerBox.modelData.PublicKey || ""; copyable: true }
                    InfoRow { label: view.t("Preshared key:", "Общий ключ (PSK):"); value: peerBox.modelData.PresharedKey ? view.t("enabled", "используется") : "" }
                    InfoRow { label: view.t("Allowed IPs:", "Разрешённые IP:"); value: view.list(peerBox.modelData.AllowedIPs) }
                    InfoRow {
                        label: view.t("Endpoint:", "Сервер (Endpoint):")
                        value: peerBox.rt && peerBox.rt.endpoint ? peerBox.rt.endpoint : (peerBox.modelData.Endpoint || "")
                        copyable: true
                    }
                    InfoRow {
                        label: view.t("Persistent keepalive:", "Keepalive:")
                        value: peerBox.modelData.PersistentKeepalive ? peerBox.modelData.PersistentKeepalive + view.t(" s", " с") : ""
                    }
                    InfoRow {
                        label: view.t("Latest handshake:", "Последнее рукопожатие:")
                        value: peerBox.rt ? view.ago(peerBox.rt.latestHandshake, view.status.now) : ""
                        valueColor: peerBox.rt && peerBox.rt.latestHandshake && view.status.now - peerBox.rt.latestHandshake < 180
                                    ? root.okColor : (peerBox.rt ? root.warnColor : sysPal.text)
                    }
                    InfoRow {
                        label: view.t("Transfer:", "Трафик:")
                        value: peerBox.rt ? view.t("%1 received, %2 sent", "получено %1, отправлено %2")
                                              .arg(awg.formatBytes(peerBox.rt.rx)).arg(awg.formatBytes(peerBox.rt.tx)) : ""
                    }
                }
            }
        }

        // ---- footer actions
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.topMargin: 4
            CheckBox {
                text: view.t("Activate at system startup", "Подключать при загрузке системы")
                checked: view.autostart
                enabled: awg.serviceAvailable && awg.info.systemd === true
                onToggled: awg.setAutostart(view.name, checked)
            }
            Item { Layout.fillWidth: true }
            Button {
                icon.name: "document-edit"
                text: view.t("&Edit", "&Редактировать")
                enabled: awg.serviceAvailable
                onClicked: view.editRequested()
            }
        }
    }
}
