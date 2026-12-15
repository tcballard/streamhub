import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: manager
    required property var host
    objectName: "servicesModal"
    anchors.centerIn: Overlay.overlay
    readonly property bool narrow: host.width < 600
    readonly property bool shortPanel: host.height < 370
    readonly property bool browsing: page === "apps"
    property string page: "apps"
    property string lastProvider: ""
    property string notice: ""
    property var detail: ({})
    property bool confirm: false
    property int column: 0
    width: narrow ? host.width : Math.min(host.width - 40, 664)
    height: Math.min(narrow || host.height < 600 ? host.height : host.height - 40,
                     browsing ? 684 : page === "login" ? 404 : 318)
    modal: true
    focus: true
    closePolicy: Popup.CloseOnPressOutside
    padding: shortPanel ? 6 : narrow ? 12 : 20
    enter: Transition {}
    exit: Transition {}
    Overlay.modal: Rectangle { color: "#a3000000" }
    background: Rectangle { color: theme.background; border.color: theme.colors.selection }

    function selectRow(index, action) {
        list.currentIndex = Math.min(list.count - 1, Math.max(0, index))
        const service = backend.allServices[list.currentIndex]
        column = action === 0 && service && service.custom && !service.enabled ? 1 : action
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
        list.forceActiveFocus()
    }
    function focusPage() {
        if (page === "add") nameField.forceActiveFocus()
        else if (page === "login") signIn.forceActiveFocus()
        else if (page === "detail") extraAction.forceActiveFocus()
        else list.forceActiveFocus()
    }
    function showPage(next) {
        page = next
        notice = ""
        confirm = false
        focusPage()
    }
    function back() {
        if (browsing) close()
        else {
            const previous = page
            nameField.clear()
            urlField.clear()
            Qt.inputMethod.hide()
            showPage("apps")
            if (previous === "add") newApp.forceActiveFocus()
            else if (previous === "login") login.forceActiveFocus()
            else selectRow(list.currentIndex, list.currentItem?.more ? 2 : 1)
        }
    }
    function activate(index, action) {
        const service = backend.allServices[index]
        if (!service) return
        const added = backend.providerApps.indexOf(service.id) !== -1
        if (action === 0) {
            if (service.custom && !service.enabled) { selectRow(index, 1); return }
            list.currentIndex = index
            close()
            backend.openService(service.id)
        } else if (action === 1) {
            backend.setProviderApp(service.id, !added)
            selectRow(index, 1)
        } else {
            list.currentIndex = index
            detail = service
            showPage("detail")
        }
    }
    function saveCustom() {
        if (!addApp.enabled) return
        if (!backend.addCustomService(nameField.text, urlField.text)) {
            notice = qsTr("Check the service address and try again.")
            urlField.forceActiveFocus()
            return
        }
        back()
        selectRow(list.count - 1, 0)
    }
    function guardField(event) {
        if (event.isAutoRepeat && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter))
            event.accepted = true
    }
    onAboutToShow: {
        page = "apps"
        backend.refreshProviderApps()
    }
    onOpened: selectRow(backend.allServices.findIndex(s => s.id === lastProvider), 1)
    onAboutToHide: {
        const service = backend.allServices[list.currentIndex]
        lastProvider = service ? service.id : ""
    }
    onClosed: {
        nameField.clear()
        urlField.clear()
        detail = ({})
        notice = ""
        confirm = false
    }

    component Action: AbstractButton {
        id: action
        property bool chosen: false
        property bool outlined: false
        readonly property bool marked: chosen || activeFocus
        implicitWidth: Math.max(44, label.implicitWidth + 22)
        implicitHeight: 44
        padding: 0
        focusPolicy: Qt.StrongFocus
        opacity: enabled ? 1 : 0.5
        Keys.onReturnPressed: event => { if (!event.isAutoRepeat) click() }
        Keys.onEnterPressed: event => { if (!event.isAutoRepeat) click() }
        Keys.onSpacePressed: event => { if (!event.isAutoRepeat) click() }
        background: Rectangle {
            color: action.marked ? theme.accent : action.hovered || action.down ? theme.colors.selection : "transparent"
            border.width: action.outlined || action.visualFocus ? 1 : 0
            border.color: action.visualFocus ? theme.foreground : theme.colors.selection
        }
        contentItem: Label {
            id: label
            objectName: "label-" + action.objectName
            text: action.text
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            font.pixelSize: 14
            font.weight: Font.DemiBold
            color: action.marked ? theme.accentForeground : theme.foreground
        }
    }

    contentItem: ColumnLayout {
        spacing: manager.shortPanel ? 4 : 10
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Escape || event.key === Qt.Key_Back) {
                event.accepted = true
                if (!event.isAutoRepeat) manager.back()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 4
            Action {
                id: backButton
                visible: !manager.browsing
                text: "←"
                Accessible.name: qsTr("Back")
                Keys.onRightPressed: closeButton.forceActiveFocus()
                Keys.onDownPressed: manager.focusPage()
                onClicked: manager.back()
            }
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: manager.browsing ? qsTr("Apps & accounts")
                    : manager.page === "login" ? qsTr("YouTube login")
                    : manager.page === "add" ? qsTr("Custom app") : manager.detail.name || ""
                textFormat: Text.PlainText
                font.pixelSize: manager.narrow ? 18 : 21
                font.bold: true
                elide: Text.ElideRight
            }
            Action {
                id: closeButton
                objectName: "closeManager"
                text: "×"
                Accessible.name: qsTr("Close")
                Keys.onLeftPressed: if (backButton.visible) backButton.forceActiveFocus()
                Keys.onDownPressed: manager.focusPage()
                onClicked: manager.close()
            }
        }
        ListView {
            id: list
            objectName: "providerList"
            visible: manager.browsing
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            model: manager.visible ? backend.allServices : []
            focus: true
            activeFocusOnTab: true
            boundsBehavior: Flickable.StopAtBounds
            keyNavigationEnabled: false
            highlightMoveDuration: 0
            ScrollBar.vertical: ScrollBar { }
            Keys.onPressed: event => {
                event.accepted = true
                switch (event.key) {
                case Qt.Key_Up:
                    if (currentIndex === 0) closeButton.forceActiveFocus()
                    else manager.selectRow(currentIndex - 1, Math.min(manager.column, 1))
                    break
                case Qt.Key_Down:
                    if (currentIndex === count - 1) (manager.column === 0 ? newApp : login).forceActiveFocus()
                    else manager.selectRow(currentIndex + 1, Math.min(manager.column, 1))
                    break
                case Qt.Key_Left: manager.column = Math.max(currentItem && currentItem.hiddenCustom ? 1 : 0, manager.column - 1); break
                case Qt.Key_Right: manager.column = Math.min(currentItem && currentItem.more ? 2 : 1, manager.column + 1); break
                case Qt.Key_Home: manager.selectRow(0, 1); break
                case Qt.Key_End: manager.selectRow(count - 1, 1); break
                case Qt.Key_Return: case Qt.Key_Enter: case Qt.Key_Space:
                    if (!event.isAutoRepeat) manager.activate(currentIndex, manager.column)
                    break
                default: event.accepted = false
                }
            }
            delegate: Item {
                id: row
                required property var modelData
                required property int index
                readonly property bool added: backend.providerApps.indexOf(modelData.id) !== -1
                readonly property bool more: modelData.custom || (modelData.id !== "youtube" && modelData.enabled && !added)
                readonly property bool hiddenCustom: modelData.custom && !modelData.enabled
                readonly property bool selected: list.activeFocus && ListView.isCurrentItem
                width: ListView.view.width
                height: 60
                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: 1
                    color: theme.colors.selection
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.rightMargin: 4
                    spacing: manager.narrow ? 2 : 10
                    AbstractButton {
                        id: openService
                        objectName: "open-" + row.modelData.id
                        focusPolicy: Qt.NoFocus
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredHeight: 52
                        readonly property bool focused: row.selected && manager.column === 0
                        enabled: !row.hiddenCustom
                        Accessible.name: row.hiddenCustom ? row.modelData.name : qsTr("Open") + " " + row.modelData.name
                        padding: 0
                        background: Rectangle {
                            color: openService.hovered || openService.down ? theme.colors.selection : "transparent"
                            border.width: openService.focused ? 2 : 0
                            border.color: theme.accent
                        }
                        contentItem: RowLayout {
                            spacing: manager.narrow ? 6 : 14
                            Item {
                                visible: manager.width >= 320
                                Layout.preferredWidth: manager.narrow ? 36 : 56
                                Layout.preferredHeight: 26
                                Image {
                                    anchors.fill: parent
                                    fillMode: Image.PreserveAspectFit
                                    sourceSize: Qt.size(112, 52)
                                    source: row.modelData.icon ? backend.themedIcon(row.modelData.icon,
                                        row.added ? theme.accent : theme.foreground, theme.background) : ""
                                }
                                Label {
                                    anchors.centerIn: parent
                                    visible: !row.modelData.icon
                                    text: row.modelData.badge || ""
                                    textFormat: Text.PlainText
                                    color: row.added ? theme.accent : theme.foreground
                                    font.pixelSize: 14
                                    font.bold: true
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: 1
                                Label {
                                    objectName: "title-" + row.modelData.id
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: row.modelData.name
                                    textFormat: Text.PlainText
                                    font.pixelSize: manager.width < 360 ? 14 : 15
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    visible: row.added || row.modelData.enabled
                                    text: row.added ? qsTr("App added") : qsTr("In StreamHub")
                                    color: row.added ? theme.accent : theme.foreground
                                    opacity: row.added ? 1 : 0.72
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                            }
                            Label {
                                visible: !manager.narrow && !row.hiddenCustom
                                text: qsTr("Open")
                                font.pixelSize: 14
                                opacity: openService.hovered || openService.focused ? 1 : 0.7
                                Layout.rightMargin: 12
                            }
                        }
                        onClicked: manager.activate(row.index, 0)
                    }
                    Action {
                        objectName: "toggle-" + row.modelData.id
                        Layout.preferredWidth: manager.narrow ? 88 : 110
                        focusPolicy: Qt.NoFocus
                        chosen: row.selected && manager.column === 1
                        outlined: true
                        text: row.added ? qsTr("Hide app") : qsTr("Add app")
                        Accessible.name: text + " " + row.modelData.name
                        onClicked: manager.activate(row.index, 1)
                    }
                    Action {
                        objectName: "options-" + row.modelData.id
                        Layout.preferredWidth: 44
                        opacity: row.more ? 1 : 0
                        enabled: row.more
                        focusPolicy: Qt.NoFocus
                        chosen: row.selected && manager.column === 2
                        text: "…"
                        Accessible.name: qsTr("More options") + " " + row.modelData.name
                        onClicked: manager.activate(row.index, 2)
                    }
                }
            }
        }
        ColumnLayout {
            visible: manager.page === "add"
            Layout.fillWidth: true
            spacing: manager.shortPanel ? 2 : 10
            TextField {
                id: nameField
                objectName: "customNameField"
                Layout.fillWidth: true
                Layout.preferredHeight: manager.shortPanel ? 42 : 52
                placeholderText: qsTr("Name (e.g. Plex)")
                Keys.onPressed: event => manager.guardField(event)
                Keys.onUpPressed: backButton.forceActiveFocus()
                Keys.onDownPressed: urlField.forceActiveFocus()
                onAccepted: urlField.forceActiveFocus()
            }
            TextField {
                id: urlField
                objectName: "customUrlField"
                Layout.fillWidth: true
                Layout.preferredHeight: manager.shortPanel ? 42 : 52
                placeholderText: qsTr("https://...")
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                Keys.onPressed: event => manager.guardField(event)
                Keys.onUpPressed: nameField.forceActiveFocus()
                Keys.onDownPressed: if (addApp.enabled) addApp.forceActiveFocus()
                onAccepted: manager.saveCustom()
            }
        }
        GridLayout {
            id: loginGrid
            visible: manager.page === "login"
            Layout.fillWidth: true
            columnSpacing: 6
            rowSpacing: manager.shortPanel ? 2 : 4
            columns: manager.shortPanel ? 2 : 1
            Action {
                id: signIn
                objectName: "loginSignIn"
                Layout.columnSpan: parent.columns
                Layout.fillWidth: true
                outlined: true
                Keys.onUpPressed: backButton.forceActiveFocus()
                Keys.onDownPressed: loginChoices.itemAt(0)?.forceActiveFocus()
                text: qsTr("Sign in")
                onClicked: { manager.close(); backend.openYouTubeWeb() }
            }
            Label {
                Layout.columnSpan: parent.columns
                Layout.topMargin: manager.shortPanel ? 0 : 10
                text: qsTr("Use browser session")
                font.pixelSize: 14
            }
            Repeater {
                id: loginChoices
                model: manager.page === "login" ? [{name: qsTr("Off"), spec: ""}, {name: "Chromium", spec: "chromium+gnomekeyring"},
                        {name: "Chrome", spec: "chrome+gnomekeyring"}, {name: "Firefox", spec: "firefox"}] : []
                delegate: Action {
                    required property var modelData
                    required property int index
                    objectName: "loginChoice" + index
                    Layout.fillWidth: true
                    Keys.onUpPressed: {
                        if (index < loginGrid.columns) signIn.forceActiveFocus()
                        else loginChoices.itemAt(index - loginGrid.columns)?.forceActiveFocus()
                    }
                    Keys.onDownPressed: loginChoices.itemAt(index + loginGrid.columns)?.forceActiveFocus()
                    Keys.onLeftPressed: if (index % loginGrid.columns) loginChoices.itemAt(index - 1).forceActiveFocus()
                    Keys.onRightPressed: if ((index + 1) % loginGrid.columns) loginChoices.itemAt(index + 1)?.forceActiveFocus()
                    text: (backend.cookieBrowser === modelData.spec ? "✓  " : "") + modelData.name
                    onClicked: {
                        backend.setCookieBrowser(modelData.spec)
                        backend.loadCategory(modelData.spec ? "Home" : "Trending")
                        manager.back()
                    }
                }
            }
        }
        ColumnLayout {
            visible: manager.page === "detail"
            Layout.fillWidth: true
            Label {
                text: manager.detail.custom ? qsTr("Forgetting removes the shortcut and the saved address.")
                     : qsTr("This service is only in StreamHub.")
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }
            Action {
                id: extraAction
                onActiveFocusChanged: if (!activeFocus) manager.confirm = false
                Keys.onUpPressed: backButton.forceActiveFocus()
                Layout.fillWidth: true
                outlined: true
                text: manager.detail.custom ? (manager.confirm ? qsTr("Confirm removal") : qsTr("Forget")) : qsTr("Hide in hub")
                onClicked: {
                    const index = list.currentIndex
                    if (manager.detail.custom) {
                        if (!manager.confirm) { manager.confirm = true; return }
                        backend.removeCustomService(manager.detail.id)
                    } else backend.setProviderApp(manager.detail.id, false)
                    if (!backend.providerError) {
                        manager.back()
                        manager.selectRow(index, 1)
                    }
                }
            }
        }
        Item { Layout.fillHeight: true; visible: !manager.browsing }
        Label {
            text: manager.page === "add" && addApp.tooLong
                ? qsTr("Shorten the name or address.") : backend.providerError || manager.notice
            visible: !!text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            font.pixelSize: 13
        }
        RowLayout {
            visible: manager.browsing
            Layout.fillWidth: true
            spacing: manager.narrow ? 4 : 12
            Action {
                id: newApp
                objectName: "newApp"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                outlined: true
                Keys.onUpPressed: manager.selectRow(list.currentIndex, 0)
                Keys.onRightPressed: login.forceActiveFocus()
                text: "+ " + qsTr("Custom app")
                onClicked: manager.showPage("add")
            }
            Action {
                id: login
                objectName: "youtubeLogin"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                outlined: true
                Keys.onUpPressed: manager.selectRow(list.currentIndex, 1)
                Keys.onLeftPressed: newApp.forceActiveFocus()
                text: qsTr("YouTube login")
                onClicked: manager.showPage("login")
            }
        }
        Action {
            id: addApp
            objectName: "addApp"
            Layout.fillWidth: true
            visible: manager.page === "add"
            text: qsTr("Add app")
            outlined: true
            Keys.onUpPressed: urlField.forceActiveFocus()
            // TextField.maximumLength would silently accept a pasted prefix.
            readonly property bool tooLong: nameField.text.length > 96 || urlField.text.length > 8190
            enabled: !tooLong && !!nameField.text.trim() && !!urlField.text.trim()
            onClicked: manager.saveCustom()
        }
    }
}
