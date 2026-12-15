import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Pointer-oriented transport is instantiated only for desktop or touch playback.
Item {
    required property var host
    required property var player
    objectName: "desktopPlayback"
    // Keep the transport from handling clicks behind Retry, Back or Up Next.
    visible: !host.playbackFailed && !host.upNextVideo

    // Top cinema gradient OSD
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 92
        opacity: host.osdVisible || backend.resolvingStream || backend.streamError.length > 0 || (player && (player.paused || player.buffering)) ? 1.0 : 0.0
        visible: !backend.tvMode && opacity > 0.01
        Behavior on opacity { NumberAnimation { duration: 200 } }

        gradient: Gradient {
            GradientStop { position: 0.0; color: "#E6000000" }
            GradientStop { position: 1.0; color: "#00000000" }
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            anchors.topMargin: 16
            anchors.bottomMargin: 20
            spacing: 16

            // Translucent glass pill Back button
            Rectangle {
                implicitWidth: backRow.implicitWidth + 24
                Layout.preferredHeight: 36
                radius: backend.tvMode ? 0 : 18
                color: backBtnMouse.pressed ? "#4DFFFFFF" : (backBtnMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF")
                border.width: 1
                border.color: backBtnMouse.containsMouse ? "#55FFFFFF" : "#2EFFFFFF"
                scale: backend.tvMode ? 1 : (backBtnMouse.pressed ? 0.96 : 1.0)
                Behavior on scale { NumberAnimation { duration: 80 } }

                RowLayout {
                    id: backRow
                    anchors.centerIn: parent
                    spacing: 6
                    Image {
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        source: backend.themedIcon("qrc:/icons/ui/back.svg", "#FFFFFF")
                        sourceSize.width: 32
                        sourceSize.height: 32
                        smooth: true
                    }
                    Label {
                        text: qsTr("Back")
                        color: "#FFFFFF"
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                }

                MouseArea {
                    id: backBtnMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: host.stopAndSave()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Label {
                    text: backend.currentTitle
                    font.pixelSize: 16
                    font.weight: Font.Bold
                    color: "#FFFFFF"
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Label {
                    text: backend.currentChannel
                    font.pixelSize: 12
                    color: "#B8FFFFFF"
                    visible: text.length > 0
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }

            // Translucent glass pill Fullscreen / Windowed button
            Rectangle {
                implicitWidth: topFsRow.implicitWidth + 24
                Layout.preferredHeight: 36
                radius: backend.tvMode ? 0 : 18
                color: topFsMouse.pressed ? "#4DFFFFFF" : (topFsMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF")
                border.width: 1
                border.color: topFsMouse.containsMouse ? "#55FFFFFF" : "#2EFFFFFF"
                scale: backend.tvMode ? 1 : (topFsMouse.pressed ? 0.96 : 1.0)
                Behavior on scale { NumberAnimation { duration: 80 } }

                RowLayout {
                    id: topFsRow
                    anchors.centerIn: parent
                    spacing: 7
                    Image {
                        Layout.preferredWidth: 15
                        Layout.preferredHeight: 15
                        source: backend.themedIcon(
                            host.visibility === Window.FullScreen ? "qrc:/icons/ui/windowed.svg" : "qrc:/icons/ui/fullscreen.svg",
                            "#FFFFFF"
                        )
                        sourceSize.width: 30
                        sourceSize.height: 30
                        smooth: true
                    }
                    Label {
                        text: host.visibility === Window.FullScreen ? qsTr("Windowed") : qsTr("Fullscreen")
                        color: "#FFFFFF"
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                }

                MouseArea {
                    id: topFsMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        host.toggleFullscreen()
                        host.wakeOsd()
                    }
                }
            }
        }
    }

    // Bottom cinema gradient OSD (YouTube / Apple TV scrub bar & transport)
    Rectangle {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 118
        opacity: host.osdVisible || scrubMouse.pressed || (player && (player.paused || player.buffering)) ? 1.0 : 0.0
        visible: !backend.tvMode && opacity > 0.01
        Behavior on opacity { NumberAnimation { duration: 200 } }

        gradient: Gradient {
            GradientStop { position: 0.0; color: "#00000000" }
            GradientStop { position: 0.45; color: "#AA000000" }
            GradientStop { position: 1.0; color: "#F2000000" }
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            anchors.topMargin: 16
            anchors.bottomMargin: 14
            spacing: 10

            // Custom tactile scrub bar with live hover timestamp preview
            Item {
                id: scrubBar
                Layout.fillWidth: true
                Layout.preferredHeight: 24
                readonly property double dur: Math.max(1, player ? player.duration : 1)
                readonly property double livePos: player ? player.position : 0
                property bool dragging: false
                property double dragPos: 0
                readonly property double displayPos: dragging ? dragPos : livePos
                readonly property real ratio: Math.max(0, Math.min(1, displayPos / dur))
                readonly property real hoverRatio: Math.max(0, Math.min(1, scrubMouse.mouseX / Math.max(1, width)))

                // Floating hover time preview pill
                Rectangle {
                    visible: scrubMouse.containsMouse || scrubBar.dragging
                    x: Math.max(0, Math.min(scrubBar.width - width, scrubMouse.mouseX - width / 2))
                    y: -30
                    radius: backend.tvMode ? 0 : 6
                    color: "#E6111118"
                    border.width: 1
                    border.color: theme.colors.selection
                    implicitWidth: hoverTimeLbl.implicitWidth + 16
                    implicitHeight: 24
                    Label {
                        id: hoverTimeLbl
                        anchors.centerIn: parent
                        text: backend.formatTime(scrubBar.hoverRatio * scrubBar.dur)
                        color: "#FFFFFF"
                        font.family: "monospace"
                        font.pixelSize: 11
                        font.bold: true
                    }
                }

                // Background track
                Rectangle {
                    id: trackBg
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    height: (scrubMouse.containsMouse || scrubBar.dragging) ? 7 : 4
                    radius: height / 2
                    color: "#4DFFFFFF"
                    Behavior on height { NumberAnimation { duration: 100 } }

                    // Filled progress
                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: parent.width * scrubBar.ratio
                        radius: parent.radius
                        color: theme.accent
                    }
                }

                // Scrub thumb knob
                Rectangle {
                    visible: scrubMouse.containsMouse || scrubBar.dragging
                    width: scrubBar.dragging ? 16 : 13
                    height: width
                    radius: width / 2
                    anchors.verticalCenter: parent.verticalCenter
                    x: Math.max(0, Math.min(parent.width - width, parent.width * scrubBar.ratio - width / 2))
                    color: "#FFFFFF"
                    border.width: 2
                    border.color: theme.accent
                }

                MouseArea {
                    id: scrubMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onPressed: (mouse) => {
                        scrubBar.dragging = true
                        scrubBar.dragPos = Math.max(0, Math.min(1, mouse.x / Math.max(1, width))) * scrubBar.dur
                        host.wakeOsd()
                    }
                    onPositionChanged: (mouse) => {
                        host.wakeOsd()
                        if (scrubBar.dragging) {
                            scrubBar.dragPos = Math.max(0, Math.min(1, mouse.x / Math.max(1, width))) * scrubBar.dur
                        }
                    }
                    onReleased: (mouse) => {
                        const target = Math.max(0, Math.min(1, mouse.x / Math.max(1, width))) * scrubBar.dur
                        scrubBar.dragging = false
                        if (player) player.seekAbsolute(target)
                        host.wakeOsd()
                    }
                }
            }

            // Tactile vector transport & volume bar (zero emoji)
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                // Previous video
                Rectangle {
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 36
                    radius: backend.tvMode ? 0 : 18
                    color: prevMouse.pressed ? "#44FFFFFF" : (prevMouse.containsMouse ? "#28FFFFFF" : "transparent")
                    scale: backend.tvMode ? 1 : (prevMouse.pressed ? 0.92 : 1.0)
                    Behavior on scale { NumberAnimation { duration: 80 } }
                    Image {
                        anchors.centerIn: parent
                        width: 18
                        height: 18
                        source: backend.themedIcon("qrc:/icons/ui/prev.svg", "#FFFFFF")
                        sourceSize.width: 36
                        sourceSize.height: 36
                        smooth: true
                    }
                    MouseArea {
                        id: prevMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: { backend.playPrevious(); host.wakeOsd() }
                    }
                }

                // Rewind 10s
                Rectangle {
                    Layout.preferredWidth: 38
                    Layout.preferredHeight: 36
                    radius: backend.tvMode ? 0 : 18
                    color: rwMouse.pressed ? "#44FFFFFF" : (rwMouse.containsMouse ? "#28FFFFFF" : "transparent")
                    scale: backend.tvMode ? 1 : (rwMouse.pressed ? 0.92 : 1.0)
                    Behavior on scale { NumberAnimation { duration: 80 } }
                    Image {
                        anchors.centerIn: parent
                        width: 22
                        height: 22
                        source: backend.themedIcon("qrc:/icons/ui/rewind10.svg", "#FFFFFF")
                        sourceSize.width: 44
                        sourceSize.height: 44
                        smooth: true
                    }
                    MouseArea {
                        id: rwMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: host.seekBy(-10)
                    }
                }

                // Prominent Play / Pause accent circle
                Rectangle {
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    radius: backend.tvMode ? 0 : 22
                    color: theme.accent
                    scale: backend.tvMode ? 1 : (ppMouse.pressed ? 0.92 : (ppMouse.containsMouse ? 1.06 : 1.0))
                    Behavior on scale { NumberAnimation { duration: 90 } }

                    Image {
                        readonly property bool isPaused: player ? player.paused : false
                        anchors.centerIn: parent
                        anchors.horizontalCenterOffset: isPaused ? 1 : 0
                        width: 20
                        height: 20
                        source: backend.themedIcon(
                            isPaused ? "qrc:/icons/ui/play.svg" : "qrc:/icons/ui/pause.svg",
                            theme.accentForeground
                        )
                        sourceSize.width: 40
                        sourceSize.height: 40
                        smooth: true
                    }
                    MouseArea {
                        id: ppMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (player) player.togglePause()
                            host.wakeOsd()
                        }
                    }
                }

                // Forward 10s
                Rectangle {
                    Layout.preferredWidth: 38
                    Layout.preferredHeight: 36
                    radius: backend.tvMode ? 0 : 18
                    color: ffMouse.pressed ? "#44FFFFFF" : (ffMouse.containsMouse ? "#28FFFFFF" : "transparent")
                    scale: backend.tvMode ? 1 : (ffMouse.pressed ? 0.92 : 1.0)
                    Behavior on scale { NumberAnimation { duration: 80 } }
                    Image {
                        anchors.centerIn: parent
                        width: 22
                        height: 22
                        source: backend.themedIcon("qrc:/icons/ui/forward10.svg", "#FFFFFF")
                        sourceSize.width: 44
                        sourceSize.height: 44
                        smooth: true
                    }
                    MouseArea {
                        id: ffMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: host.seekBy(10)
                    }
                }

                // Next video
                Rectangle {
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 36
                    radius: backend.tvMode ? 0 : 18
                    color: nextMouse.pressed ? "#44FFFFFF" : (nextMouse.containsMouse ? "#28FFFFFF" : "transparent")
                    scale: backend.tvMode ? 1 : (nextMouse.pressed ? 0.92 : 1.0)
                    Behavior on scale { NumberAnimation { duration: 80 } }
                    Image {
                        anchors.centerIn: parent
                        width: 18
                        height: 18
                        source: backend.themedIcon("qrc:/icons/ui/next.svg", "#FFFFFF")
                        sourceSize.width: 36
                        sourceSize.height: 36
                        smooth: true
                    }
                    MouseArea {
                        id: nextMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: { backend.playNext(); host.wakeOsd() }
                    }
                }

                Row {
                    Layout.leftMargin: 8
                    spacing: 4
                    Label {
                        text: backend.formatTime(scrubBar.displayPos)
                        color: "#FFFFFF"
                        font.family: "monospace"
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                    }
                    Label {
                        text: "/ " + backend.formatTime(player ? player.duration : 0)
                        color: "#99FFFFFF"
                        font.family: "monospace"
                        font.pixelSize: 12
                    }
                }

                Item { Layout.fillWidth: true }

                // Captions (CC) pill
                Rectangle {
                    visible: !!player && player.captionsAvailable
                    implicitWidth: ccLbl.implicitWidth + 18
                    Layout.preferredHeight: 30
                    radius: backend.tvMode ? 0 : 15
                    color: (player && player.subtitlesEnabled) ? theme.accent : (ccMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF")
                    border.width: 1
                    border.color: (player && player.subtitlesEnabled) ? theme.accent : "#33FFFFFF"
                    Label {
                        id: ccLbl
                        anchors.centerIn: parent
                        text: "CC"
                        color: (player && player.subtitlesEnabled) ? theme.accentForeground : "#FFFFFF"
                        font.pixelSize: 11
                        font.bold: true
                        font.family: "monospace"
                    }
                    MouseArea {
                        id: ccMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (player) {
                                player.toggleSubtitles()
                                host.showHud(player.subtitlesEnabled ? qsTr("Captions On") : qsTr("Captions Off"))
                                host.wakeOsd()
                            }
                        }
                    }
                }

                // Quality switcher pill (1080p / 720p / 480p)
                Rectangle {
                    visible: backend.currentQuality > 0
                    implicitWidth: qualLbl.implicitWidth + 18
                    Layout.preferredHeight: 30
                    radius: backend.tvMode ? 0 : 15
                    color: qualMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF"
                    border.width: 1
                    border.color: "#33FFFFFF"
                    Label {
                        id: qualLbl
                        anchors.centerIn: parent
                        text: backend.currentQuality + "p"
                        color: "#FFFFFF"
                        font.pixelSize: 11
                        font.bold: true
                        font.family: "monospace"
                    }
                    MouseArea {
                        id: qualMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: host.cycleQuality()
                    }
                }

                // Playback speed pill (cycles 0.5x .. 2x)
                Rectangle {
                    implicitWidth: speedLbl.implicitWidth + 18
                    Layout.preferredHeight: 30
                    radius: backend.tvMode ? 0 : 15
                    color: speedMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF"
                    border.width: 1
                    border.color: (player && Math.abs(player.speed - 1.0) > 0.05) ? theme.accent : "#33FFFFFF"
                    Label {
                        id: speedLbl
                        anchors.centerIn: parent
                        text: (player ? player.speed : 1.0) + "×"
                        color: "#FFFFFF"
                        font.pixelSize: 11
                        font.bold: true
                        font.family: "monospace"
                    }
                    MouseArea {
                        id: speedMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: host.stepSpeed(0)
                    }
                }

                // Mute icon button (vector SVG)
                Rectangle {
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 36
                    radius: backend.tvMode ? 0 : 18
                    color: muteMouse.pressed ? "#44FFFFFF" : (muteMouse.containsMouse ? "#28FFFFFF" : "transparent")
                    Image {
                        readonly property bool isMuted: host.muted || (player && player.volume <= 0)
                        anchors.centerIn: parent
                        width: 18
                        height: 18
                        source: backend.themedIcon(
                            isMuted ? "qrc:/icons/ui/vol-mute.svg" : "qrc:/icons/ui/vol-high.svg",
                            "#FFFFFF"
                        )
                        sourceSize.width: 36
                        sourceSize.height: 36
                        smooth: true
                    }
                    MouseArea {
                        id: muteMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: host.toggleMute()
                    }
                }

                // Sleek custom volume bar with hover thumb
                Item {
                    id: volBar
                    Layout.preferredWidth: 88
                    Layout.preferredHeight: 24
                    readonly property real volRatio: Math.max(0, Math.min(1, (player ? player.volume : 100) / 100.0))

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        height: volMouse.containsMouse || volMouse.pressed ? 6 : 4
                        radius: height / 2
                        color: "#4DFFFFFF"
                        Behavior on height { NumberAnimation { duration: 100 } }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: parent.width * volBar.volRatio
                            radius: parent.radius
                            color: theme.accent
                        }
                    }

                    Rectangle {
                        visible: volMouse.containsMouse || volMouse.pressed
                        width: 12
                        height: 12
                        radius: backend.tvMode ? 0 : 6
                        anchors.verticalCenter: parent.verticalCenter
                        x: Math.max(0, Math.min(parent.width - width, parent.width * volBar.volRatio - width / 2))
                        color: "#FFFFFF"
                        border.width: 1.5
                        border.color: theme.accent
                    }

                    MouseArea {
                        id: volMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        function applyVol(mx) {
                            const v = Math.round(Math.max(0, Math.min(1, mx / Math.max(1, width))) * 100)
                            host.muted = (v <= 0)
                            if (player) player.setVolume(v)
                            host.wakeOsd()
                        }
                        onPressed: (mouse) => applyVol(mouse.x)
                        onPositionChanged: (mouse) => { if (pressed) applyVol(mouse.x) }
                    }
                }

                // Fullscreen button (vector SVG)
                Rectangle {
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 36
                    radius: backend.tvMode ? 0 : 18
                    color: fsMouse.pressed ? "#44FFFFFF" : (fsMouse.containsMouse ? "#28FFFFFF" : "transparent")
                    Image {
                        anchors.centerIn: parent
                        width: 18
                        height: 18
                        source: backend.themedIcon(
                            host.visibility === Window.FullScreen ? "qrc:/icons/ui/windowed.svg" : "qrc:/icons/ui/fullscreen.svg",
                            "#FFFFFF"
                        )
                        sourceSize.width: 36
                        sourceSize.height: 36
                        smooth: true
                    }
                    MouseArea {
                        id: fsMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: { host.toggleFullscreen(); host.wakeOsd() }
                    }
                }
            }
        }
    }
}
