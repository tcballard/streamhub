import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    required property var host
    readonly property alias services: desktopServices
    readonly property alias control: desktopControl

    // ─── Services & Accounts Manager Overlay ───────────────────────────────
    Popup {
        id: desktopServices
        objectName: backend.tvMode ? "" : "servicesModal"
        anchors.centerIn: Overlay.overlay
        width: Math.min(host.width - 64, 560)
        height: Math.min(host.height - 64, 580)
        modal: true
        focus: true
        padding: 22
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: backend.tvMode ? 0 : (theme.radius > 0 ? theme.radius : 12)
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        text: qsTr("Services & Accounts")
                        font.pixelSize: 18
                        font.weight: Font.Bold
                    }
                    Label {
                        text: qsTr("Toggle streaming services, sign in, or add your own")
                        font.pixelSize: 12
                        opacity: 0.65
                    }
                }
                Button {
                    text: "×"
                    flat: true
                    onClicked: desktopServices.close()
                }
            }

            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                model: backend.allServices

                delegate: Rectangle {
                    id: svcRow
                    required property var modelData
                    width: ListView.view.width
                    height: 52
                    radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius, 10) : 8)
                    color: theme.colors.lighter_background || theme.colors.selection

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 10
                        spacing: 12

                        Item {
                            Layout.preferredWidth: 42
                            Layout.preferredHeight: 24
                            Image {
                                anchors.fill: parent
                                visible: svcRow.modelData.icon && svcRow.modelData.icon.length > 0
                                source: (svcRow.modelData.icon && svcRow.modelData.icon.length > 0)
                                        ? backend.themedIcon(svcRow.modelData.icon,
                                                             svcRow.modelData.enabled === true ? theme.accent : theme.foreground,
                                                             theme.background)
                                        : ""
                                sourceSize.width: 120
                                sourceSize.height: 60
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                            }
                            Rectangle {
                                anchors.centerIn: parent
                                width: 34
                                height: 22
                                radius: backend.tvMode ? 0 : 5
                                visible: !(svcRow.modelData.icon && svcRow.modelData.icon.length > 0)
                                color: "transparent"
                                border.width: 1
                                border.color: svcRow.modelData.enabled === true ? theme.accent : theme.colors.selection
                                Label {
                                    anchors.centerIn: parent
                                    text: svcRow.modelData.badge || "?"
                                    font.pixelSize: 10
                                    font.bold: true
                                    color: svcRow.modelData.enabled === true ? theme.accent : theme.foreground
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                text: svcRow.modelData.name
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Label {
                                text: svcRow.modelData.custom ? qsTr("Custom service") : svcRow.modelData.url
                                textFormat: Text.PlainText
                                font.pixelSize: 11
                                opacity: 0.55
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }

                        Button {
                            visible: svcRow.modelData.id === "youtube"
                            text: qsTr("Sign in")
                            flat: true
                            onClicked: {
                                desktopServices.close()
                                backend.openYouTubeWeb()
                            }
                        }

                        Button {
                            text: svcRow.modelData.id === "youtube" ? qsTr("Home") : qsTr("Open")
                            flat: true
                            onClicked: {
                                desktopServices.close()
                                backend.openService(svcRow.modelData.id)
                            }
                        }

                        Button {
                            visible: svcRow.modelData.custom === true
                            text: "×"
                            flat: true
                            onClicked: backend.removeCustomService(svcRow.modelData.id)
                        }

                        Rectangle {
                            Layout.preferredWidth: 40
                            Layout.preferredHeight: 22
                            radius: backend.tvMode ? 0 : 11
                            opacity: svcRow.modelData.id === "youtube" ? 0.5 : 1.0
                            color: svcRow.modelData.enabled === true ? theme.accent : theme.colors.selection
                            Behavior on color { ColorAnimation { duration: 120 } }

                            Rectangle {
                                width: 16
                                height: 16
                                radius: backend.tvMode ? 0 : 8
                                anchors.verticalCenter: parent.verticalCenter
                                x: svcRow.modelData.enabled === true ? parent.width - width - 3 : 3
                                color: svcRow.modelData.enabled === true ? theme.accentForeground : theme.foreground
                                Behavior on x { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                            }

                            MouseArea {
                                anchors.fill: parent
                                enabled: svcRow.modelData.id !== "youtube"
                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: backend.toggleService(svcRow.modelData.id)
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: theme.colors.selection
            }

            // YouTube browser cookie session selector
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: qsTr("YouTube login")
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    opacity: 0.8
                }

                Item { Layout.fillWidth: true }

                Repeater {
                    model: [
                        { label: qsTr("Off"), spec: "" },
                        { label: "Chromium", spec: "chromium+gnomekeyring" },
                        { label: "Chrome", spec: "chrome+gnomekeyring" },
                        { label: "Firefox", spec: "firefox" }
                    ]
                    delegate: Rectangle {
                        id: cookieOpt
                        required property var modelData
                        readonly property bool selected: backend.cookieBrowser === modelData.spec
                        implicitHeight: 28
                        implicitWidth: cookieLbl.implicitWidth + 18
                        radius: backend.tvMode ? 0 : 14
                        color: selected ? theme.accent : (cookieMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background))
                        border.width: selected ? 0 : 1
                        border.color: theme.colors.selection

                        Label {
                            id: cookieLbl
                            anchors.centerIn: parent
                            text: cookieOpt.modelData.label
                            font.pixelSize: 11
                            font.weight: cookieOpt.selected ? Font.DemiBold : Font.Normal
                            color: cookieOpt.selected ? theme.accentForeground : theme.foreground
                        }

                        MouseArea {
                            id: cookieMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                backend.setCookieBrowser(cookieOpt.modelData.spec)
                                backend.loadCategory(cookieOpt.modelData.spec.length > 0 ? "Home" : "Trending")
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: theme.colors.selection
            }

            // Add custom service form
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: customNameField
                    Layout.preferredWidth: 140
                    placeholderText: qsTr("Name (e.g. Plex)")
                    font.pixelSize: 12
                }

                TextField {
                    id: customUrlField
                    Layout.fillWidth: true
                    placeholderText: qsTr("https://...")
                    font.pixelSize: 12
                    onAccepted: addCustomBtn.clicked()
                }

                Button {
                    id: addCustomBtn
                    text: qsTr("Add")
                    highlighted: true
                    enabled: customNameField.text.trim().length > 0 && customUrlField.text.trim().length > 0
                    contentItem: Label {
                        text: addCustomBtn.text
                        font: addCustomBtn.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: {
                        if (backend.addCustomService(customNameField.text, customUrlField.text)) {
                            customNameField.text = ""
                            customUrlField.text = ""
                        }
                    }
                }
            }
        }
    }

    // ─── tvOS Slide-Over Control Center (Audio Output & Makase Modes) ──────
    Popup {
        id: desktopControl
        objectName: backend.tvMode ? "" : "controlCenter"
        x: host.width - width - 16
        y: 16
        width: Math.min(host.width - 32, 360)
        height: host.height - 32
        modal: true
        focus: true
        padding: 20
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius + 4, 16) : 14)
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 16

            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: qsTr("Control Center")
                    font.pixelSize: 18
                    font.weight: Font.Bold
                    Layout.fillWidth: true
                }
                Button {
                    text: "×"
                    flat: true
                    onClicked: desktopControl.close()
                }
            }

            // Makase Desktop Mode Switcher
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: qsTr("Display Mode")
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    opacity: 0.7
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Repeater {
                        model: [
                            { id: "tv", label: qsTr("TV") },
                            { id: "desktop", label: qsTr("Desktop") },
                            { id: "focus", label: qsTr("Focus") }
                        ]
                        delegate: Rectangle {
                            id: modePill
                            required property var modelData
                            readonly property bool active: backend.makaseMode === modelData.id
                            Layout.fillWidth: true
                            Layout.preferredHeight: 38
                            radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius, 10) : 8)
                            color: active ? theme.accent : (modeMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background))
                            border.width: active ? 0 : 1
                            border.color: theme.colors.selection

                            Label {
                                anchors.centerIn: parent
                                text: modePill.modelData.label
                                font.pixelSize: 13
                                font.weight: modePill.active ? Font.DemiBold : Font.Normal
                                color: modePill.active ? theme.accentForeground : theme.foreground
                            }

                            MouseArea {
                                id: modeMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: backend.switchMakaseMode(modePill.modelData.id)
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: theme.colors.selection
            }

            // PipeWire / Bluetooth Audio Output Switcher (essential for Apple TV HD Bluetooth audio)
            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: backend.audioBusy ? qsTr("Loading...") : backend.audioError || (backend.audioSinks.length
                        ? qsTr("Audio Output") : qsTr("No audio output detected"))
                    elide: Text.ElideRight
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    opacity: 0.7
                    Layout.fillWidth: true
                }
                Button {
                    text: qsTr("Bluetooth")
                    flat: true
                    onClicked: backend.launchBluetoothSettings()
                }
                Button {
                    text: "↻"
                    flat: true
                    enabled: !backend.audioBusy
                    onClicked: backend.refreshControlCenter()
                }
            }

            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                model: backend.audioSinks

                delegate: Rectangle {
                    id: sinkRow
                    required property var modelData
                    width: ListView.view.width
                    height: 46
                    radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius, 10) : 8)
                    color: modelData.active ? theme.accent : (sinkMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background))
                    border.width: modelData.active ? 0 : 1
                    border.color: theme.colors.selection

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 10

                        Label {
                            text: sinkRow.modelData.bluetooth ? "BT" : "🔊"
                            font.pixelSize: sinkRow.modelData.bluetooth ? 11 : 14
                            font.bold: true
                            font.family: "monospace"
                            color: sinkRow.modelData.active ? theme.accentForeground : theme.accent
                        }
                        Label {
                            text: sinkRow.modelData.description
                            font.pixelSize: 12
                            font.weight: sinkRow.modelData.active ? Font.DemiBold : Font.Normal
                            color: sinkRow.modelData.active ? theme.accentForeground : theme.foreground
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }

                    MouseArea {
                        id: sinkMouse
                        enabled: !backend.audioBusy && !sinkRow.modelData.active
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.setAudioSink(sinkRow.modelData.name)
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: theme.colors.selection
            }

            // SponsorBlock toggle
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Label {
                    text: qsTr("SponsorBlock auto-skip")
                    font.pixelSize: 12
                    Layout.fillWidth: true
                }
                Rectangle {
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 22
                    radius: backend.tvMode ? 0 : 11
                    color: backend.sponsorBlockEnabled ? theme.accent : theme.colors.selection
                    Behavior on color { ColorAnimation { duration: 120 } }
                    Rectangle {
                        width: 16
                        height: 16
                        radius: backend.tvMode ? 0 : 8
                        anchors.verticalCenter: parent.verticalCenter
                        x: backend.sponsorBlockEnabled ? parent.width - width - 3 : 3
                        color: backend.sponsorBlockEnabled ? theme.accentForeground : theme.foreground
                        Behavior on x { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.setSponsorBlockEnabled(!backend.sponsorBlockEnabled)
                    }
                }
            }

            // Quick playback info & Quit
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Label {
                    text: backend.hwLabel
                    font.family: "monospace"
                    font.pixelSize: 11
                    opacity: 0.65
                    Layout.fillWidth: true
                }
                Button {
                    text: qsTr("Quit")
                    flat: true
                    onClicked: Qt.quit()
                }
            }
        }
    }
}
