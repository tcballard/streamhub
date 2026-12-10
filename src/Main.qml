import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import OmarchyStreaming 1.0

ApplicationWindow {
    id: win
    width: 1020
    height: 680
    minimumWidth: 680
    minimumHeight: 480
    visible: true
    title: "Omarchy Streaming"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool typing: searchField.activeFocus
    property int selectedIndex: -1

    Connections {
        target: backend
        function onResultsChanged() {
            win.selectedIndex = backend.results.length > 0 ? 0 : -1
        }
    }

    function playSelected() {
        if (win.selectedIndex >= 0 && win.selectedIndex < backend.results.length) {
            const item = backend.results[win.selectedIndex]
            backend.playVideo(item.url, item.title, item.channel)
        }
    }

    function toggleFullscreen() {
        win.visibility = (win.visibility === Window.FullScreen) ? Window.Windowed : Window.FullScreen
    }

    Shortcut {
        sequence: "?"
        enabled: !win.typing
        onActivated: help.opened ? help.close() : help.open()
    }
    Shortcut {
        sequence: "Q"
        enabled: !win.typing
        onActivated: Qt.quit()
    }
    Shortcut {
        sequence: "/"
        enabled: !win.typing && !backend.playing
        onActivated: {
            searchField.forceActiveFocus()
            searchField.selectAll()
        }
    }
    Shortcut {
        sequence: "F"
        enabled: !win.typing
        onActivated: win.toggleFullscreen()
    }
    Shortcut {
        sequence: "Space"
        enabled: !win.typing && backend.playing
        onActivated: if (playerLoader.item) playerLoader.item.togglePause()
    }
    Shortcut {
        sequence: "Left"
        enabled: !win.typing && backend.playing
        onActivated: if (playerLoader.item) playerLoader.item.seekRelative(-10)
    }
    Shortcut {
        sequence: "Right"
        enabled: !win.typing && backend.playing
        onActivated: if (playerLoader.item) playerLoader.item.seekRelative(10)
    }
    Shortcut {
        sequence: "Up"
        enabled: !win.typing && !backend.playing && backend.results.length > 0
        onActivated: {
            win.selectedIndex = Math.max(0, win.selectedIndex - 1)
            resultsList.positionViewAtIndex(win.selectedIndex, ListView.Contain)
        }
    }
    Shortcut {
        sequence: "Down"
        enabled: !win.typing && !backend.playing && backend.results.length > 0
        onActivated: {
            win.selectedIndex = Math.min(backend.results.length - 1, win.selectedIndex + 1)
            resultsList.positionViewAtIndex(win.selectedIndex, ListView.Contain)
        }
    }
    Shortcut {
        sequence: "Return"
        enabled: !win.typing && !backend.playing && win.selectedIndex >= 0
        onActivated: win.playSelected()
    }
    Shortcut {
        sequence: "Escape"
        enabled: true
        onActivated: {
            if (help.opened) {
                help.close()
            } else if (backend.playing) {
                if (playerLoader.item) playerLoader.item.stop()
                backend.stopPlayback()
            } else if (win.typing) {
                browseRoot.forceActiveFocus()
            } else if (win.visibility === Window.FullScreen) {
                win.visibility = Window.Windowed
            } else {
                backend.clearResults()
            }
        }
    }

    Item {
        id: browseRoot
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        // ── Browse & Search View ───────────────────────────────────────────
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 18
            visible: !backend.playing

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                ColumnLayout {
                    spacing: 2
                    Label {
                        text: "Omarchy Streaming"
                        font.pixelSize: 24
                        font.weight: Font.DemiBold
                        color: theme.foreground
                    }
                    Label {
                        objectName: "statusLabel"
                        text: backend.statusMessage
                        font.pixelSize: 13
                        color: theme.colors.muted || theme.foreground
                        opacity: 0.85
                    }
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    radius: Math.min(6, theme.radius)
                    color: theme.colors.lighter_background || theme.colors.selection
                    implicitHeight: 28
                    implicitWidth: hwText.implicitWidth + 18
                    Label {
                        id: hwText
                        anchors.centerIn: parent
                        text: backend.hwLabel
                        font.pixelSize: 12
                        font.family: "monospace"
                        color: theme.colors.cyan || theme.accent
                    }
                }

                Rectangle {
                    radius: Math.min(6, theme.radius)
                    color: theme.colors.lighter_background || theme.colors.selection
                    implicitHeight: 28
                    implicitWidth: remoteLabel.implicitWidth + 18
                    Label {
                        id: remoteLabel
                        anchors.centerIn: parent
                        text: backend.siriRemoteConnected ? qsTr("Siri Remote") : qsTr("No Remote")
                        font.pixelSize: 12
                        color: backend.siriRemoteConnected ? (theme.colors.green || theme.accent) : (theme.colors.muted || theme.foreground)
                    }
                }
            }

            // Bundled Apps Row
            RowLayout {
                Layout.fillWidth: true
                spacing: 14

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 84
                    radius: theme.radius
                    color: ytMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background)
                    border.width: 1
                    border.color: ytMouse.containsMouse ? (theme.colors.red || theme.accent) : theme.colors.selection

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 14

                        Rectangle {
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            radius: Math.min(8, theme.radius)
                            color: theme.background
                            border.width: 1
                            border.color: theme.colors.red || theme.accent
                            Label {
                                anchors.centerIn: parent
                                text: "MPV"
                                font.pixelSize: 11
                                font.bold: true
                                font.family: "monospace"
                                color: theme.colors.red || theme.accent
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                text: "YouTube"
                                font.pixelSize: 17
                                font.weight: Font.DemiBold
                            }
                            Label {
                                text: qsTr("In-window libmpv playback (right-click for web)")
                                font.pixelSize: 12
                                opacity: 0.7
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }

                    MouseArea {
                        id: ytMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: Qt.PointingHandCursor
                        onClicked: (mouse) => {
                            if (mouse.button === Qt.RightButton)
                                backend.launchYouTubeWeb()
                            else
                                searchField.forceActiveFocus()
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 84
                    radius: theme.radius
                    color: nfMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background)
                    border.width: 1
                    border.color: nfMouse.containsMouse ? (theme.colors.orange || theme.accent) : theme.colors.selection

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 14

                        Rectangle {
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            radius: Math.min(8, theme.radius)
                            color: theme.background
                            border.width: 1
                            border.color: theme.colors.orange || theme.accent
                            Label {
                                anchors.centerIn: parent
                                text: "DRM"
                                font.pixelSize: 11
                                font.bold: true
                                font.family: "monospace"
                                color: theme.colors.orange || theme.accent
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                text: "Netflix"
                                font.pixelSize: 17
                                font.weight: Font.DemiBold
                            }
                            Label {
                                text: qsTr("Frameless DRM webapp (Kodi on aarch64)")
                                font.pixelSize: 12
                                opacity: 0.7
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }

                    MouseArea {
                        id: nfMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.launchNetflix()
                    }
                }
            }

            // Search Row
            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                TextField {
                    id: searchField
                    objectName: "searchField"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Search YouTube...")
                    Material.roundedScale: theme.radius
                    onAccepted: {
                        backend.searchYouTube(text)
                        browseRoot.forceActiveFocus()
                    }
                }

                Button {
                    id: searchButton
                    objectName: "searchButton"
                    text: backend.searching ? qsTr("Searching...") : qsTr("Search")
                    enabled: !backend.searching && searchField.text.trim().length > 0
                    highlighted: true
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: {
                        backend.searchYouTube(searchField.text)
                        browseRoot.forceActiveFocus()
                    }
                    contentItem: Label {
                        text: searchButton.text
                        font: searchButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // Results List
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: theme.radius
                color: theme.colors.dark_background || theme.background
                border.width: 1
                border.color: theme.colors.selection
                clip: true

                Label {
                    anchors.centerIn: parent
                    visible: backend.results.length === 0 && !backend.searching
                    text: qsTr("Search YouTube above to play right inside this window")
                    opacity: 0.65
                }

                BusyIndicator {
                    anchors.centerIn: parent
                    running: backend.searching
                    visible: backend.searching
                }

                ListView {
                    id: resultsList
                    objectName: "resultsList"
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6
                    visible: backend.results.length > 0 && !backend.searching
                    model: backend.results

                    delegate: Item {
                        required property var modelData
                        required property int index
                        width: resultsList.width
                        height: 58

                        Rectangle {
                            anchors.fill: parent
                            radius: Math.min(6, theme.radius)
                            color: (index === win.selectedIndex || rowMouse.containsMouse)
                                ? theme.colors.selection
                                : "transparent"
                            border.width: index === win.selectedIndex ? 1 : 0
                            border.color: theme.accent

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                spacing: 12

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Label {
                                        text: modelData.title
                                        font.pixelSize: 15
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                    Label {
                                        text: modelData.channel
                                        font.pixelSize: 12
                                        opacity: 0.7
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                }

                                Rectangle {
                                    implicitWidth: durLbl.implicitWidth + 14
                                    implicitHeight: 24
                                    radius: Math.min(4, theme.radius)
                                    color: theme.colors.lighter_background || theme.background
                                    Label {
                                        id: durLbl
                                        anchors.centerIn: parent
                                        text: modelData.duration
                                        font.pixelSize: 12
                                        font.family: "monospace"
                                        color: theme.colors.cyan || theme.accent
                                    }
                                }
                            }

                            MouseArea {
                                id: rowMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    win.selectedIndex = index
                                    backend.playVideo(modelData.url, modelData.title, modelData.channel)
                                }
                            }
                        }
                    }
                }
            }
        }

        // ── Embedded In-Window Video Player View ───────────────────────────
        Item {
            id: playerContainer
            anchors.fill: parent
            visible: backend.playing

            Rectangle {
                anchors.fill: parent
                color: "#000000"
            }

            Loader {
                id: playerLoader
                anchors.fill: parent
                active: backend.playing
                sourceComponent: Component {
                    MpvItem {
                        id: mpv
                        Component.onCompleted: {
                            if (backend.currentUrl.length > 0)
                                mpv.loadUrl(backend.currentUrl)
                        }
                        Connections {
                            target: backend
                            function onCurrentVideoChanged() {
                                if (backend.playing && backend.currentUrl.length > 0)
                                    mpv.loadUrl(backend.currentUrl)
                            }
                        }
                        onPlaybackEnded: backend.stopPlayback()
                    }
                }
            }

            // Buffering overlay while yt-dlp resolves & mpv buffers
            ColumnLayout {
                anchors.centerIn: parent
                spacing: 12
                visible: playerLoader.item ? playerLoader.item.buffering : true

                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: parent.visible
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Loading stream...")
                    color: "#ffffff"
                    font.pixelSize: 14
                }
            }

            // Top bar overlay
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 54
                color: Qt.rgba(0, 0, 0, 0.65)

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 12

                    Button {
                        text: qsTr("Back")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: {
                            if (playerLoader.item) playerLoader.item.stop()
                            backend.stopPlayback()
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: backend.currentTitle
                        color: "#ffffff"
                        font.pixelSize: 15
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }

                    Button {
                        text: win.visibility === Window.FullScreen ? qsTr("Window") : qsTr("Fullscreen")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: win.toggleFullscreen()
                    }
                }
            }

            // Bottom playback controls overlay
            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 64
                color: Qt.rgba(0, 0, 0, 0.7)

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 12

                    Button {
                        text: (playerLoader.item && playerLoader.item.paused) ? qsTr("Play") : qsTr("Pause")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: if (playerLoader.item) playerLoader.item.togglePause()
                    }

                    Label {
                        text: backend.formatTime(playerLoader.item ? playerLoader.item.position : 0)
                        color: "#ffffff"
                        font.family: "monospace"
                        font.pixelSize: 12
                    }

                    Slider {
                        id: seekSlider
                        Layout.fillWidth: true
                        from: 0
                        to: Math.max(1, playerLoader.item ? playerLoader.item.duration : 1)
                        value: pressed ? value : (playerLoader.item ? playerLoader.item.position : 0)
                        onMoved: if (playerLoader.item) playerLoader.item.seekAbsolute(value)
                    }

                    Label {
                        text: backend.formatTime(playerLoader.item ? playerLoader.item.duration : 0)
                        color: "#ffffff"
                        font.family: "monospace"
                        font.pixelSize: 12
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "/", action: qsTr("Search YouTube") },
                    { keys: "Space", action: qsTr("Play or pause video") },
                    { keys: "← / →", action: qsTr("Seek backward or forward 10 s") },
                    { keys: "F", action: qsTr("Toggle fullscreen") },
                    { keys: "Esc", action: qsTr("Stop video or clear search") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 72
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
