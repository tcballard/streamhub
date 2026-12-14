import QtQuick

Rectangle {
    id: panel
    required property var player
    color: "#df10151b"
    radius: backend.tvMode ? 0 : 8
    width: label.implicitWidth + 28
    height: label.implicitHeight + 20
    Text {
        id: label
        anchors.centerIn: parent
        font.family: "monospace"
        font.pixelSize: 15
        color: "#f2f6ff"
        text: "Sampling…"
    }
    Timer {
        interval: 1000
        running: panel.visible && !!panel.player
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            if (panel.player) label.text = panel.player.sampleStats()
        }
    }
}
