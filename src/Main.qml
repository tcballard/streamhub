import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import OmarchyStreaming 1.0

ApplicationWindow {
    id: win
    width: 1280
    height: 760
    minimumWidth: 360
    minimumHeight: 420
    visible: true
    visibility: backend.tvMode ? Window.FullScreen : Window.AutomaticVisibility
    title: "StreamHub"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool compact: win.width < 640 || backend.formFactor === "phone"
    readonly property bool typing: searchField.activeFocus || backend.activeWebUrl.length > 0 || servicesModal.opened || controlCenter.opened
    property string focusZone: "grid"
    property int railIndex: 0
    property int catIndex: 0
    property int historyIndex: 0
    property int selectedIndex: -1
    property bool cursorHidden: false
    property bool osdVisible: true
    property bool webFullscreen: false
    property double lastSponsorSkipEnd: -1
    property bool muted: false
    property real savedVolume: 100
    property bool resumeApplied: false
    property var upNextVideo: null
    property int upNextCountdown: 0
    property string hudText: ""
    property string playerErrorText: ""
    readonly property var speeds: [0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0]
    readonly property var categories: backend.cookieBrowser.length > 0
                                      ? ["Home", "Subscriptions", "Watch Later", "Trending", "Tech", "Music", "Gaming"]
                                      : ["Trending", "Tech", "Music", "Gaming", "News", "Science"]
    readonly property var featuredVideo: (selectedIndex >= 0 && selectedIndex < backend.results.length)
                                         ? backend.results[selectedIndex]
                                         : (backend.results.length > 0 ? backend.results[0] : null)

    Connections {
        target: backend
        function onResultsChanged() {
            win.selectedIndex = backend.results.length > 0 ? 0 : -1
            resultsGrid.positionViewAtBeginning()
        }
        function onPlayingChanged() {
            if (backend.playing) {
                win.resumeApplied = false
                win.playerErrorText = ""
                win.upNextVideo = null
                win.upNextCountdown = 0
                upNextTimer.stop()
                win.wakeOsd()
            } else {
                win.playerErrorText = ""
                win.upNextVideo = null
                win.upNextCountdown = 0
                upNextTimer.stop()
                backend.notifyPlaybackState(false, false, 0)
            }
        }
        function onMprisPlayPause() {
            if (playerLoader.item) playerLoader.item.togglePause()
            win.wakeOsd()
        }
        function onMprisStop() {
            win.stopAndSave()
        }
        function onMprisSeek(delta) {
            if (playerLoader.item) playerLoader.item.seekRelative(delta)
            win.wakeOsd()
        }
    }

    Timer {
        id: upNextTimer
        interval: 1000
        repeat: true
        onTriggered: {
            if (win.upNextCountdown > 1) {
                win.upNextCountdown -= 1
            } else {
                stop()
                win.upNextVideo = null
                win.upNextCountdown = 0
                backend.playNext()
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

    Timer {
        id: progressSaveTimer
        interval: 5000
        repeat: true
        running: backend.playing
        onTriggered: {
            if (playerLoader.item && playerLoader.item.duration > 1) {
                backend.recordProgress(playerLoader.item.position, playerLoader.item.duration)
            }
        }
    }

    Timer {
        id: preResolveTimer
        interval: 400
        repeat: false
        onTriggered: {
            if (!backend.playing && win.featuredVideo && win.featuredVideo.url) {
                backend.preResolveVideo(win.featuredVideo.url)
            }
        }
    }

    onSelectedIndexChanged: {
        if (!backend.playing && selectedIndex >= 0)
            preResolveTimer.restart()
    }

    function cycleQuality() {
        const list = backend.availableQualities
        if (!list || list.length <= 1)
            return
        let idx = list.indexOf(backend.currentQuality)
        const nextH = list[(idx + 1) % list.length]
        const pos = playerLoader.item ? playerLoader.item.position : 0
        backend.setPreferredQuality(nextH, pos)
        win.showHud(nextH + "p")
        win.wakeOsd()
    }

    Timer {
        id: cursorTimer
        interval: 3000
        repeat: false
        onTriggered: win.cursorHidden = true
    }

    function wakeCursor() {
        win.cursorHidden = false
        cursorTimer.restart()
    }

    function dpadUsed() {
        win.cursorHidden = true
        cursorTimer.stop()
    }

    function openControlCenter() {
        backend.refreshControlCenter()
        controlCenter.open()
    }

    function activateFocused() {
        win.dpadUsed()
        if (win.focusZone === "rail") {
            if (win.railIndex >= 0 && win.railIndex < backend.services.length)
                backend.openService(backend.services[win.railIndex].id)
        } else if (win.focusZone === "categories") {
            if (win.catIndex >= 0 && win.catIndex < win.categories.length) {
                backend.loadCategory(win.categories[win.catIndex])
                win.focusZone = "grid"
            }
        } else if (win.focusZone === "hero") {
            if (win.featuredVideo)
                backend.playVideo(win.featuredVideo.url, win.featuredVideo.title,
                                  win.featuredVideo.channel, win.featuredVideo.thumbnail)
            else
                backend.loadCategory("Trending")
        } else if (win.focusZone === "history") {
            if (win.historyIndex >= 0 && win.historyIndex < backend.history.length) {
                const h = backend.history[win.historyIndex]
                backend.playVideo(h.url, h.title, h.channel || "", h.thumbnail || "", h.position || 0)
            }
        } else {
            win.playSelected()
        }
    }

    Timer {
        id: hudTimer
        interval: 900
        repeat: false
        onTriggered: win.hudText = ""
    }

    function showHud(msg) {
        win.hudText = msg
        hudTimer.restart()
    }

    function seekBy(seconds) {
        if (!playerLoader.item)
            return
        playerLoader.item.seekRelative(seconds)
        win.showHud((seconds > 0 ? "+" : "") + seconds + "s")
        win.wakeOsd()
    }

    function adjustVolume(delta) {
        if (!playerLoader.item)
            return
        const next = Math.max(0, Math.min(100, playerLoader.item.volume + delta))
        win.muted = (next <= 0)
        playerLoader.item.setVolume(next)
        win.showHud(next <= 0 ? qsTr("Muted") : (next + "%"))
        win.wakeOsd()
    }

    function stepSpeed(delta) {
        if (!playerLoader.item)
            return
        let idx = 2
        for (let i = 0; i < win.speeds.length; ++i) {
            if (Math.abs(win.speeds[i] - playerLoader.item.speed) < 0.05) {
                idx = i
                break
            }
        }
        const nextIdx = delta === 0 ? (idx + 1) % win.speeds.length : Math.max(0, Math.min(win.speeds.length - 1, idx + delta))
        const rate = win.speeds[nextIdx]
        playerLoader.item.setSpeed(rate)
        win.showHud(rate + "×")
        win.wakeOsd()
    }

    function wakeOsd() {
        win.osdVisible = true
        osdTimer.restart()
    }

    function playSelected() {
        if (win.selectedIndex >= 0 && win.selectedIndex < backend.results.length) {
            const item = backend.results[win.selectedIndex]
            backend.playVideo(item.url, item.title, item.channel, item.thumbnail)
        }
    }

    function stopAndSave() {
        if (playerLoader.item) {
            if (playerLoader.item.duration > 1)
                backend.recordProgress(playerLoader.item.position, playerLoader.item.duration)
            playerLoader.item.stop()
        }
        backend.stopPlayback()
    }

    function toggleFullscreen() {
        win.visibility = (win.visibility === Window.FullScreen) ? Window.Windowed : Window.FullScreen
    }

    function toggleMute() {
        if (!playerLoader.item)
            return
        if (win.muted) {
            win.muted = false
            const v = win.savedVolume > 0 ? win.savedVolume : 100
            playerLoader.item.setVolume(v)
            win.showHud(v + "%")
        } else {
            win.savedVolume = playerLoader.item.volume > 0 ? playerLoader.item.volume : 100
            win.muted = true
            playerLoader.item.setVolume(0)
            win.showHud(qsTr("Muted"))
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
        sequence: "K"
        enabled: !win.typing && backend.playing
        onActivated: {
            if (playerLoader.item) playerLoader.item.togglePause()
            win.wakeOsd()
        }
    }
    Shortcut {
        sequence: "J"
        enabled: !win.typing && backend.playing
        onActivated: win.seekBy(-10)
    }
    Shortcut {
        sequence: "L"
        enabled: !win.typing && backend.playing
        onActivated: win.seekBy(10)
    }
    Shortcut {
        sequence: "["
        enabled: !win.typing && backend.playing
        onActivated: win.stepSpeed(-1)
    }
    Shortcut {
        sequence: "]"
        enabled: !win.typing && backend.playing
        onActivated: win.stepSpeed(1)
    }
    Shortcut {
        sequence: "S"
        enabled: !win.typing && backend.playing
        onActivated: {
            if (playerLoader.item) {
                playerLoader.item.toggleSubtitles()
                win.showHud(playerLoader.item.subtitlesEnabled ? qsTr("Captions On") : qsTr("Captions Off"))
                win.wakeOsd()
            }
        }
    }
    Shortcut {
        sequence: "C"
        enabled: !win.typing
        onActivated: controlCenter.opened ? controlCenter.close() : win.openControlCenter()
    }
    Shortcut {
        sequence: "Left"
        enabled: !win.typing
        onActivated: {
            win.dpadUsed()
            if (backend.playing) {
                win.seekBy(-5)
                return
            }
            if (win.focusZone === "grid") {
                const cols = win.gridColumns()
                if (win.selectedIndex <= 0 || (win.selectedIndex % cols) === 0) {
                    win.focusZone = "rail"
                } else {
                    win.selectedIndex -= 1
                    resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
                }
            } else if (win.focusZone === "history") {
                if (win.historyIndex <= 0)
                    win.focusZone = "rail"
                else
                    win.historyIndex -= 1
            } else if (win.focusZone === "categories") {
                if (win.catIndex <= 0)
                    win.focusZone = "rail"
                else
                    win.catIndex -= 1
            } else if (win.focusZone === "hero") {
                win.focusZone = "rail"
            }
        }
    }
    Shortcut {
        sequence: "Right"
        enabled: !win.typing
        onActivated: {
            win.dpadUsed()
            if (backend.playing) {
                win.seekBy(5)
                return
            }
            if (win.focusZone === "rail") {
                win.focusZone = backend.results.length > 0 ? "grid" : "hero"
                if (win.focusZone === "grid" && win.selectedIndex < 0)
                    win.selectedIndex = 0
            } else if (win.focusZone === "categories") {
                win.catIndex = Math.min(win.categories.length - 1, win.catIndex + 1)
            } else if (win.focusZone === "history") {
                win.historyIndex = Math.min(backend.history.length - 1, win.historyIndex + 1)
            } else if (win.focusZone === "grid" && backend.results.length > 0) {
                win.selectedIndex = Math.min(backend.results.length - 1, win.selectedIndex + 1)
                resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
            }
        }
    }
    Shortcut {
        sequence: "Up"
        enabled: !win.typing
        onActivated: {
            win.dpadUsed()
            if (backend.playing) {
                win.adjustVolume(5)
                return
            }
            if (win.focusZone === "rail") {
                win.railIndex = Math.max(0, win.railIndex - 1)
            } else if (win.focusZone === "grid") {
                const cols = win.gridColumns()
                if (win.selectedIndex < cols) {
                    win.focusZone = backend.history.length > 0 ? "history" : "hero"
                } else {
                    win.selectedIndex -= cols
                    resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
                }
            } else if (win.focusZone === "history") {
                win.focusZone = "hero"
            } else if (win.focusZone === "hero") {
                win.focusZone = "categories"
            }
        }
    }
    Shortcut {
        sequence: "Down"
        enabled: !win.typing
        onActivated: {
            win.dpadUsed()
            if (backend.playing) {
                win.adjustVolume(-5)
                return
            }
            if (win.focusZone === "rail") {
                win.railIndex = Math.min(backend.services.length - 1, win.railIndex + 1)
            } else if (win.focusZone === "categories") {
                win.focusZone = "hero"
            } else if (win.focusZone === "hero") {
                if (backend.history.length > 0) {
                    win.focusZone = "history"
                } else if (backend.results.length > 0) {
                    win.focusZone = "grid"
                    if (win.selectedIndex < 0) win.selectedIndex = 0
                }
            } else if (win.focusZone === "history") {
                if (backend.results.length > 0) {
                    win.focusZone = "grid"
                    if (win.selectedIndex < 0) win.selectedIndex = 0
                }
            } else if (win.focusZone === "grid" && backend.results.length > 0) {
                win.selectedIndex = Math.min(backend.results.length - 1, win.selectedIndex + win.gridColumns())
                resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
            }
        }
    }
    Shortcut {
        sequence: "Return"
        enabled: !win.typing && !backend.playing
        onActivated: win.activateFocused()
    }
    Shortcut {
        sequence: "Escape"
        enabled: true
        onActivated: {
            if (controlCenter.opened) {
                controlCenter.close()
            } else if (help.opened) {
                help.close()
            } else if (servicesModal.opened) {
                servicesModal.close()
            } else if (backend.playing) {
                win.stopAndSave()
            } else if (backend.activeWebUrl.length > 0) {
                backend.closeWebService()
            } else if (searchField.activeFocus) {
                browseRoot.forceActiveFocus()
            } else if (win.focusZone !== "rail") {
                win.focusZone = "rail"
            } else if (win.visibility === Window.FullScreen && !backend.tvMode) {
                win.visibility = Window.Windowed
            }
        }
    }

    // ─── Main App Stage (Sidebar + Content / Full-Bleed Web Service) ───────
    Item {
        id: browseRoot
        anchors.fill: parent
        visible: !backend.playing
        focus: !backend.playing

        // ── Content Stage (tracks sidebar width on wide, bottom bar on compact) ──
        Item {
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            anchors.left: parent.left
            anchors.leftMargin: (!win.compact && navRail.visible) ? navRail.width : 0
            anchors.bottomMargin: (win.compact && navRail.visible) ? 56 : 0

            // ── Full-Bleed Embedded Web Service (Zero Browser Chrome) ──────
            Loader {
                id: webServiceLoader
                anchors.fill: parent
                active: backend.webEngineAvailable && backend.activeWebUrl.length > 0
                visible: active
                source: active ? "qrc:/WebServicePane.qml" : ""
                onLoaded: {
                    if (item) {
                        item.serviceName = Qt.binding(() => backend.activeServiceName)
                        item.serviceUrl = Qt.binding(() => backend.activeWebUrl)
                        item.requestClose.connect(() => {
                            win.webFullscreen = false
                            backend.closeWebService()
                        })
                        item.requestFullscreen.connect((on) => {
                            win.webFullscreen = on
                        })
                    }
                }
            }

            // ── Native YouTube TV Home & Search Stage ──────────────────────
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                visible: !webServiceLoader.active

                // Sleek YouTube-style 2px top loading hairline (zero layout shift)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 2
                    color: "transparent"
                    clip: true

                    Rectangle {
                        id: loadingBar
                        visible: backend.searching
                        height: 2
                        width: Math.max(120, parent.width * 0.28)
                        color: theme.accent
                        NumberAnimation on x {
                            running: backend.searching
                            loops: Animation.Infinite
                            from: -loadingBar.width
                            to: loadingBar.parent.width
                            duration: 1100
                            easing.type: Easing.InOutQuad
                        }
                    }
                }

                // ── Full-Bleed Borderless Hero Spotlight ───────────────────
                Item {
                    id: heroBanner
                    Layout.fillWidth: true
                    Layout.preferredHeight: 268
                    clip: true

                    // Background artwork
                    Image {
                        anchors.fill: parent
                        source: win.featuredVideo ? (win.featuredVideo.heroThumbnail || win.featuredVideo.thumbnail || "") : ""
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        smooth: true
                        visible: status === Image.Ready
                    }

                    // Subtle fallback ambient cinema gradient when no thumbnail yet
                    Rectangle {
                        anchors.fill: parent
                        visible: !(win.featuredVideo && win.featuredVideo.thumbnail)
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0.0; color: theme.background }
                            GradientStop { position: 1.0; color: theme.colors.lighter_background || theme.colors.selection }
                        }
                    }

                    // Left-to-right readability scrim
                    Rectangle {
                        anchors.fill: parent
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0.0; color: theme.light ? "#F5F4F6FA" : "#FA0B0B10" }
                            GradientStop { position: 0.50; color: theme.light ? "#CCF4F6FA" : "#C40B0B10" }
                            GradientStop { position: 1.0; color: theme.light ? "#22F4F6FA" : "#180B0B10" }
                        }
                    }

                    // Bottom melt-into-background fade (borderless Apple TV / Netflix look)
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 96
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: "transparent" }
                            GradientStop { position: 1.0; color: theme.background }
                        }
                    }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 28
                        anchors.rightMargin: 28
                        anchors.topMargin: 18
                        anchors.bottomMargin: 20
                        spacing: 14

                        // Floating Search & Category Bar
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            TextField {
                                id: searchField
                                objectName: "searchField"
                                Layout.preferredWidth: 320
                                Layout.maximumWidth: 420
                                placeholderText: qsTr("Search YouTube...")
                                font.pixelSize: 13
                                leftPadding: 14
                                rightPadding: 14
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
                                Layout.preferredWidth: 92
                                text: qsTr("Search")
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

                            Item { Layout.preferredWidth: 8 }

                            // Clean category chips
                            Repeater {
                                model: win.categories
                                delegate: Rectangle {
                                    required property string modelData
                                    required property int index
                                    readonly property bool active: backend.activeCategory === modelData
                                    readonly property bool focused: win.focusZone === "categories" && win.catIndex === index
                                    implicitHeight: 30
                                    implicitWidth: chipText.implicitWidth + 22
                                    radius: 15
                                    color: active
                                           ? theme.accent
                                           : (chipMouse.containsMouse || focused ? theme.colors.selection : (theme.light ? "#CCFFFFFF" : "#88181822"))
                                    border.width: focused ? 2 : (active ? 0 : 1)
                                    border.color: focused ? theme.accent : theme.colors.selection
                                    scale: focused ? 1.06 : 1.0
                                    Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }

                                    Label {
                                        id: chipText
                                        anchors.centerIn: parent
                                        text: modelData
                                        font.pixelSize: 12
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

                            Label {
                                id: statusLabel
                                objectName: "statusLabel"
                                text: backend.statusMessage
                                visible: backend.searching
                                font.pixelSize: 12
                                opacity: 0.7
                            }
                        }

                        Item { Layout.fillHeight: true }

                        // Hero Video Metadata & Primary Play CTA
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.maximumWidth: 660
                            spacing: 8

                            RowLayout {
                                spacing: 10
                                Image {
                                    Layout.preferredWidth: 24
                                    Layout.preferredHeight: 17
                                    source: backend.themedIcon("qrc:/icons/youtube.svg", theme.accent, theme.background)
                                    sourceSize.width: 48
                                    sourceSize.height: 34
                                    fillMode: Image.PreserveAspectFit
                                    smooth: true
                                }
                                Label {
                                    text: {
                                        if (!win.featuredVideo)
                                            return qsTr("Featured")
                                        const parts = []
                                        if (win.featuredVideo.channel) parts.push(win.featuredVideo.channel)
                                        if (win.featuredVideo.views) parts.push(win.featuredVideo.views)
                                        if (win.featuredVideo.duration) parts.push(win.featuredVideo.duration)
                                        return parts.join("  ·  ")
                                    }
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    opacity: 0.85
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }

                            Label {
                                text: win.featuredVideo
                                      ? win.featuredVideo.title
                                      : qsTr("StreamHub")
                                font.pixelSize: 26
                                font.weight: Font.Bold
                                maximumLineCount: 2
                                wrapMode: Text.WordWrap
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }

                            RowLayout {
                                spacing: 10
                                Layout.topMargin: 2

                                Button {
                                    id: heroPlayBtn
                                    text: win.featuredVideo ? qsTr("▶  Play Now") : qsTr("▶  Browse Trending")
                                    highlighted: true
                                    scale: win.focusZone === "hero" ? 1.06 : 1.0
                                    Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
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
                                            backend.playVideo(win.featuredVideo.url, win.featuredVideo.title,
                                                              win.featuredVideo.channel, win.featuredVideo.thumbnail)
                                        else
                                            backend.loadCategory("Trending")
                                    }
                                }
                            }
                        }
                    }
                }

                // ── Continue Watching Shelf (shown when history exists) ─────
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    Layout.rightMargin: 24
                    Layout.bottomMargin: 8
                    spacing: 8
                    visible: backend.history.length > 0

                    Label {
                        text: qsTr("Continue Watching")
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                        opacity: 0.9
                        Layout.leftMargin: 4
                    }

                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 136
                        orientation: ListView.Horizontal
                        spacing: 12
                        clip: true
                        model: backend.history

                        delegate: Rectangle {
                            id: histCard
                            required property var modelData
                            required property int index
                            readonly property bool focused: win.focusZone === "history" && win.historyIndex === index
                            width: 210
                            height: 132
                            radius: theme.radius > 0 ? Math.min(theme.radius, 10) : 8
                            color: histMouse.containsMouse || focused ? (theme.colors.lighter_background || theme.colors.selection) : "transparent"
                            border.width: focused ? 2 : (histMouse.containsMouse ? 1 : 0)
                            border.color: theme.accent
                            scale: focused ? 1.04 : 1.0
                            Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 4
                                spacing: 5

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 96
                                    radius: 6
                                    clip: true
                                    color: theme.colors.selection

                                    Image {
                                        anchors.fill: parent
                                        source: histCard.modelData.thumbnail || ""
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        smooth: true
                                    }

                                    // Theme-colored resume progress bar
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: 3
                                        color: "#66000000"
                                        Rectangle {
                                            anchors.left: parent.left
                                            anchors.top: parent.top
                                            anchors.bottom: parent.bottom
                                            width: parent.width * Math.max(0.05, Math.min(1.0, histCard.modelData.progress || 0))
                                            color: theme.accent
                                        }
                                    }
                                }

                                Label {
                                    text: histCard.modelData.title || ""
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }

                            MouseArea {
                                id: histMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: backend.playVideo(
                                    histCard.modelData.url,
                                    histCard.modelData.title,
                                    histCard.modelData.channel || "",
                                    histCard.modelData.thumbnail || "",
                                    histCard.modelData.position || 0
                                )
                            }
                        }
                    }
                }

                // ── 16:9 Video Grid + Animated Shimmer Skeletons ───────────
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    Layout.bottomMargin: 12

                    GridView {
                        id: resultsGrid
                        objectName: "resultsList"
                        anchors.fill: parent
                        clip: true
                        model: backend.results
                        cellWidth: Math.floor(width / (win.compact ? 1 : Math.max(2, Math.floor(width / 290))))
                        cellHeight: Math.round((cellWidth - 16) * 9 / 16) + 72

                        delegate: Item {
                            id: cardRoot
                            required property var modelData
                            required property int index
                            width: resultsGrid.cellWidth
                            height: resultsGrid.cellHeight

                            readonly property bool active: win.focusZone === "grid" && index === win.selectedIndex
                            readonly property bool hovered: cardMouse.containsMouse

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: 8
                                radius: theme.radius > 0 ? Math.min(theme.radius + 2, 12) : 10
                                color: cardRoot.active || cardRoot.hovered
                                       ? (theme.colors.lighter_background || theme.colors.selection)
                                       : "transparent"
                                border.width: cardRoot.active ? 2 : (cardRoot.hovered ? 1 : 0)
                                border.color: cardRoot.active ? theme.accent : theme.colors.selection
                                scale: cardRoot.active ? 1.04 : (cardRoot.hovered ? 1.02 : 1.0)

                                Behavior on scale { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 6
                                    spacing: 8

                                    // 16:9 Thumbnail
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
                                                Image {
                                                    anchors.centerIn: parent
                                                    anchors.horizontalCenterOffset: 1
                                                    width: 18
                                                    height: 18
                                                    source: backend.themedIcon("qrc:/icons/ui/play.svg", "#FFFFFF")
                                                    sourceSize.width: 36
                                                    sourceSize.height: 36
                                                    smooth: true
                                                }
                                            }
                                        }

                                        // Duration pill
                                        Rectangle {
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.margins: 7
                                            radius: 4
                                            implicitHeight: 20
                                            implicitWidth: durText.implicitWidth + 10
                                            color: cardRoot.modelData.duration === "LIVE" ? (theme.colors.red || theme.accent) : "#D9000000"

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

                                    // Metadata row
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 2
                                        Layout.rightMargin: 2
                                        spacing: 10

                                        Rectangle {
                                            Layout.preferredWidth: 30
                                            Layout.preferredHeight: 30
                                            Layout.alignment: Qt.AlignTop
                                            radius: 15
                                            color: theme.colors.selection
                                            Label {
                                                anchors.centerIn: parent
                                                text: (cardRoot.modelData.channel && cardRoot.modelData.channel.length > 0)
                                                      ? cardRoot.modelData.channel.charAt(0).toUpperCase()
                                                      : "Y"
                                                font.pixelSize: 12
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
                                        backend.playVideo(cardRoot.modelData.url, cardRoot.modelData.title,
                                                          cardRoot.modelData.channel, cardRoot.modelData.thumbnail)
                                    }
                                }
                            }
                        }
                    }

                    // Animated 16:9 Shimmer Skeleton Cards while loading
                    GridView {
                        anchors.fill: parent
                        clip: true
                        interactive: false
                        visible: backend.searching && backend.results.length === 0
                        model: 8
                        cellWidth: resultsGrid.cellWidth
                        cellHeight: resultsGrid.cellHeight

                        delegate: Item {
                            width: resultsGrid.cellWidth
                            height: resultsGrid.cellHeight

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 14
                                spacing: 10

                                Rectangle {
                                    id: shimmerThumb
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.round(width * 9 / 16)
                                    radius: 8
                                    color: theme.colors.selection
                                    SequentialAnimation on opacity {
                                        running: backend.searching && backend.results.length === 0
                                        loops: Animation.Infinite
                                        NumberAnimation { from: 0.28; to: 0.58; duration: 750; easing.type: Easing.InOutQuad }
                                        NumberAnimation { from: 0.58; to: 0.28; duration: 750; easing.type: Easing.InOutQuad }
                                    }
                                }
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 12
                                    radius: 6
                                    color: theme.colors.selection
                                    opacity: shimmerThumb.opacity
                                }
                                Rectangle {
                                    Layout.preferredWidth: Math.round(parent.width * 0.55)
                                    Layout.preferredHeight: 10
                                    radius: 5
                                    color: theme.colors.selection
                                    opacity: shimmerThumb.opacity * 0.8
                                }
                            }
                        }
                    }

                    // Clean Empty State (only when not searching and no results)
                    Label {
                        anchors.centerIn: parent
                        visible: !backend.searching && backend.results.length === 0
                        text: qsTr("Pick a category above or press / to search YouTube")
                        font.pixelSize: 14
                        opacity: 0.55
                    }
                }
            }
        }

        // ── Static Left TV / Touch Navigation Rail (bottom bar on compact < 640px) ──
        Rectangle {
            id: navRail
            z: 20
            anchors.top: win.compact ? undefined : parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: win.compact ? parent.right : undefined
            width: win.compact ? parent.width : 72
            height: win.compact ? 56 : parent.height
            visible: !win.webFullscreen && !(backend.activeWebUrl.length > 0 && win.visibility === Window.FullScreen)
            color: theme.colors.lighter_background || theme.background

            // Subtle right divider
            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: 1
                color: theme.colors.selection
                opacity: 0.65
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 16
                anchors.bottomMargin: 16
                spacing: 8

                // Search button
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 48
                    Layout.preferredHeight: 44
                    radius: Math.min(12, theme.radius > 0 ? theme.radius : 10)
                    color: navSearchMouse.containsMouse || searchField.activeFocus ? theme.colors.selection : "transparent"
                    ToolTip.visible: navSearchMouse.containsMouse
                    ToolTip.text: qsTr("Search")

                    Image {
                        anchors.centerIn: parent
                        width: 20
                        height: 20
                        source: backend.themedIcon("qrc:/icons/ui/search.svg", searchField.activeFocus ? theme.accent : theme.foreground)
                        sourceSize.width: 40
                        sourceSize.height: 40
                        smooth: true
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
                    opacity: 0.7
                }

                // Official streaming services
                Repeater {
                    model: backend.services
                    delegate: Rectangle {
                        id: svcBtn
                        required property var modelData
                        required property int index
                        readonly property bool active: backend.activeServiceId === modelData.id
                        readonly property bool focused: win.focusZone === "rail" && win.railIndex === index
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 50
                        Layout.preferredHeight: 46
                        radius: Math.min(12, theme.radius > 0 ? theme.radius : 10)
                        color: active || focused || svcMouse.containsMouse ? theme.colors.selection : "transparent"
                        border.width: focused ? 2 : 0
                        border.color: theme.accent
                        scale: focused ? 1.08 : 1.0
                        Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
                        ToolTip.visible: svcMouse.containsMouse
                        ToolTip.text: modelData.name

                        Rectangle {
                            visible: svcBtn.active
                            anchors.left: parent.left
                            anchors.leftMargin: -11
                            anchors.verticalCenter: parent.verticalCenter
                            width: 4
                            height: 24
                            radius: 2
                            color: theme.accent
                        }

                        Image {
                            anchors.centerIn: parent
                            width: 40
                            height: 22
                            visible: svcBtn.modelData.icon && svcBtn.modelData.icon.length > 0
                            source: (svcBtn.modelData.icon && svcBtn.modelData.icon.length > 0)
                                    ? backend.themedIcon(svcBtn.modelData.icon,
                                                         (svcBtn.active || svcMouse.containsMouse) ? theme.accent : theme.foreground,
                                                         theme.background)
                                    : ""
                            sourceSize.width: 128
                            sourceSize.height: 72
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            opacity: svcBtn.active || svcMouse.containsMouse ? 1.0 : 0.78
                        }

                        Rectangle {
                            anchors.centerIn: parent
                            width: 36
                            height: 26
                            radius: 7
                            visible: !(svcBtn.modelData.icon && svcBtn.modelData.icon.length > 0)
                            color: svcBtn.active ? theme.accent : "transparent"
                            border.width: svcBtn.active ? 0 : 1
                            border.color: svcMouse.containsMouse ? theme.accent : theme.colors.selection
                            Label {
                                anchors.centerIn: parent
                                text: svcBtn.modelData.badge || "?"
                                font.pixelSize: 11
                                font.weight: Font.Bold
                                color: svcBtn.active ? theme.accentForeground : (svcMouse.containsMouse ? theme.accent : theme.foreground)
                            }
                        }

                        MouseArea {
                            id: svcMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            cursorShape: Qt.PointingHandCursor
                            onClicked: (mouse) => {
                                if (svcBtn.modelData.id === "youtube" && mouse.button === Qt.RightButton)
                                    backend.openYouTubeWeb()
                                else
                                    backend.openService(svcBtn.modelData.id)
                            }
                        }
                    }
                }

                Item { Layout.fillHeight: true }

                // tvOS Control Center (Audio Output & Makase Modes) button
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    radius: Math.min(10, theme.radius > 0 ? theme.radius : 8)
                    color: navCcMouse.containsMouse || controlCenter.opened ? theme.colors.selection : "transparent"
                    ToolTip.visible: navCcMouse.containsMouse
                    ToolTip.text: qsTr("Control Center")

                    Image {
                        anchors.centerIn: parent
                        width: 20
                        height: 20
                        source: backend.themedIcon("qrc:/icons/ui/sliders.svg", controlCenter.opened ? theme.accent : theme.foreground)
                        sourceSize.width: 40
                        sourceSize.height: 40
                        opacity: 0.88
                        smooth: true
                    }

                    MouseArea {
                        id: navCcMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: win.openControlCenter()
                    }
                }

                // Manage Services & Accounts (+) button
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    radius: Math.min(10, theme.radius > 0 ? theme.radius : 8)
                    color: navAddMouse.containsMouse || servicesModal.opened ? theme.colors.selection : "transparent"
                    ToolTip.visible: navAddMouse.containsMouse
                    ToolTip.text: qsTr("Manage Services")

                    Label {
                        anchors.centerIn: parent
                        text: "+"
                        font.pixelSize: 22
                        font.weight: Font.Medium
                        opacity: 0.85
                    }

                    MouseArea {
                        id: navAddMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: servicesModal.open()
                    }
                }

                // Shortcuts (?) button
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    radius: Math.min(10, theme.radius > 0 ? theme.radius : 8)
                    color: navHelpMouse.containsMouse ? theme.colors.selection : "transparent"
                    ToolTip.visible: navHelpMouse.containsMouse
                    ToolTip.text: qsTr("Shortcuts")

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
                        if (backend.currentVideoStreamUrl.length > 0)
                            mpv.loadDirectStream(backend.currentVideoStreamUrl, backend.currentAudioStreamUrl, backend.currentCaptionUrl)
                        backend.notifyPlaybackState(true, mpv.paused, mpv.duration)
                    }
                    onPositionChanged: {
                        if (!backend.sponsorBlockEnabled || backend.sponsorSegments.length === 0)
                            return
                        const pos = mpv.position
                        if (pos < win.lastSponsorSkipEnd - 2.0)
                            win.lastSponsorSkipEnd = -1
                        for (let i = 0; i < backend.sponsorSegments.length; ++i) {
                            const seg = backend.sponsorSegments[i]
                            if (pos >= seg.start && pos < seg.end - 0.8 && Math.abs(seg.end - win.lastSponsorSkipEnd) > 0.5) {
                                win.lastSponsorSkipEnd = seg.end
                                mpv.seekAbsolute(seg.end)
                                win.showHud(qsTr("Skipped sponsor"))
                                break
                            }
                        }
                    }
                    onPausedChanged: backend.notifyPlaybackState(backend.playing, mpv.paused, mpv.duration)
                    onDurationChanged: {
                        backend.notifyPlaybackState(backend.playing, mpv.paused, mpv.duration)
                        if (!win.resumeApplied && backend.currentResumePosition > 3 && mpv.duration > backend.currentResumePosition + 5) {
                            win.resumeApplied = true
                            mpv.seekAbsolute(backend.currentResumePosition)
                        }
                    }
                    onPlaybackError: (msg) => {
                        win.playerErrorText = msg
                        win.wakeOsd()
                    }
                    onPlaybackEnded: {
                        const next = backend.nextVideo()
                        if (next && next.url) {
                            win.upNextVideo = next
                            win.upNextCountdown = 5
                            upNextTimer.restart()
                            win.wakeOsd()
                        }
                    }
                    Connections {
                        target: backend
                        function onStreamReady(videoUrl, audioUrl, captionUrl) {
                            if (backend.playing && videoUrl.length > 0) {
                                win.resumeApplied = false
                                win.playerErrorText = ""
                                win.lastSponsorSkipEnd = -1
                                win.upNextVideo = null
                                win.upNextCountdown = 0
                                upNextTimer.stop()
                                mpv.loadDirectStream(videoUrl, audioUrl, captionUrl)
                            }
                        }
                    }
                }
            }
        }

        // Video stage interaction: double-tap left/right third seeks ±10s, center toggles fullscreen
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: win.osdVisible || (playerLoader.item && (playerLoader.item.paused || playerLoader.item.buffering))
                         ? Qt.ArrowCursor : Qt.BlankCursor
            onPositionChanged: win.wakeOsd()
            onClicked: {
                if (playerLoader.item) playerLoader.item.togglePause()
                win.wakeOsd()
            }
            onDoubleClicked: (mouse) => {
                if (mouse.x < width * 0.30) {
                    win.seekBy(-10)
                } else if (mouse.x > width * 0.70) {
                    win.seekBy(10)
                } else {
                    win.toggleFullscreen()
                    win.wakeOsd()
                }
            }
        }

        // Transient seek / speed / volume HUD toast
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: 96
            visible: win.hudText.length > 0
            radius: 18
            color: "#CC000000"
            border.width: 1
            border.color: theme.accent
            implicitWidth: hudLbl.implicitWidth + 32
            implicitHeight: 36
            z: 18

            Label {
                id: hudLbl
                anchors.centerIn: parent
                text: win.hudText
                color: "#FFFFFF"
                font.pixelSize: 14
                font.bold: true
                font.family: "monospace"
            }
        }

        // Center error card (shown if YouTube resolution or mpv fails)
        Rectangle {
            readonly property string errText: backend.streamError.length > 0 ? backend.streamError : win.playerErrorText
            anchors.centerIn: parent
            visible: errText.length > 0
            width: Math.min(460, parent.width - 48)
            implicitHeight: errCol.implicitHeight + 40
            radius: 16
            color: "#E612121A"
            border.width: 1
            border.color: "#38FFFFFF"
            z: 16

            ColumnLayout {
                id: errCol
                anchors.fill: parent
                anchors.margins: 20
                spacing: 14

                Label {
                    text: qsTr("Playback error")
                    color: "#FFFFFF"
                    font.pixelSize: 16
                    font.weight: Font.Bold
                }

                Label {
                    text: parent.parent.errText
                    color: "#CCCCCC"
                    font.pixelSize: 13
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: 10
                    Layout.topMargin: 4

                    Rectangle {
                        implicitWidth: retryLbl.implicitWidth + 28
                        implicitHeight: 36
                        radius: 18
                        color: theme.accent
                        scale: retryMouse.pressed ? 0.96 : 1.0
                        Label {
                            id: retryLbl
                            anchors.centerIn: parent
                            text: qsTr("Retry")
                            color: theme.accentForeground
                            font.pixelSize: 13
                            font.weight: Font.DemiBold
                        }
                        MouseArea {
                            id: retryMouse
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                win.playerErrorText = ""
                                backend.retryCurrentVideo()
                            }
                        }
                    }

                    Rectangle {
                        implicitWidth: errBackLbl.implicitWidth + 24
                        implicitHeight: 36
                        radius: 18
                        color: errBackMouse.containsMouse ? "#33FFFFFF" : "#1FFFFFFF"
                        border.width: 1
                        border.color: "#33FFFFFF"
                        Label {
                            id: errBackLbl
                            anchors.centerIn: parent
                            text: qsTr("Back")
                            color: "#FFFFFF"
                            font.pixelSize: 13
                            font.weight: Font.Medium
                        }
                        MouseArea {
                            id: errBackMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: win.stopAndSave()
                        }
                    }
                }
            }
        }

        // Center loading / buffering pill
        Rectangle {
            readonly property bool hasError: backend.streamError.length > 0 || win.playerErrorText.length > 0
            readonly property bool isLoading: backend.resolvingStream || !playerLoader.item || playerLoader.item.buffering
            anchors.centerIn: parent
            visible: !hasError && isLoading
            radius: 26
            color: "#D9111118"
            border.width: 1
            border.color: "#28FFFFFF"
            implicitWidth: centerRow.implicitWidth + 36
            implicitHeight: 52
            z: 14

            RowLayout {
                id: centerRow
                anchors.centerIn: parent
                spacing: 12

                BusyIndicator {
                    running: parent.parent.visible
                    implicitWidth: 24
                    implicitHeight: 24
                }
                Label {
                    text: backend.resolvingStream ? qsTr("Loading video...") : qsTr("Buffering...")
                    color: "#FFFFFF"
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                }
            }
        }

        // Center Apple TV / YouTube glass Play indicator when paused
        Rectangle {
            readonly property bool hasError: backend.streamError.length > 0 || win.playerErrorText.length > 0
            readonly property bool isLoading: backend.resolvingStream || !playerLoader.item || playerLoader.item.buffering
            anchors.centerIn: parent
            visible: !hasError && !isLoading && playerLoader.item && playerLoader.item.paused
            width: 72
            height: 72
            radius: 36
            color: centerPlayMouse.containsMouse ? "#CC181822" : "#A612121A"
            border.width: 1.5
            border.color: "#4DFFFFFF"
            scale: centerPlayMouse.pressed ? 0.92 : (centerPlayMouse.containsMouse ? 1.06 : 1.0)
            Behavior on scale { NumberAnimation { duration: 100 } }
            z: 14

            Image {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: 2
                width: 28
                height: 28
                source: backend.themedIcon("qrc:/icons/ui/play.svg", "#FFFFFF")
                sourceSize.width: 56
                sourceSize.height: 56
                smooth: true
            }

            MouseArea {
                id: centerPlayMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    if (playerLoader.item) playerLoader.item.togglePause()
                    win.wakeOsd()
                }
            }
        }

        // Up Next 5-second autoplay card
        Rectangle {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.rightMargin: 28
            anchors.bottomMargin: 124
            width: 340
            implicitHeight: upNextCol.implicitHeight + 28
            radius: theme.radius > 0 ? Math.min(theme.radius + 2, 14) : 12
            color: theme.background
            border.width: 1
            border.color: theme.accent
            visible: win.upNextVideo !== null && win.upNextCountdown > 0
            z: 15

            ColumnLayout {
                id: upNextCol
                anchors.fill: parent
                anchors.margins: 14
                spacing: 8

                Label {
                    text: qsTr("Up Next in %1 s").arg(win.upNextCountdown)
                    font.pixelSize: 11
                    font.bold: true
                    color: theme.accent
                }

                Label {
                    text: win.upNextVideo ? (win.upNextVideo.title || "") : ""
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    maximumLineCount: 2
                    wrapMode: Text.WordWrap
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: 8
                    Button {
                        id: upNextPlayBtn
                        text: qsTr("▶  Play Now")
                        highlighted: true
                        contentItem: Label {
                            text: upNextPlayBtn.text
                            font: upNextPlayBtn.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            upNextTimer.stop()
                            win.upNextVideo = null
                            win.upNextCountdown = 0
                            backend.playNext()
                        }
                    }
                    Button {
                        text: qsTr("Cancel")
                        flat: true
                        onClicked: {
                            upNextTimer.stop()
                            win.upNextVideo = null
                            win.upNextCountdown = 0
                        }
                    }
                }
            }
        }

        // Top cinema gradient OSD
        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 92
            opacity: win.osdVisible || backend.resolvingStream || backend.streamError.length > 0 || (playerLoader.item && (playerLoader.item.paused || playerLoader.item.buffering)) ? 1.0 : 0.0
            visible: opacity > 0.01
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
                    radius: 18
                    color: backBtnMouse.pressed ? "#4DFFFFFF" : (backBtnMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF")
                    border.width: 1
                    border.color: backBtnMouse.containsMouse ? "#55FFFFFF" : "#2EFFFFFF"
                    scale: backBtnMouse.pressed ? 0.96 : 1.0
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
                        onClicked: win.stopAndSave()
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
                    radius: 18
                    color: topFsMouse.pressed ? "#4DFFFFFF" : (topFsMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF")
                    border.width: 1
                    border.color: topFsMouse.containsMouse ? "#55FFFFFF" : "#2EFFFFFF"
                    scale: topFsMouse.pressed ? 0.96 : 1.0
                    Behavior on scale { NumberAnimation { duration: 80 } }

                    RowLayout {
                        id: topFsRow
                        anchors.centerIn: parent
                        spacing: 7
                        Image {
                            Layout.preferredWidth: 15
                            Layout.preferredHeight: 15
                            source: backend.themedIcon(
                                win.visibility === Window.FullScreen ? "qrc:/icons/ui/windowed.svg" : "qrc:/icons/ui/fullscreen.svg",
                                "#FFFFFF"
                            )
                            sourceSize.width: 30
                            sourceSize.height: 30
                            smooth: true
                        }
                        Label {
                            text: win.visibility === Window.FullScreen ? qsTr("Windowed") : qsTr("Fullscreen")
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
                            win.toggleFullscreen()
                            win.wakeOsd()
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
            opacity: win.osdVisible || scrubMouse.pressed || (playerLoader.item && (playerLoader.item.paused || playerLoader.item.buffering)) ? 1.0 : 0.0
            visible: opacity > 0.01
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
                    readonly property double dur: Math.max(1, playerLoader.item ? playerLoader.item.duration : 1)
                    readonly property double livePos: playerLoader.item ? playerLoader.item.position : 0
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
                        radius: 6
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
                            win.wakeOsd()
                        }
                        onPositionChanged: (mouse) => {
                            win.wakeOsd()
                            if (scrubBar.dragging) {
                                scrubBar.dragPos = Math.max(0, Math.min(1, mouse.x / Math.max(1, width))) * scrubBar.dur
                            }
                        }
                        onReleased: (mouse) => {
                            const target = Math.max(0, Math.min(1, mouse.x / Math.max(1, width))) * scrubBar.dur
                            scrubBar.dragging = false
                            if (playerLoader.item) playerLoader.item.seekAbsolute(target)
                            win.wakeOsd()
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
                        radius: 18
                        color: prevMouse.pressed ? "#44FFFFFF" : (prevMouse.containsMouse ? "#28FFFFFF" : "transparent")
                        scale: prevMouse.pressed ? 0.92 : 1.0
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
                            onClicked: { backend.playPrevious(); win.wakeOsd() }
                        }
                    }

                    // Rewind 10s
                    Rectangle {
                        Layout.preferredWidth: 38
                        Layout.preferredHeight: 36
                        radius: 18
                        color: rwMouse.pressed ? "#44FFFFFF" : (rwMouse.containsMouse ? "#28FFFFFF" : "transparent")
                        scale: rwMouse.pressed ? 0.92 : 1.0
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
                            onClicked: win.seekBy(-10)
                        }
                    }

                    // Prominent Play / Pause accent circle
                    Rectangle {
                        Layout.preferredWidth: 44
                        Layout.preferredHeight: 44
                        radius: 22
                        color: theme.accent
                        scale: ppMouse.pressed ? 0.92 : (ppMouse.containsMouse ? 1.06 : 1.0)
                        Behavior on scale { NumberAnimation { duration: 90 } }

                        Image {
                            readonly property bool isPaused: playerLoader.item ? playerLoader.item.paused : false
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
                                if (playerLoader.item) playerLoader.item.togglePause()
                                win.wakeOsd()
                            }
                        }
                    }

                    // Forward 10s
                    Rectangle {
                        Layout.preferredWidth: 38
                        Layout.preferredHeight: 36
                        radius: 18
                        color: ffMouse.pressed ? "#44FFFFFF" : (ffMouse.containsMouse ? "#28FFFFFF" : "transparent")
                        scale: ffMouse.pressed ? 0.92 : 1.0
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
                            onClicked: win.seekBy(10)
                        }
                    }

                    // Next video
                    Rectangle {
                        Layout.preferredWidth: 36
                        Layout.preferredHeight: 36
                        radius: 18
                        color: nextMouse.pressed ? "#44FFFFFF" : (nextMouse.containsMouse ? "#28FFFFFF" : "transparent")
                        scale: nextMouse.pressed ? 0.92 : 1.0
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
                            onClicked: { backend.playNext(); win.wakeOsd() }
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
                            text: "/ " + backend.formatTime(playerLoader.item ? playerLoader.item.duration : 0)
                            color: "#99FFFFFF"
                            font.family: "monospace"
                            font.pixelSize: 12
                        }
                    }

                    Item { Layout.fillWidth: true }

                    // Captions (CC) pill
                    Rectangle {
                        visible: backend.currentCaptionUrl.length > 0
                        implicitWidth: ccLbl.implicitWidth + 18
                        Layout.preferredHeight: 30
                        radius: 15
                        color: (playerLoader.item && playerLoader.item.subtitlesEnabled) ? theme.accent : (ccMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF")
                        border.width: 1
                        border.color: (playerLoader.item && playerLoader.item.subtitlesEnabled) ? theme.accent : "#33FFFFFF"
                        Label {
                            id: ccLbl
                            anchors.centerIn: parent
                            text: "CC"
                            color: (playerLoader.item && playerLoader.item.subtitlesEnabled) ? theme.accentForeground : "#FFFFFF"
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
                                if (playerLoader.item) {
                                    playerLoader.item.toggleSubtitles()
                                    win.showHud(playerLoader.item.subtitlesEnabled ? qsTr("Captions On") : qsTr("Captions Off"))
                                    win.wakeOsd()
                                }
                            }
                        }
                    }

                    // Quality switcher pill (1080p / 720p / 480p)
                    Rectangle {
                        visible: backend.currentQuality > 0
                        implicitWidth: qualLbl.implicitWidth + 18
                        Layout.preferredHeight: 30
                        radius: 15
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
                            onClicked: win.cycleQuality()
                        }
                    }

                    // Playback speed pill (cycles 0.5x .. 2x)
                    Rectangle {
                        implicitWidth: speedLbl.implicitWidth + 18
                        Layout.preferredHeight: 30
                        radius: 15
                        color: speedMouse.containsMouse ? "#38FFFFFF" : "#22FFFFFF"
                        border.width: 1
                        border.color: (playerLoader.item && Math.abs(playerLoader.item.speed - 1.0) > 0.05) ? theme.accent : "#33FFFFFF"
                        Label {
                            id: speedLbl
                            anchors.centerIn: parent
                            text: (playerLoader.item ? playerLoader.item.speed : 1.0) + "×"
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
                            onClicked: win.stepSpeed(0)
                        }
                    }

                    // Mute icon button (vector SVG)
                    Rectangle {
                        Layout.preferredWidth: 36
                        Layout.preferredHeight: 36
                        radius: 18
                        color: muteMouse.pressed ? "#44FFFFFF" : (muteMouse.containsMouse ? "#28FFFFFF" : "transparent")
                        Image {
                            readonly property bool isMuted: win.muted || (playerLoader.item && playerLoader.item.volume <= 0)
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
                            onClicked: win.toggleMute()
                        }
                    }

                    // Sleek custom volume bar with hover thumb
                    Item {
                        id: volBar
                        Layout.preferredWidth: 88
                        Layout.preferredHeight: 24
                        readonly property real volRatio: Math.max(0, Math.min(1, (playerLoader.item ? playerLoader.item.volume : 100) / 100.0))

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
                            radius: 6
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
                                win.muted = (v <= 0)
                                if (playerLoader.item) playerLoader.item.setVolume(v)
                                win.wakeOsd()
                            }
                            onPressed: (mouse) => applyVol(mouse.x)
                            onPositionChanged: (mouse) => { if (pressed) applyVol(mouse.x) }
                        }
                    }

                    // Fullscreen button (vector SVG)
                    Rectangle {
                        Layout.preferredWidth: 36
                        Layout.preferredHeight: 36
                        radius: 18
                        color: fsMouse.pressed ? "#44FFFFFF" : (fsMouse.containsMouse ? "#28FFFFFF" : "transparent")
                        Image {
                            anchors.centerIn: parent
                            width: 18
                            height: 18
                            source: backend.themedIcon(
                                win.visibility === Window.FullScreen ? "qrc:/icons/ui/windowed.svg" : "qrc:/icons/ui/fullscreen.svg",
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
                            onClicked: { win.toggleFullscreen(); win.wakeOsd() }
                        }
                    }
                }
            }
        }
    }

    // ─── Keyboard Shortcuts & System Info Overlay ──────────────────────────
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
                    ["C", qsTr("Open Control Center")],
                    ["Esc", qsTr("Stop video or return home")],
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

            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 8
                Layout.preferredHeight: 1
                color: theme.colors.selection
            }

            Label {
                Layout.topMargin: 4
                text: backend.hwLabel + "  ·  " + (backend.siriRemoteConnected ? qsTr("Siri Remote") : qsTr("No Remote"))
                font.family: "monospace"
                font.pixelSize: 11
                opacity: 0.6
            }
        }
    }

    // ─── Services & Accounts Manager Overlay ───────────────────────────────
    Popup {
        id: servicesModal
        objectName: "servicesModal"
        anchors.centerIn: Overlay.overlay
        width: Math.min(win.width - 64, 560)
        height: Math.min(win.height - 64, 580)
        modal: true
        focus: true
        padding: 22
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius > 0 ? theme.radius : 12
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
                    onClicked: servicesModal.close()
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
                    radius: theme.radius > 0 ? Math.min(theme.radius, 10) : 8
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
                                radius: 5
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
                                text: svcRow.modelData.url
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
                                servicesModal.close()
                                backend.openYouTubeWeb()
                            }
                        }

                        Button {
                            text: svcRow.modelData.id === "youtube" ? qsTr("Home") : qsTr("Open")
                            flat: true
                            onClicked: {
                                servicesModal.close()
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
                            radius: 11
                            opacity: svcRow.modelData.id === "youtube" ? 0.5 : 1.0
                            color: svcRow.modelData.enabled === true ? theme.accent : theme.colors.selection
                            Behavior on color { ColorAnimation { duration: 120 } }

                            Rectangle {
                                width: 16
                                height: 16
                                radius: 8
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
                        radius: 14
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
        id: controlCenter
        objectName: "controlCenter"
        x: win.width - width - 16
        y: 16
        width: Math.min(win.width - 32, 360)
        height: win.height - 32
        modal: true
        focus: true
        padding: 20
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius > 0 ? Math.min(theme.radius + 4, 16) : 14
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
                    onClicked: controlCenter.close()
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
                            radius: theme.radius > 0 ? Math.min(theme.radius, 10) : 8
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
                    text: qsTr("Audio Output")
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
                    radius: theme.radius > 0 ? Math.min(theme.radius, 10) : 8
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
                    radius: 11
                    color: backend.sponsorBlockEnabled ? theme.accent : theme.colors.selection
                    Behavior on color { ColorAnimation { duration: 120 } }
                    Rectangle {
                        width: 16
                        height: 16
                        radius: 8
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
