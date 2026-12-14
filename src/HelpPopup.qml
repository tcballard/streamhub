import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    required property bool rtl
    objectName: "help"
    anchors.centerIn: Overlay.overlay
    modal: true
    Overlay.modal: Rectangle { color: "#a3000000" }
    focus: true
    padding: 24
    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        radius: backend.tvMode ? 0 : theme.radius
        border.width: backend.tvMode ? 2 : 1
    }

    ColumnLayout {
        spacing: 8
        LayoutMirroring.enabled: rtl
        LayoutMirroring.childrenInherit: true

        Repeater {
            model: backend.tvMode ? [
                [qsTr("Swipe"), qsTr("Move between tiles")],
                [qsTr("Click"), qsTr("Choose or play")],
                ["↑", qsTr("Search from the category row")],
                ["←  /  →", qsTr("Seek 5 seconds during playback")],
                ["↓", qsTr("Playback controls")],
                [qsTr("Menu"), qsTr("Go back")],
                [qsTr("Home × 2"), qsTr("Switch apps")],
                [qsTr("Hold Home"), qsTr("Open Control Center")],
                [qsTr("Hold Menu"), qsTr("Switch pointer mode")]
            ] : [
                ["/", qsTr("Search YouTube")],
                ["← / → / ↑ / ↓", qsTr("Browse grid or seek 10 s")],
                ["Enter", qsTr("Play selected video")],
                ["Space", qsTr("Play or pause video")],
                ["M", qsTr("Mute or unmute audio")],
                ["F", qsTr("Toggle fullscreen")],
                ["C", qsTr("Open Control Center")],
                ["Ctrl+,", qsTr("Apps & accounts")],
                ["F8", qsTr("Show or hide playback statistics")],
                ["Esc", qsTr("Stop video or return home")],
                ["?", qsTr("Show or hide the shortcuts")],
                ["Q", qsTr("Quit")],
            ]
            delegate: RowLayout {
                required property var modelData
                spacing: 24
                Label {
                    font.pixelSize: backend.tvMode ? 19 : Qt.application.font.pixelSize
                    text: modelData[0]
                    font.bold: true
                    color: theme.accent
                    Layout.preferredWidth: backend.tvMode ? 144 : 110
                }
                Label {
                    font.pixelSize: backend.tvMode ? 19 : Qt.application.font.pixelSize
                    text: modelData[1]
                }
            }
        }

        Rectangle {
            visible: !backend.tvMode
            Layout.fillWidth: true
            Layout.topMargin: 8
            Layout.preferredHeight: 1
            color: theme.colors.selection
        }

        Label {
            Layout.topMargin: 4
            visible: !backend.tvMode
            text: backend.hwLabel + "  ·  " + (backend.siriRemoteConnected ? qsTr("Siri Remote") : qsTr("No Remote"))
            font.family: "monospace"
            font.pixelSize: 11
            opacity: 0.6
        }
    }
}
