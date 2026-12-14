import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Use the same player when a device rotates or a window crosses a breakpoint.
// Scrubbing previews the destination locally and sends one seek on release.
Item {
    id: controls
    objectName: "touchPlayback"
    required property var host
    required property var player
    readonly property bool ready: !!player && player.loaded && !backend.resolvingStream
    readonly property bool seekable: ready && player.seekable && player.duration > 0
    readonly property bool compact: height < 360
    readonly property int buttonSize: compact || width < 520 ? 44 : 52
    readonly property int margin: width < 520 ? 8 : 16
    readonly property real duration: ready ? Math.max(0, player.duration) : 0
    readonly property real current: visible && ready ? player.position : 0
    readonly property real fraction: scrub.pressed ? scrub.preview : duration ? Math.max(0, Math.min(1, current / duration)) : 0
    visible: !host.playbackFailed && !host.upNextVideo && (host.osdVisible || scrub.pressed || !ready || player.paused)
    z: 12

    component Control: Rectangle {
        id: control
        required property string description
        property string symbol: ""
        property string caption: ""
        property bool selected: false
        property int side: controls.buttonSize
        signal triggered()
        implicitHeight: side
        implicitWidth: Math.max(side, label.implicitWidth + 12)
        color: selected ? theme.accent : button.pressed ? "#66596170" : "transparent"
        opacity: enabled ? 1 : 0.4
        Accessible.role: Accessible.Button
        Accessible.name: description
        Accessible.onPressAction: if (enabled) triggered()
        Image {
            anchors.centerIn: parent
            visible: control.symbol !== ""
            width: Math.round(control.side * 0.53); height: width
            sourceSize.width: width * 2
            source: visible ? backend.themedIcon("qrc:/icons/ui/" + control.symbol + ".svg", "#ffffff") : ""
            fillMode: Image.PreserveAspectFit
        }
        Label {
            id: label
            anchors.centerIn: parent
            color: control.selected ? theme.accentForeground : "white"
            font.pixelSize: controls.width < 360 ? 13 : 15
            font.bold: true
            text: control.caption
        }
        MouseArea {
            id: button
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: control.triggered()
        }
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: controls.buttonSize + (controls.compact ? 0 : 8)
        color: "#da0b0b0d"
        MouseArea { anchors.fill: parent }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: controls.margin
            anchors.rightMargin: controls.margin
            spacing: 8
            Control {
                objectName: "touchBack"
                description: qsTr("Back")
                symbol: "back"
                onTriggered: controls.host.stopAndSave()
            }
            Label {
                Layout.fillWidth: true
                color: "white"
                font.pixelSize: controls.width < 520 ? 15 : 18
                font.weight: Font.DemiBold
                text: backend.currentTitle
                textFormat: Text.PlainText
                elide: Text.ElideRight
            }
            Control {
                objectName: "touchFullscreen"
                description: qsTr("Toggle fullscreen")
                symbol: controls.host.visibility === Window.FullScreen ? "windowed" : "fullscreen"
                onTriggered: { controls.host.toggleFullscreen(); controls.host.wakeOsd() }
            }
        }
    }

    Row {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: controls.compact ? -20 : 0
        spacing: Math.max(12, Math.min(44, controls.width / 12))
        visible: controls.ready && !controls.player.buffering
        Control {
            objectName: "touchRewind"
            enabled: controls.seekable
            symbol: "rewind10"
            description: qsTr("Seek") + " −10 s"
            side: controls.compact ? 44 : 56
            color: "#c6000000"
            onTriggered: controls.host.seekBy(-10)
        }
        Control {
            objectName: "touchPause"
            symbol: controls.player && controls.player.paused ? "play" : "pause"
            description: controls.player && controls.player.paused ? qsTr("Play") : qsTr("Pause")
            side: controls.compact ? 44 : 56
            color: "#c6000000"
            onTriggered: controls.host.confirmPlayback()
        }
        Control {
            objectName: "touchForward"
            enabled: controls.seekable
            symbol: "forward10"
            description: qsTr("Seek") + " +10 s"
            side: controls.compact ? 44 : 56
            color: "#c6000000"
            onTriggered: controls.host.seekBy(10)
        }
    }

    Rectangle {
        id: footer
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        visible: controls.ready
        height: controls.buttonSize + 44 + (controls.compact ? 0 : 8)
        color: "#df0b0b0d"
        MouseArea { anchors.fill: parent }
        RowLayout {
            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: controls.margin + 4; rightMargin: controls.margin + 4 }
            height: 44
            spacing: 12
            Label {
                font.pixelSize: 13
                color: "white"
                text: backend.formatTime(controls.duration ? controls.fraction * controls.duration : controls.current)
            }
            MouseArea {
                id: scrub
                objectName: "touchScrub"
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                enabled: controls.seekable
                preventStealing: true
                cursorShape: Qt.PointingHandCursor
                property real preview: 0
                function track(x) { preview = Math.max(0, Math.min(1, x / Math.max(1, width))) }
                onPressed: event => { track(event.x); controls.host.wakeOsd() }
                onPositionChanged: event => { if (pressed) track(event.x) }
                onReleased: event => {
                    track(event.x)
                    if (controls.seekable) controls.player.seekAbsolute(preview * controls.duration)
                    controls.host.wakeOsd()
                }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    height: scrub.pressed ? 6 : 4
                    color: "#70ffffff"
                    Rectangle {
                        width: parent.width * controls.fraction
                        height: parent.height
                        color: theme.accent
                    }
                    Rectangle {
                        visible: controls.seekable
                        anchors.verticalCenter: parent.verticalCenter
                        x: Math.round((parent.width - width) * controls.fraction)
                        width: scrub.pressed ? 16 : 12
                        height: width
                        color: theme.accent
                    }
                }
            }
            Label {
                font.pixelSize: 13
                color: "white"
                visible: controls.duration > 0
                text: backend.formatTime(controls.duration)
            }
        }
        RowLayout {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: controls.margin; rightMargin: controls.margin; bottomMargin: controls.compact ? 0 : 4 }
            height: controls.buttonSize
            spacing: controls.width < 440 ? 4 : 12
            Control {
                objectName: "touchMute"
                description: controls.host.muted ? qsTr("Unmute") : qsTr("Mute")
                symbol: controls.host.muted ? "vol-mute" : "vol-high"
                onTriggered: controls.host.toggleMute()
            }
            Item { Layout.fillWidth: true }
            Control {
                objectName: "touchCaptions"
                description: qsTr("Captions")
                caption: "CC"
                enabled: controls.ready && controls.player.captionsAvailable
                selected: enabled && controls.player.subtitlesEnabled
                onTriggered: { controls.player.toggleSubtitles(); controls.host.wakeOsd() }
            }
            Control {
                objectName: "touchRate"
                description: qsTr("Speed")
                caption: (controls.ready ? controls.player.speed : 1) + "×"
                onTriggered: controls.host.stepSpeed(0)
            }
            Control {
                objectName: "touchQuality"
                description: qsTr("Quality")
                caption: backend.currentQuality > 0 ? backend.currentQuality + "p" : qsTr("Auto")
                enabled: controls.ready && backend.availableQualities.length > 1
                onTriggered: controls.host.cycleQuality()
            }
        }
    }
}
