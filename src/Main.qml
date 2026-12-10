import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import OmarchyStreaming 1.0

ApplicationWindow {
    id: win
    width: 1280
    height: 760
    minimumWidth: 760
    minimumHeight: 520
    visible: true
    title: "Omarchy Streaming"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool typing: searchField.activeFocus || backend.activeWebUrl.length > 0
    property int selectedIndex: -1
    property bool osdVisible: true
    property bool muted: false
    property real savedVolume: 100
    readonly property var categories: ["Trending", "Tech", "Music", "Gaming", "News", "Science"]
    readonly property var featuredVideo: (selectedIndex >= 0 && selectedIndex < backend.results.length)
                                         ? backend.results[selectedIndex]
                                         : (backend.results.length > 0 ? backend.results[0] : null)

    Connections {
        target: backend
        function onResultsChanged() {
            win.selectedIndex = backend.results.length > 0 ? 0 : -1
        }
        function onPlayingChanged() {
            if (backend.playing) {
                win.wakeOsd()
            }
        }
    }

    Timer {
        id: osdTimer
        interval: 3000
        repeat: false
        onTriggered: {
            if (backend.playing && playerLoader.item && !playerLoader.item.paused && !playerLoader.item.buffering) {
                win.osdVisible = false
            }
        }
    }

    function wakeOsd() {
        win.osdVisible = true
        osdTimer.restart()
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

    function toggleMute() {
        if (!playerLoader.item)
            return
        if (win.muted) {
            win.muted = false
            playerLoader.item.setVolume(win.savedVolume > 0 ? win.savedVolume : 100)
        } else {
            win.savedVolume = playerLoader.item.volume > 0 ? playerLoader.item.volume : 100
            win.muted = true
            playerLoader.item.setVolume(0)
        }
        win.wakeOsd()
    }

    function gridColumns() {
        return Math.max(2, Math.floor(resultsGrid.width / 290))
    }

    // ─── Keyboard & Siri Remote Shortcuts ──────────────────────────────────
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
        onActivated: {
            win.toggleFullscreen()
            if (backend.playing) win.wakeOsd()
        }
    }
    Shortcut {
        sequence: "M"
        enabled: !win.typing && backend.playing
        onActivated: win.toggleMute()
    }
    Shortcut {
        sequence: "Space"
        enabled: !win.typing && backend.playing
        onActivated: {
            if (playerLoader.item) playerLoader.item.togglePause()
            win.wakeOsd()
        }
    }
    Shortcut {
        sequence: "Left"
        enabled: !win.typing
        onActivated: {
            if (backend.playing) {
                if (playerLoader.item) playerLoader.item.seekRelative(-10)
                win.wakeOsd()
            } else if (backend.results.length > 0) {
                win.selectedIndex = Math.max(0, win.selectedIndex - 1)
                resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
            }
        }
    }
    Shortcut {
        sequence: "Right"
        enabled: !win.typing
        onActivated: {
            if (backend.playing) {
                if (playerLoader.item) playerLoader.item.seekRelative(10)
                win.wakeOsd()
            } else if (backend.results.length > 0) {
                win.selectedIndex = Math.min(backend.results.length - 1, win.selectedIndex + 1)
                resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
            }
        }
    }
    Shortcut {
        sequence: "Up"
        enabled: !win.typing && !backend.playing && backend.results.length > 0
        onActivated: {
            win.selectedIndex = Math.max(0, win.selectedIndex - win.gridColumns())
            resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
        }
    }
    Shortcut {
        sequence: "Down"
        enabled: !win.typing && !backend.playing && backend.results.length > 0
        onActivated: {
            win.selectedIndex = Math.min(backend.results.length - 1, win.selectedIndex + win.gridColumns())
            resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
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
            } else if (win.visibility === Window.FullScreen) {
                win.visibility = Window.Windowed
            } else if (backend.activeWebUrl.length > 0) {
                backend.closeWebService()
            } else if (searchField.activeFocus) {
                browseRoot.forceActiveFocus()
            } else {
                backend.clearResults()
            }
        }
    }

    // ─── Browse / TV Home View ─────────────────────────────────────────────
    RowLayout {
        id: browseRoot
        anchors.fill: parent
        spacing: 0
        visible: !backend.playing
        focus: !backend.playing

        // ── Left TV Navigation Rail (YouTube TV / Netflix TV style) ────────
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 72
            visible: !(backend.activeWebUrl.length > 0 && win.visibility === Window.FullScreen)
            color: theme.colors.lighter_background || theme.background

            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: 1
                color: theme.colors.selection
                opacity: 0.7
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 16
                anchors.bottomMargin: 16
                spacing: 8

                // Search nav button
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 46
                    Layout.preferredHeight: 44
                    radius: Math.min(12, theme.radius > 0 ? theme.radius : 10)
                    color: navSearchMouse.containsMouse || searchField.activeFocus ? theme.colors.selection : "transparent"
                    ToolTip.visible: navSearchMouse.containsMouse
                    ToolTip.text: qsTr("Search YouTube")

                    Label {
                        anchors.centerIn: parent
                        text: "⌕"
                        font.pixelSize: 22
                        color: searchField.activeFocus ? theme.accent : theme.foreground
                    }
                    MouseArea {
                        id: navSearchMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            backend.closeWebService()
                            searchField.forceActiveFocus()
                            searchField.selectAll()
                        }
                    }
                }

                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 1
                    color: theme.colors.selection
                }

                // All streaming services (YouTube, Netflix, Prime Video, Disney+, Max, BBC iPlayer)
                Repeater {
                    model: backend.services
                    delegate: Rectangle {
                        id: svcBtn
                        required property var modelData
                        readonly property bool active: backend.activeServiceId === modelData.id
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 48
                        Layout.preferredHeight: 46
                        radius: Math.min(12, theme.radius > 0 ? theme.radius : 10)
                        color: active || svcMouse.containsMouse ? theme.colors.selection : "transparent"
                        ToolTip.visible: svcMouse.containsMouse
                        ToolTip.text: modelData.name

                        Rectangle {
                            visible: svcBtn.active
                            anchors.left: parent.left
                            anchors.leftMargin: -12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 4
                            height: 24
                            radius: 2
                            color: svcBtn.modelData.color
                        }

                        Image {
                            anchors.centerIn: parent
                            width: 42
                            height: 24
                            source: svcBtn.modelData.icon
                            sourceSize.width: 128
                            sourceSize.height: 72
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            opacity: svcBtn.active || svcMouse.containsMouse ? 1.0 : 0.88
                        }

                        MouseArea {
                            id: svcMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            cursorShape: Qt.PointingHandCursor
                            onClicked: (mouse) => {
                                if (svcBtn.modelData.id === "youtube" && mouse.button === Qt.RightButton)
                                    backend.launchYouTubeWeb()
                                else
                                    backend.openService(svcBtn.modelData.id)
                            }
                        }
                    }
                }

                Item { Layout.fillHeight: true }

                // Remote status dot
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 10
                    Layout.preferredHeight: 10
                    radius: 5
                    color: backend.siriRemoteConnected ? (theme.colors.green || "#22C55E") : theme.colors.selection
                    ToolTip.visible: remoteDotMouse.containsMouse
                    ToolTip.text: backend.siriRemoteConnected ? qsTr("Siri Remote") : qsTr("No Remote")
                    MouseArea {
                        id: remoteDotMouse
                        anchors.fill: parent
                        hoverEnabled: true
                    }
                }

                // Shortcuts (?) button
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    radius: Math.min(10, theme.radius > 0 ? theme.radius : 8)
                    color: navHelpMouse.containsMouse ? theme.colors.selection : "transparent"
                    Label {
                        anchors.centerIn: parent
                        text: "?"
                        font.pixelSize: 16
                        font.bold: true
                        opacity: 0.75
                    }
                    MouseArea {
                        id: navHelpMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: help.open()
                    }
                }
            }
        }

        // ── Embedded Web Service Pane (Netflix, Prime, Disney+, Max, iPlayer) ──
        Loader {
            id: webServiceLoader
            Layout.fillWidth: true
            Layout.fillHeight: true
            active: backend.webEngineAvailable && backend.activeWebUrl.length > 0
            visible: active
            source: active ? "qrc:/WebServicePane.qml" : ""
            onLoaded: {
                if (item) {
                    item.serviceName = Qt.binding(() => backend.activeServiceName)
                    item.serviceUrl = Qt.binding(() => backend.activeWebUrl)
                    item.requestClose.connect(() => backend.closeWebService())
                    item.requestFullscreen.connect((on) => {
                        win.visibility = on ? Window.FullScreen : Window.Windowed
                    })
                }
            }
        }

        // ── Main Content Area (YouTube Home & Search Grid) ─────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 22
            spacing: 16
            visible: !webServiceLoader.active

            // ── Top Search & Status Header ─────────────────────────────────
            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                // Search bar (YouTube pill style)
                TextField {
                    id: searchField
                    objectName: "searchField"
                    Layout.fillWidth: true
                    Layout.maximumWidth: 560
                    placeholderText: qsTr("Search YouTube...")
                    font.pixelSize: 14
                    leftPadding: 16
                    rightPadding: 16
                    onAccepted: {
                        if (text.trim().length > 0) {
                            backend.searchYouTube(text)
                            browseRoot.forceActiveFocus()
                        }
                    }
                }

                Button {
                    id: searchButton
                    objectName: "searchButton"
                    text: backend.searching ? qsTr("Searching...") : qsTr("Search")
                    highlighted: true
                    enabled: !backend.searching && searchField.text.trim().length > 0
                    contentItem: Label {
                        text: searchButton.text
                        font: searchButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: {
                        backend.searchYouTube(searchField.text)
                        browseRoot.forceActiveFocus()
                    }
                }

                Item { Layout.fillWidth: true }

                Label {
                    id: statusLabel
                    objectName: "statusLabel"
                    text: backend.statusMessage
                    font.pixelSize: 12
                    opacity: 0.65
                    elide: Text.ElideRight
                    Layout.maximumWidth: 360
                }

                Rectangle {
                    radius: Math.min(8, theme.radius > 0 ? theme.radius : 6)
                    color: theme.colors.selection
                    implicitHeight: 28
                    implicitWidth: hwLabelText.implicitWidth + 18
                    Label {
                        id: hwLabelText
                        anchors.centerIn: parent
                        text: backend.hwLabel
                        font.pixelSize: 11
                        font.family: "monospace"
                        color: theme.accent
                    }
                }
            }

            // ── YouTube-style Category Chips ───────────────────────────────
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: win.categories
                    delegate: Rectangle {
                        required property string modelData
                        readonly property bool active: backend.activeCategory === modelData
                        implicitHeight: 32
                        implicitWidth: chipText.implicitWidth + 24
                        radius: 16
                        color: active
                               ? theme.accent
                               : (chipMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background))
                        border.width: active ? 0 : 1
                        border.color: theme.colors.selection

                        Label {
                            id: chipText
                            anchors.centerIn: parent
                            text: modelData
                            font.pixelSize: 13
                            font.weight: active ? Font.DemiBold : Font.Normal
                            color: active ? theme.accentForeground : theme.foreground
                        }

                        MouseArea {
                            id: chipMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: backend.loadCategory(modelData)
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                // Streaming services quick-launch bar with official icons
                RowLayout {
                    spacing: 8
                    Repeater {
                        model: backend.services
                        delegate: Rectangle {
                            id: bannerSvc
                            required property var modelData
                            visible: modelData.id !== "youtube"
                            implicitHeight: 32
                            implicitWidth: bannerSvcRow.implicitWidth + 16
                            radius: 16
                            color: bannerSvcMouse.containsMouse ? theme.colors.selection : (theme.colors.lighter_background || theme.background)
                            border.width: 1
                            border.color: bannerSvcMouse.containsMouse ? modelData.color : theme.colors.selection

                            RowLayout {
                                id: bannerSvcRow
                                anchors.centerIn: parent
                                spacing: 0
                                Image {
                                    Layout.preferredWidth: bannerSvc.modelData.id === "netflix" ? 20 : 54
                                    Layout.preferredHeight: 20
                                    source: bannerSvc.modelData.icon
                                    sourceSize.width: 140
                                    sourceSize.height: 52
                                    fillMode: Image.PreserveAspectFit
                                    smooth: true
                                }
                                Label {
                                    visible: bannerSvc.modelData.id === "netflix"
                                    text: " " + bannerSvc.modelData.name
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    color: theme.foreground
                                }
                            }
                            MouseArea {
                                id: bannerSvcMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: backend.openService(bannerSvc.modelData.id)
                            }
                        }
                    }
                }
            }

            // ── Cinematic Hero Spotlight Banner (Netflix / YouTube TV) ─────
            Rectangle {
                id: heroBanner
                Layout.fillWidth: true
                Layout.preferredHeight: 196
                radius: theme.radius > 0 ? Math.min(theme.radius + 4, 16) : 12
                clip: true
                color: theme.colors.lighter_background || theme.background
                border.width: 1
                border.color: theme.colors.selection

                // Background artwork from featured video
                Image {
                    anchors.fill: parent
                    source: win.featuredVideo && win.featuredVideo.thumbnail ? win.featuredVideo.thumbnail : ""
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    smooth: true
                    visible: status === Image.Ready
                }

                // Atmospheric left-to-right scrim for crisp readability
                Rectangle {
                    anchors.fill: parent
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: theme.light ? "#F2F4F8" : "#F50D0D12" }
                        GradientStop { position: 0.55; color: theme.light ? "#DDF2F4F8" : "#CC0D0D12" }
                        GradientStop { position: 1.0; color: theme.light ? "#44F2F4F8" : "#330D0D12" }
                    }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 24
                    spacing: 20

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.maximumWidth: 640
                        spacing: 8

                        RowLayout {
                            spacing: 8
                            Rectangle {
                                implicitHeight: 22
                                implicitWidth: heroBadge.implicitWidth + 14
                                radius: 4
                                color: "#FF0000"
                                Label {
                                    id: heroBadge
                                    anchors.centerIn: parent
                                    text: win.featuredVideo
                                          ? (backend.activeCategory.length > 0 ? backend.activeCategory.toUpperCase() : "YOUTUBE")
                                          : "OMARCHY TV"
                                    font.pixelSize: 10
                                    font.bold: true
                                    color: "#FFFFFF"
                                }
                            }
                            Label {
                                visible: win.featuredVideo !== null
                                text: {
                                    if (!win.featuredVideo) return ""
                                    const parts = []
                                    if (win.featuredVideo.channel) parts.push(win.featuredVideo.channel)
                                    if (win.featuredVideo.views) parts.push(win.featuredVideo.views)
                                    if (win.featuredVideo.duration) parts.push(win.featuredVideo.duration)
                                    return parts.join("  ·  ")
                                }
                                font.pixelSize: 12
                                opacity: 0.8
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }

                        Label {
                            text: win.featuredVideo
                                  ? win.featuredVideo.title
                                  : qsTr("Stream YouTube & Netflix on Omarchy")
                            font.pixelSize: 22
                            font.weight: Font.Bold
                            maximumLineCount: 2
                            wrapMode: Text.WordWrap
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        RowLayout {
                            spacing: 10
                            Layout.topMargin: 4

                            Button {
                                id: heroPlayBtn
                                text: win.featuredVideo ? qsTr("▶  Play Now") : qsTr("▶  Browse Trending")
                                highlighted: true
                                contentItem: Label {
                                    text: heroPlayBtn.text
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                    color: theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                                onClicked: {
                                    if (win.featuredVideo)
                                        backend.playVideo(win.featuredVideo.url, win.featuredVideo.title, win.featuredVideo.channel)
                                    else
                                        backend.loadCategory("Trending")
                                }
                            }

                            Button {
                                text: qsTr("Netflix")
                                flat: false
                                onClicked: backend.launchNetflix()
                            }
                        }
                    }

                    Item { Layout.fillWidth: true }
                }
            }

            // ── 16:9 Thumbnail Card Grid (YouTube / Netflix Grid) ──────────
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                GridView {
                    id: resultsGrid
                    objectName: "resultsList"
                    anchors.fill: parent
                    clip: true
                    model: backend.results
                    cellWidth: Math.floor(width / Math.max(2, Math.floor(width / 290)))
                    cellHeight: Math.round((cellWidth - 16) * 9 / 16) + 74

                    delegate: Item {
                        id: cardRoot
                        required property var modelData
                        required property int index
                        width: resultsGrid.cellWidth
                        height: resultsGrid.cellHeight

                        readonly property bool active: index === win.selectedIndex
                        readonly property bool hovered: cardMouse.containsMouse

                        Rectangle {
                            id: cardBg
                            anchors.fill: parent
                            anchors.margins: 8
                            radius: theme.radius > 0 ? Math.min(theme.radius + 2, 12) : 10
                            color: cardRoot.active || cardRoot.hovered
                                   ? (theme.colors.lighter_background || theme.colors.selection)
                                   : "transparent"
                            border.width: cardRoot.active ? 2 : (cardRoot.hovered ? 1 : 0)
                            border.color: cardRoot.active ? theme.accent : theme.colors.selection
                            scale: cardRoot.hovered ? 1.02 : 1.0

                            Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 6
                                spacing: 8

                                // 16:9 Thumbnail box
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.round(width * 9 / 16)
                                    radius: theme.radius > 0 ? Math.min(theme.radius, 10) : 8
                                    clip: true
                                    color: theme.colors.selection

                                    Image {
                                        id: thumbImg
                                        anchors.fill: parent
                                        source: cardRoot.modelData.thumbnail || ""
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        smooth: true
                                    }

                                    // Fallback play glyph if image hasn't loaded
                                    Label {
                                        anchors.centerIn: parent
                                        visible: thumbImg.status !== Image.Ready
                                        text: "▶"
                                        font.pixelSize: 24
                                        opacity: 0.35
                                    }

                                    // Hover play scrim
                                    Rectangle {
                                        anchors.fill: parent
                                        color: "#55000000"
                                        opacity: cardRoot.hovered || cardRoot.active ? 1 : 0
                                        Behavior on opacity { NumberAnimation { duration: 120 } }

                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: 44
                                            height: 44
                                            radius: 22
                                            color: "#CC000000"
                                            border.width: 1
                                            border.color: "#88FFFFFF"
                                            Label {
                                                anchors.centerIn: parent
                                                text: "▶"
                                                font.pixelSize: 16
                                                color: "#FFFFFF"
                                            }
                                        }
                                    }

                                    // YouTube duration badge (bottom-right)
                                    Rectangle {
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 7
                                        radius: 4
                                        implicitHeight: 20
                                        implicitWidth: durText.implicitWidth + 10
                                        color: cardRoot.modelData.duration === "LIVE" ? "#CCFF0000" : "#D9000000"

                                        Label {
                                            id: durText
                                            anchors.centerIn: parent
                                            text: cardRoot.modelData.duration || ""
                                            font.pixelSize: 11
                                            font.bold: true
                                            font.family: "monospace"
                                            color: "#FFFFFF"
                                        }
                                    }
                                }

                                // Card metadata row (channel avatar + 2-line title + channel/views)
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 2
                                    Layout.rightMargin: 2
                                    spacing: 10

                                    Rectangle {
                                        Layout.preferredWidth: 32
                                        Layout.preferredHeight: 32
                                        Layout.alignment: Qt.AlignTop
                                        radius: 16
                                        color: theme.colors.selection
                                        Label {
                                            anchors.centerIn: parent
                                            text: (cardRoot.modelData.channel && cardRoot.modelData.channel.length > 0)
                                                  ? cardRoot.modelData.channel.charAt(0).toUpperCase()
                                                  : "Y"
                                            font.pixelSize: 13
                                            font.bold: true
                                            color: theme.accent
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            text: cardRoot.modelData.title || ""
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                            maximumLineCount: 2
                                            wrapMode: Text.WordWrap
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }

                                        Label {
                                            text: {
                                                const ch = cardRoot.modelData.channel || ""
                                                const vw = cardRoot.modelData.views || ""
                                                return (ch && vw) ? (ch + " · " + vw) : (ch || vw)
                                            }
                                            font.pixelSize: 11
                                            opacity: 0.65
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }
                                    }
                                }
                            }

                            MouseArea {
                                id: cardMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onEntered: win.selectedIndex = cardRoot.index
                                onClicked: {
                                    win.selectedIndex = cardRoot.index
                                    backend.playVideo(cardRoot.modelData.url, cardRoot.modelData.title, cardRoot.modelData.channel)
                                }
                            }
                        }
                    }
                }

                // Empty / Loading State
                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 12
                    visible: backend.results.length === 0

                    BusyIndicator {
                        Layout.alignment: Qt.AlignHCenter
                        running: backend.searching
                        visible: backend.searching
                    }

                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: backend.searching
                              ? qsTr("Loading videos...")
                              : qsTr("Search YouTube above or pick a category to watch inside this window")
                        font.pixelSize: 14
                        opacity: 0.6
                    }
                }
            }
        }
    }

    // ─── Embedded In-Window Cinema Player (libmpv OpenGL FBO) ──────────────
    Rectangle {
        id: playerRoot
        anchors.fill: parent
        color: "#000000"
        visible: backend.playing

        Loader {
            id: playerLoader
            anchors.fill: parent
            active: backend.playing
            sourceComponent: Component {
                MpvItem {
                    id: mpv
                    anchors.fill: parent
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
                }
            }
        }

        // Video stage interaction: move to wake OSD, click to play/pause, double-click for fullscreen
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            onPositionChanged: win.wakeOsd()
            onClicked: {
                if (playerLoader.item) playerLoader.item.togglePause()
                win.wakeOsd()
            }
            onDoubleClicked: {
                win.toggleFullscreen()
                win.wakeOsd()
            }
        }

        // Center buffering / paused badge
        Rectangle {
            anchors.centerIn: parent
            visible: playerLoader.item ? (playerLoader.item.buffering || playerLoader.item.paused) : true
            radius: 16
            color: "#CC000000"
            implicitWidth: centerRow.implicitWidth + 32
            implicitHeight: 56

            RowLayout {
                id: centerRow
                anchors.centerIn: parent
                spacing: 12

                BusyIndicator {
                    running: playerLoader.item ? playerLoader.item.buffering : true
                    visible: playerLoader.item ? playerLoader.item.buffering : true
                    implicitWidth: 28
                    implicitHeight: 28
                }
                Label {
                    text: (playerLoader.item && playerLoader.item.buffering)
                          ? qsTr("Buffering video...")
                          : qsTr("Paused")
                    color: "#FFFFFF"
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
            }
        }

        // Top cinema gradient OSD
        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 88
            opacity: win.osdVisible || (playerLoader.item && (playerLoader.item.paused || playerLoader.item.buffering)) ? 1.0 : 0.0
            visible: opacity > 0.01
            Behavior on opacity { NumberAnimation { duration: 200 } }

            gradient: Gradient {
                GradientStop { position: 0.0; color: "#E6000000" }
                GradientStop { position: 1.0; color: "#00000000" }
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                anchors.topMargin: 12
                anchors.bottomMargin: 20
                spacing: 14

                Button {
                    text: qsTr("← Back")
                    flat: true
                    onClicked: {
                        if (playerLoader.item) playerLoader.item.stop()
                        backend.stopPlayback()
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
                        color: "#CCCCCC"
                        visible: text.length > 0
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }

                Button {
                    text: win.visibility === Window.FullScreen ? qsTr("Windowed") : qsTr("Fullscreen")
                    flat: true
                    onClicked: {
                        win.toggleFullscreen()
                        win.wakeOsd()
                    }
                }
            }
        }

        // Bottom cinema gradient OSD (YouTube / Netflix playback bar)
        Rectangle {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: 108
            opacity: win.osdVisible || (playerLoader.item && (playerLoader.item.paused || playerLoader.item.buffering)) ? 1.0 : 0.0
            visible: opacity > 0.01
            Behavior on opacity { NumberAnimation { duration: 200 } }

            gradient: Gradient {
                GradientStop { position: 0.0; color: "#00000000" }
                GradientStop { position: 1.0; color: "#EE000000" }
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: 22
                anchors.rightMargin: 22
                anchors.topMargin: 14
                anchors.bottomMargin: 14
                spacing: 6

                // Full-width scrub bar
                Slider {
                    Layout.fillWidth: true
                    from: 0
                    to: Math.max(1, playerLoader.item ? playerLoader.item.duration : 1)
                    value: pressed ? value : (playerLoader.item ? playerLoader.item.position : 0)
                    onMoved: {
                        if (playerLoader.item) playerLoader.item.seekAbsolute(value)
                        win.wakeOsd()
                    }
                }

                // Controls row
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Button {
                        text: (playerLoader.item && playerLoader.item.paused) ? qsTr("▶ Play") : qsTr("⏸ Pause")
                        flat: true
                        onClicked: {
                            if (playerLoader.item) playerLoader.item.togglePause()
                            win.wakeOsd()
                        }
                    }

                    Button {
                        text: "-10s"
                        flat: true
                        onClicked: {
                            if (playerLoader.item) playerLoader.item.seekRelative(-10)
                            win.wakeOsd()
                        }
                    }

                    Button {
                        text: "+10s"
                        flat: true
                        onClicked: {
                            if (playerLoader.item) playerLoader.item.seekRelative(10)
                            win.wakeOsd()
                        }
                    }

                    Label {
                        text: backend.formatTime(playerLoader.item ? playerLoader.item.position : 0)
                              + " / "
                              + backend.formatTime(playerLoader.item ? playerLoader.item.duration : 0)
                        color: "#FFFFFF"
                        font.family: "monospace"
                        font.pixelSize: 12
                    }

                    Item { Layout.fillWidth: true }

                    Button {
                        text: win.muted ? qsTr("Muted") : qsTr("Vol")
                        flat: true
                        onClicked: win.toggleMute()
                    }

                    Slider {
                        Layout.preferredWidth: 100
                        from: 0
                        to: 100
                        value: playerLoader.item ? playerLoader.item.volume : 100
                        onMoved: {
                            win.muted = (value <= 0)
                            if (playerLoader.item) playerLoader.item.setVolume(value)
                            win.wakeOsd()
                        }
                    }
                }
            }
        }
    }

    // ─── Keyboard Shortcuts Overlay ────────────────────────────────────────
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
                    ["/", qsTr("Search YouTube")],
                    ["← / → / ↑ / ↓", qsTr("Browse grid or seek 10 s")],
                    ["Enter", qsTr("Play selected video")],
                    ["Space", qsTr("Play or pause video")],
                    ["M", qsTr("Mute or unmute audio")],
                    ["F", qsTr("Toggle fullscreen")],
                    ["Esc", qsTr("Stop video or clear search")],
                    ["?", qsTr("Show or hide the shortcuts")],
                    ["Q", qsTr("Quit")],
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24
                    Label {
                        text: modelData[0]
                        font.bold: true
                        color: theme.accent
                        Layout.preferredWidth: 110
                    }
                    Label {
                        text: modelData[1]
                    }
                }
            }
        }
    }
}
