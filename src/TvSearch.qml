import QtQuick
import QtQuick.Controls

Popup {
    id: keyboard
    objectName: "tvSearch"
    anchors.centerIn: Overlay.overlay
    modal: true
    Overlay.modal: Rectangle { color: "#a3000000" }
    focus: true
    padding: 24
    width: Math.min(896, parent.width - 40)
    height: remoteEditing ? 88 : Math.min(472, parent.height - 24)
    property bool remoteEditing: false
    enter: Transition {}
    exit: Transition {}
    onClosed: remoteEditing = false
    property string placeholder: qsTr("Search YouTube...")
    property bool symbols: false
    property string query: ""
    property int selection: 0
    readonly property var cells: ("1234567890QWERTYUIOPASDFGHJKL⌫ZXCVBNM␣×↵" + (symbols ? ".:/-_?=&%#" : "")).split("")
    signal submit(string text)
    background: Rectangle {
        color: theme.background
        radius: 0
        border.color: theme.accent
        border.width: 2
    }
    onOpened: {
        selection = 10
        input.forceActiveFocus()
    }
    function tint(alpha) {
        const c = theme.foreground
        return Qt.rgba(c.r, c.g, c.b, alpha)
    }
    function appendText(text) {
        if (text && !/[\x00-\x1f\x7f-\x9f\u2028\u2029]/.test(text) && query.length + text.length <= 192)
            query += text
    }
    function choose(i) {
        if (i < 0 || i >= cells.length) return
        selection = i
        if (i === 39) {
            if (query.trim().length > 0) {
                keyboard.submit(query.trim())
                keyboard.close()
            }
        } else if (i === 38) query = ""
        else if (i === 29) query = backend.deleteLastCharacter(query)
        else appendText(i === 37 ? " " : cells[i].toLowerCase())
    }
    contentItem: Item {
        id: input
        focus: true
        Keys.onPressed: event => {
            event.accepted = true
            if (event.key === Qt.Key_Left || event.key === Qt.Key_Right ||
                event.key === Qt.Key_Up || event.key === Qt.Key_Down) keyboard.remoteEditing = false
            switch (event.key) {
            case Qt.Key_Back: case Qt.Key_Escape: keyboard.close(); break
            case Qt.Key_Up: keyboard.selection = (keyboard.selection + keyboard.cells.length - 10) % keyboard.cells.length; break
            case Qt.Key_Down: keyboard.selection = (keyboard.selection + 10) % keyboard.cells.length; break
            case Qt.Key_Left: keyboard.selection += keyboard.selection % 10 === 0 ? 9 : -1; break
            case Qt.Key_Right: keyboard.selection += keyboard.selection % 10 === 9 ? -9 : 1; break
            case Qt.Key_Return: case Qt.Key_Enter: if (!event.isAutoRepeat) keyboard.choose(keyboard.remoteEditing ? 39 : keyboard.selection); break
            case Qt.Key_Backspace: keyboard.query = backend.deleteLastCharacter(keyboard.query); break
            default:
                if (event.text.length > 0) {
                    keyboard.appendText(event.text)
                    keyboard.selection = 39
                } else event.accepted = false
            }
        }
        Text {
            anchors { top: parent.top; left: parent.left; right: parent.right; rightMargin: 134 }
            text: keyboard.query || keyboard.placeholder
            textFormat: Text.PlainText
            elide: Text.ElideLeft
            font.family: "monospace"
            font.pixelSize: 28
            opacity: keyboard.query ? 1 : 0.68
            color: theme.foreground
        }
        Text {
            anchors { top: parent.top; right: parent.right; topMargin: 6 }
            text: keyboard.selection === 29 ? qsTr("Delete") : keyboard.selection === 38 ? qsTr("Clear")
                  : keyboard.selection === 37 ? qsTr("Space") : (keyboard.objectName === "tvSearch" ? qsTr("Search") : qsTr("Add")) + "  ↵"
            font.family: "monospace"
            font.pixelSize: 19
            color: theme.accent
        }
        Grid {
            id: grid
            visible: !keyboard.remoteEditing
            anchors { fill: parent; topMargin: 58 }
            columns: 10
            spacing: 10
            Repeater {
                model: keyboard.visible && !keyboard.remoteEditing ? keyboard.cells : []
                delegate: Rectangle {
                    required property int index
                    required property string modelData
                    readonly property bool current: keyboard.selection === index
                    width: (grid.width - 9 * grid.spacing) / 10
                    height: (grid.height + grid.spacing) / (keyboard.cells.length / 10) - grid.spacing
                    radius: 0
                    HoverHandler { id: pointer }
                    color: current ? theme.accent : pointer.hovered ? theme.colors.selection : keyboard.tint(0.055)
                    border.color: current || (index === 39 && keyboard.query.trim()) ? theme.accent : keyboard.tint(0.24)
                    border.width: 2
                    Text {
                        anchors.centerIn: parent
                        text: parent.modelData
                        color: parent.current ? theme.accentForeground : theme.foreground
                        font.family: "monospace"
                        font.pixelSize: Math.min(28, parent.height * 0.6)
                        font.bold: true
                    }
                    TapHandler { onTapped: keyboard.choose(parent.index) }
                }
            }
        }
    }
}
