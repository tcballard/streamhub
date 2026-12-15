import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Each row has a name and an ordered list of actions. One cursor drives
// pointer and remote input, including rows which change while the menu is open.
Popup {
    id: menu
    required property string title
    required property var rows
    property string footer: ""
    property int initialRow: 0
    property int row: 0
    property int column: 0
    readonly property bool small: parent.width < 560
    readonly property int rowHeight: small ? 60 : 54
    readonly property var actions: rows[row] ? rows[row].actions : []
    anchors.centerIn: Overlay.overlay
    width: Math.min(parent.width - (small ? 20 : 48), 800)
    readonly property int chrome: 84 + (footer ? 36 : 0)
    height: chrome + rowHeight * Math.min(rows.length, Math.max(1, Math.floor((parent.height - 56 - chrome) / rowHeight)))
    modal: true
    closePolicy: Popup.CloseOnPressOutside
    focus: true
    padding: small ? 12 : 22
    enter: Transition {}
    exit: Transition {}
    Overlay.modal: Rectangle { color: "#a3000000" }
    background: Rectangle { color: theme.background; border.color: theme.colors.selection; border.width: 2 }

    function move(index) {
        row = Math.max(0, Math.min(rows.length - 1, index))
        column = 0
        reveal()
    }
    function reveal() {
        if (!visible || !list.count) return
        if (row >= rows.length) row = Math.max(0, rows.length - 1)
        column = Math.max(0, Math.min(column, actions.length - 1))
        list.positionViewAtIndex(row, ListView.Contain)
    }
    function activate() {
        const action = actions[column]
        if (action && action.run) action.run()
    }
    onRowsChanged: Qt.callLater(reveal)
    onOpened: {
        panel.forceActiveFocus()
        move(initialRow)
    }

    contentItem: ColumnLayout {
        id: panel
        spacing: 10
        Keys.onPressed: event => {
            event.accepted = true
            switch (event.key) {
            case Qt.Key_Up: menu.move(menu.row - 1); break
            case Qt.Key_Down: menu.move(menu.row + 1); break
            case Qt.Key_Left: menu.column = Math.max(0, menu.column - 1); break
            case Qt.Key_Right: menu.column = Math.max(0, Math.min(menu.actions.length - 1, menu.column + 1)); break
            case Qt.Key_Return: case Qt.Key_Enter: if (!event.isAutoRepeat) menu.activate(); break
            case Qt.Key_Back: case Qt.Key_Escape: if (!event.isAutoRepeat) menu.close(); break
            default: event.accepted = false
            }
        }
        Label {
            text: menu.title
            textFormat: Text.PlainText
            font.pixelSize: 24
            font.bold: true
            color: theme.foreground
        }
        ListView {
            id: list
            objectName: "menuList"
            // A new error footer can shrink the viewport after activation.
            onHeightChanged: if (menu.visible) Qt.callLater(menu.reveal)
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: menu.visible ? menu.rows : []
            currentIndex: -1
            delegate: Item {
                id: line
                required property int index
                required property var modelData
                readonly property bool current: index === menu.row
                width: ListView.view.width
                height: menu.rowHeight
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    border.color: line.current ? theme.accent : theme.colors.selection
                    border.width: line.current ? 3 : 1
                    color: line.current ? theme.colors.selection : theme.background
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 7
                        spacing: 8
                        Item {
                            visible: !!line.modelData.badge
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 28
                            Image {
                                anchors.fill: parent
                                visible: !!line.modelData.icon
                                source: visible ? backend.themedIcon(line.modelData.icon,
                                    line.modelData.installed ? theme.accent : theme.foreground, theme.background) : ""
                                sourceSize: Qt.size(96,56)
                                fillMode: Image.PreserveAspectFit
                            }
                            Label {
                                anchors.centerIn: parent
                                visible: !line.modelData.icon
                                text: line.modelData.badge || ""
                                textFormat: Text.PlainText
                                color: line.modelData.installed ? theme.accent : theme.foreground
                                font.pixelSize: 16
                                font.bold: true
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            text: line.modelData.label
                            textFormat: Text.PlainText
                            font.pixelSize: menu.small ? 15 : 18
                            wrapMode: Text.Wrap
                            maximumLineCount: menu.small ? 2 : 1
                            color: theme.foreground
                            elide: Text.ElideRight
                        }
                        Repeater {
                            model: line.modelData.actions
                            delegate: Rectangle {
                                required property var modelData
                                required property int index
                                readonly property bool chosen: line.current && menu.column === index && !!modelData.run
                                implicitWidth: Math.max(actionLabel.implicitWidth + 20, modelData.minWidth || 0)
                                implicitHeight: menu.small ? 44 : 34
                                color: chosen ? theme.accent : mouse.hovered && modelData.run ? theme.colors.selection : "transparent"
                                Label {
                                    id: actionLabel
                                    anchors.centerIn: parent
                                    text: parent.modelData.label
                                    textFormat: Text.PlainText
                                    font.pixelSize: 16
                                    color: parent.chosen ? theme.accentForeground : parent.modelData.active ? theme.accent : theme.foreground
                                    opacity: parent.modelData.run ? 1 : 0.6
                                }
                                HoverHandler { id: mouse }
                                TapHandler {
                                    onTapped: {
                                        menu.row = line.index
                                        menu.column = parent.index
                                        menu.activate()
                                    }
                                }
                            }
                        }
                        Item {
                            visible: !!line.modelData.trailing
                            Layout.preferredWidth: (line.modelData.trailing || 8) - 8
                        }
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: !!menu.footer
            text: menu.footer
            textFormat: Text.PlainText
            font.pixelSize: 16
            opacity: 0.8
            elide: Text.ElideRight
        }
    }
}
