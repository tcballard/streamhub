import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import OmarchyStreaming 1.0

Item {
    id: browseRoot
    required property var host
    readonly property alias searchBox: searchField
    readonly property alias grid: resultsGrid
    anchors.fill: parent
    visible: !backend.playing
    focus: !backend.playing
    readonly property bool showNav: !host.webFullscreen && !(backend.activeWebUrl.length > 0 && host.visibility === Window.FullScreen)
    readonly property bool shortView: !backend.tvMode && host.height < 500
    readonly property bool compactHeader: !backend.tvMode && (host.compact || shortView)
    readonly property bool gridHeader: host.tvGrid || (compactHeader && host.hasResults)

    // ── Content Stage (tracks sidebar width on wide, bottom bar on compact) ──
    Item {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.left: parent.left
        anchors.leftMargin: navRail.visible ? navRail.width : 0
        anchors.bottomMargin: phoneBar.visible ? phoneBar.height : 0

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
                        host.webFullscreen = false
                        backend.closeWebService()
                    })
                    item.requestFullscreen.connect((on) => {
                        host.webFullscreen = on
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
                Layout.preferredHeight: compactHeader ? (host.hasResults ? (host.width < 600 ? 118 : 68) : Math.min(260, parent.height))
                    : host.tvGrid ? 78 : host.tvEmpty && !host.historyItems.length && !backend.searching ? host.height - 24 : 268
                clip: true

                // Background artwork
                Thumbnail {
                    anchors.fill: parent
                    sourceSize.width: backend.tvMode ? 960 : Math.min(1280, Math.ceil(width / 128) * 128)
                    artwork: !browseRoot.gridHeader && host.featuredVideo ? (host.featuredVideo.heroThumbnail || host.featuredVideo.thumbnail || "") : ""
                    visible: status === Image.Ready
                }

                // Subtle fallback ambient cinema gradient when no thumbnail yet
                Rectangle {
                    anchors.fill: parent
                    visible: !backend.tvMode && !(host.featuredVideo && host.featuredVideo.thumbnail)
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: theme.background }
                        GradientStop { position: 1.0; color: theme.colors.lighter_background || theme.colors.selection }
                    }
                }

                // Left-to-right readability scrim
                Rectangle {
                    visible: !backend.tvMode
                    anchors.fill: parent
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: theme.light ? "#F5F4F6FA" : "#FA0B0B10" }
                        GradientStop { position: 0.50; color: theme.light ? "#CCF4F6FA" : "#C40B0B10" }
                        GradientStop { position: 1.0; color: theme.light ? "#22F4F6FA" : "#180B0B10" }
                    }
                }

                // Fade the artwork into the page.
                Rectangle {
                    visible: !backend.tvMode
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
                    anchors.leftMargin: compactHeader ? 12 : 28
                    anchors.rightMargin: anchors.leftMargin
                    anchors.topMargin: compactHeader ? 6 : 18
                    anchors.bottomMargin: compactHeader ? 8 : 20
                    spacing: compactHeader ? 6 : 14

                    // Search and categories
                    GridLayout {
                        Layout.fillWidth: true
                        columns: host.width < 600 && !backend.tvMode ? 2 : 5
                        columnSpacing: 10
                        rowSpacing: 0

                        TextField {
                            id: searchField
                            visible: !backend.tvMode
                            objectName: "searchField"
                            Layout.fillWidth: parent.columns === 2
                            Layout.minimumWidth: 0
                            Layout.preferredWidth: Math.min(host.width * .31, 320)
                            placeholderText: qsTr("Search YouTube...")
                            font.pixelSize: backend.tvMode ? 18 : 13
                            leftPadding: 14
                            rightPadding: 14
                            onAccepted: {
                                if (text.trim().length > 0) {
                                    backend.searchYouTube(text)
                                    browseRoot.forceActiveFocus()
                                }
                            }
                        }

                        Rectangle {
                            visible: backend.tvMode
                            Layout.preferredWidth: Math.min(250, host.width * .22)
                            Layout.preferredHeight: 38
                            color: tvSearchHover.hovered ? theme.colors.selection : theme.background
                            border.color: theme.colors.selection
                            Label {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                                font.pixelSize: 17
                                textFormat: Text.PlainText
                                text: "↑  " + (searchField.text || qsTr("Search"))
                            }
                            HoverHandler { id: tvSearchHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onTapped: host.openSearch() }
                        }

                        Button {
                            id: searchButton
                            visible: !backend.tvMode
                            objectName: "searchButton"
                            Layout.preferredWidth: 92
                            text: qsTr("Search")
                            highlighted: true
                            enabled: !backend.searching && searchField.text.trim().length > 0
                            contentItem: Label {
                                text: searchButton.text
                                font: searchButton.font
                                color: searchButton.enabled ? theme.accentForeground : theme.foreground
                                opacity: searchButton.enabled ? 1 : 0.6
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: {
                                backend.searchYouTube(searchField.text)
                                browseRoot.forceActiveFocus()
                            }
                        }

                        Item { visible: !backend.tvMode && !compactHeader; Layout.preferredWidth: 8 }

                        Flickable {
                            id: categoryStrip
                            Layout.columnSpan: parent.columns === 2 ? 2 : 1
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.max(40, categoryRow.height)
                            Layout.minimumWidth: 0
                            clip: true
                            contentWidth: categoryRow.width
                            contentHeight: height
                            boundsBehavior: Flickable.StopAtBounds
                            flickableDirection: Flickable.HorizontalFlick
                            function reveal() {
                                const chip = categoriesModel.itemAt(host.catIndex)
                                if (!chip || host.focusZone !== "categories") return
                                contentX = Math.max(0, Math.min(chip.x,
                                    Math.max(contentX, chip.x + chip.width - width)))
                            }
                            onWidthChanged: Qt.callLater(reveal)
                            Connections {
                                target: host
                                function onCatIndexChanged() { categoryStrip.reveal() }
                                function onFocusZoneChanged() { categoryStrip.reveal() }
                            }
                            Row {
                                id: categoryRow
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 10
                                Repeater {
                                    id: categoriesModel
                                    model: host.categories
                                    delegate: Rectangle {
                                        required property string modelData
                                        required property int index
                                        readonly property bool active: backend.activeCategory === modelData
                                        readonly property bool focused: host.focusZone === "categories" && host.catIndex === index
                                        implicitHeight: backend.tvMode ? 38 : 30
                                        implicitWidth: chipText.implicitWidth + 22
                                        radius: backend.tvMode ? 0 : 15
                                        color: active
                                               ? theme.accent
                                               : (chipMouse.containsMouse || focused ? theme.colors.selection : (theme.light ? "#CCFFFFFF" : "#88181822"))
                                        border.width: focused ? host.focusBorder : (active ? 0 : 1)
                                        border.color: focused ? (active && backend.tvMode ? theme.accentForeground : theme.accent) : theme.colors.selection
                                        scale: backend.tvMode ? 1 : (focused ? 1.06 : 1.0)
                                        Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }

                                        Label {
                                            id: chipText
                                            anchors.centerIn: parent
                                            text: modelData
                                            font.pixelSize: backend.tvMode ? 16 : 12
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
                            }
                        }


                        Label {
                            id: statusLabel
                            Layout.maximumWidth: host.width * 0.22
                            elide: Text.ElideRight
                            objectName: "statusLabel"
                            textFormat: Text.PlainText
                            text: backend.searching ? qsTr("Loading...") : qsTr("Showing cached videos")
                            visible: !compactHeader && (backend.searching || (host.hasResults && backend.searchError.length > 0))
                            font.pixelSize: backend.tvMode ? 16 : 12
                            opacity: 0.7
                        }
                    }

                    Item { visible: !browseRoot.gridHeader; Layout.fillHeight: true }

                    // Hero Video Metadata & Primary Play CTA
                    ColumnLayout {
                        visible: !browseRoot.gridHeader
                        Layout.fillWidth: true
                        Layout.maximumWidth: host.tvEmpty && !backend.searchError ? 320 : 660
                        Layout.alignment: host.tvEmpty ? Qt.AlignHCenter : Qt.AlignLeft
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
                                    if (!host.featuredVideo)
                                        return host.tvEmpty || backend.searchError.length ? "YouTube" : qsTr("Featured")
                                    const parts = []
                                    if (host.featuredVideo.channel) parts.push(host.featuredVideo.channel)
                                    if (host.featuredVideo.views) parts.push(host.featuredVideo.views)
                                    if (host.featuredVideo.duration) parts.push(host.featuredVideo.duration)
                                    return parts.join("  ·  ")
                                }
                                font.pixelSize: backend.tvMode ? 16 : 12
                                font.weight: Font.Medium
                                opacity: 0.85
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }

                        Label {
                            textFormat: Text.PlainText
                            text: host.featuredVideo ? host.featuredVideo.title
                                  : backend.searching ? qsTr("Loading...") : backend.searchError || qsTr("StreamHub")
                            font.pixelSize: backend.tvMode ? 30 : compactHeader ? 20 : 26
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
                                visible: !host.tvEmpty || !backend.searching
                                text: host.featuredVideo ? qsTr("▶  Play Now")
                                      : backend.tvMode && backend.searchRetryable ? qsTr("Retry")
                                      : backend.tvMode && backend.searchError.length ? qsTr("Search YouTube")
                                      : backend.searchError.length ? qsTr("Open YouTube in browser")
                                      : qsTr("▶  Browse Trending")
                                highlighted: true
                                background: Rectangle {
                                    implicitHeight: 42
                                    radius: backend.tvMode ? 0 : 21
                                    border.width: backend.tvMode && host.focusZone === "hero" ? host.focusBorder : 0
                                    border.color: theme.accent
                                    color: backend.tvMode && host.focusZone !== "hero" ? theme.colors.selection :
                                           heroPlayBtn.down ? Qt.darker(theme.accent, 1.12) : theme.accent
                                }
                                scale: backend.tvMode ? 1 : (host.focusZone === "hero" ? 1.06 : 1.0)
                                Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
                                contentItem: Label {
                                    text: heroPlayBtn.text
                                    font.pixelSize: backend.tvMode ? 17 : 13
                                    font.weight: Font.DemiBold
                                    color: backend.tvMode && host.focusZone !== "hero" ? theme.foreground : theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                                onClicked: host.activateHero()
                            }
                        }
                    }
                    Item { visible: host.tvEmpty && !backend.searching; Layout.fillHeight: true }
                }
            }

            // ── Continue Watching Shelf (shown when history exists) ─────
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                Layout.bottomMargin: 8
                spacing: 8
                visible: host.historyItems.length > 0

                RowLayout {
                    id: historyHeading
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4
                    spacing: 22
                    readonly property var selected: backend.tvMode && host.focusZone === "history"
                                                    ? host.historyItems[host.historyIndex] || null : null
                    Label {
                        text: qsTr("Continue Watching")
                        font.pixelSize: backend.tvMode ? 19 : 15
                        font.weight: Font.DemiBold
                        opacity: 0.9
                    }
                    Label {
                        objectName: "historyTitle"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: historyHeading.selected ? historyHeading.selected.title || "" : ""
                        textFormat: Text.PlainText
                        font.pixelSize: 18
                        color: theme.foreground
                        elide: Text.ElideRight
                    }
                    Label {
                        readonly property var video: historyHeading.selected
                        visible: !!video && video.position > 0 && host.width >= 760
                        text: video ? backend.formatTime(video.position || 0) +
                            (video.duration > 0 ? " / " + backend.formatTime(video.duration) : "") : ""
                        textFormat: Text.PlainText
                        font.pixelSize: 17
                        opacity: 0.82
                    }
                }

                ListView {
                    id: historyList
                    objectName: "historyList"
                    readonly property bool slim: backend.tvMode && host.height < 800
                    readonly property int tiles: Math.max(1, Math.round((width + spacing) / (slim ? 164 : 220)))
                    currentIndex: backend.tvMode ? host.historyIndex : -1
                    highlightMoveDuration: 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: backend.tvMode ? Math.round(((width + spacing) / tiles - spacing - 8) * 9 / 16) + 34 : 136
                    orientation: ListView.Horizontal
                    spacing: backend.tvMode ? 10 : 12
                    snapMode: backend.tvMode ? ListView.SnapToItem : ListView.NoSnap
                    clip: true
                    model: host.historyItems

                    delegate: Rectangle {
                        id: histCard
                        required property var modelData
                        required property int index
                        readonly property bool focused: host.focusZone === "history" && host.historyIndex === index
                        width: backend.tvMode ? Math.floor((historyList.width + historyList.spacing) / historyList.tiles) - historyList.spacing : 210
                        height: backend.tvMode ? historyList.height : 132
                        radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius, 10) : 8)
                        color: histMouse.containsMouse || focused ? (theme.colors.lighter_background || theme.colors.selection) : "transparent"
                        border.width: focused ? host.focusBorder : (histMouse.containsMouse ? 1 : 0)
                        border.color: theme.accent
                        scale: backend.tvMode ? 1 : (focused ? 1.04 : 1.0)
                        Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 4
                            spacing: 5

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: backend.tvMode ? Math.round((histCard.width - 8) * 9 / 16) : 96
                                radius: backend.tvMode ? 0 : 6
                                clip: true
                                color: theme.colors.selection

                                Thumbnail {
                                    anchors.fill: parent
                                    sourceSize.width: 320
                                    artwork: histCard.modelData.thumbnail || ""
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
                                        width: parent.width * Math.max(0, Math.min(1.0, histCard.modelData.progress || 0))
                                        color: theme.accent
                                    }
                                }
                            }

                            Label {
                                text: histCard.modelData.title || ""
                                textFormat: Text.PlainText
                                font.pixelSize: backend.tvMode ? 16 : 12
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
                Layout.leftMargin: host.compact ? 4 : 20
                Layout.rightMargin: host.compact ? 4 : 20
                Layout.bottomMargin: host.compact ? 4 : 12
                visible: !host.tvEmpty || backend.searching

                GridView {
                    id: resultsGrid
                    objectName: "resultsList"
                    anchors.fill: parent
                    clip: true
                    model: backend.results
                    function revealSelection() {
                        if (backend.tvMode && host.selectedIndex >= 0 && host.selectedIndex < count)
                            positionViewAtIndex(host.selectedIndex, GridView.Contain)
                    }
                    onWidthChanged: Qt.callLater(revealSelection)
                    onHeightChanged: Qt.callLater(revealSelection)
                    cellWidth: Math.floor(width / host.gridColumns(resultsGrid))
                    readonly property int rowsVisible: Math.max(1, Math.round(height / (98 + (cellWidth - 22) * 9 / 16)))
                    cellHeight: backend.tvMode ? Math.max(1, Math.floor(height / rowsVisible))
                                               : Math.round((cellWidth - 16) * 9 / 16) + 72
                    snapMode: backend.tvMode ? GridView.SnapToRow : GridView.NoSnap

                    delegate: Item {
                        id: cardRoot
                        required property var modelData
                        required property int index
                        width: resultsGrid.cellWidth
                        height: resultsGrid.cellHeight

                        readonly property bool active: host.focusZone === "grid" && index === host.selectedIndex
                        readonly property bool hovered: cardMouse.containsMouse

                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: backend.tvMode ? 5 : 8
                            radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius + 2, 12) : 10)
                            color: cardRoot.active || cardRoot.hovered
                                   ? (theme.colors.lighter_background || theme.colors.selection)
                                   : "transparent"
                            border.width: cardRoot.active ? host.focusBorder : (cardRoot.hovered ? 1 : 0)
                            border.color: cardRoot.active ? theme.accent : theme.colors.selection
                            scale: backend.tvMode ? 1 : (cardRoot.active ? 1.04 : (cardRoot.hovered ? 1.02 : 1.0))

                            Behavior on scale { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: backend.tvMode ? 4 : 6
                                spacing: backend.tvMode ? 4 : 8

                                // 16:9 Thumbnail
                                Rectangle {
                                    Layout.fillWidth: true
                                    objectName: "thumbnail" + cardRoot.index
                                    Layout.preferredHeight: backend.tvMode ? Math.round((cardRoot.width - 18) * 9 / 16) : Math.round(width * 9 / 16)
                                    Layout.maximumHeight: Layout.preferredHeight
                                    Layout.minimumHeight: Layout.preferredHeight
                                    radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius, 10) : 8)
                                    clip: true
                                    color: theme.colors.selection

                                    Thumbnail {
                                        id: thumbImg
                                        anchors.fill: parent
                                        sourceSize.width: backend.tvMode ? 384 : 512
                                        artwork: cardRoot.modelData.thumbnail || ""
                                    }

                                    Rectangle {
                                        anchors.fill: parent
                                        color: "#55000000"
                                        opacity: !backend.tvMode && (cardRoot.hovered || cardRoot.active) ? 1 : 0
                                        Behavior on opacity { NumberAnimation { duration: 120 } }

                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: 44
                                            height: 44
                                            radius: backend.tvMode ? 0 : 22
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
                                        radius: backend.tvMode ? 0 : 4
                                        implicitHeight: 20
                                        visible: durText.text.length > 0
                                        implicitWidth: durText.implicitWidth + 10
                                        color: cardRoot.modelData.duration === "LIVE" ? (theme.colors.red || theme.accent) : "#D9000000"

                                        Label {
                                            id: durText
                                            anchors.centerIn: parent
                                            text: cardRoot.modelData.duration || ""
                                            font.pixelSize: backend.tvMode ? 15 : 11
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
                                        visible: !backend.tvMode
                                        Layout.preferredWidth: 30
                                        Layout.preferredHeight: 30
                                        Layout.alignment: Qt.AlignTop
                                        radius: backend.tvMode ? 0 : 15
                                        color: theme.colors.selection
                                        Label {
                                            anchors.centerIn: parent
                                            text: (cardRoot.modelData.channel && cardRoot.modelData.channel.length > 0)
                                                  ? cardRoot.modelData.channel.charAt(0).toUpperCase()
                                                  : "Y"
                                            font.pixelSize: backend.tvMode ? 16 : 12
                                            font.bold: true
                                            color: theme.accent
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            id: cardTitle
                                            objectName: "cardTitle" + cardRoot.index
                                            readonly property bool compact: backend.tvMode && cardRoot.height - (cardRoot.width - 18) * 9 / 16 < 82
                                            text: cardRoot.modelData.title || ""
                                            textFormat: Text.PlainText
                                            font.pixelSize: backend.tvMode ? 16 : 13
                                            font.weight: Font.DemiBold
                                            maximumLineCount: compact && !cardRoot.active ? 1 : 2
                                            wrapMode: Text.WordWrap
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }

                                        Label {
                                            visible: !cardTitle.compact || cardTitle.lineCount < 2
                                            text: {
                                                const ch = cardRoot.modelData.channel || ""
                                                const vw = cardRoot.modelData.views || ""
                                                return (ch && vw) ? (ch + " · " + vw) : (ch || vw)
                                            }
                                            textFormat: Text.PlainText
                                            font.pixelSize: backend.tvMode ? 15 : 11
                                            opacity: 0.76
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }
                                    }
                                }
                                Item { visible: backend.tvMode; Layout.fillHeight: true }
                            }

                            MouseArea {
                                id: cardMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onEntered: if (!backend.tvMode) host.selectedIndex = cardRoot.index
                                onClicked: {
                                    host.focusZone = "grid"
                                    host.selectedIndex = cardRoot.index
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
                    model: visible ? 8 : 0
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
                                radius: backend.tvMode ? 0 : 8
                                color: theme.colors.selection
                                opacity: 0.42
                                SequentialAnimation on opacity {
                                    running: !backend.tvMode && !backend.playing && backend.searching && backend.results.length === 0
                                    loops: Animation.Infinite
                                    NumberAnimation { from: 0.28; to: 0.58; duration: 750; easing.type: Easing.InOutQuad }
                                    NumberAnimation { from: 0.58; to: 0.28; duration: 750; easing.type: Easing.InOutQuad }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 12
                                radius: backend.tvMode ? 0 : 6
                                color: theme.colors.selection
                                opacity: shimmerThumb.opacity
                            }
                            Rectangle {
                                Layout.preferredWidth: Math.round(parent.width * 0.55)
                                Layout.preferredHeight: 10
                                radius: backend.tvMode ? 0 : 5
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
                    font.pixelSize: backend.tvMode ? 18 : 14
                    opacity: backend.tvMode ? .8 : .55
                }
            }
        }
    }

    // Keep the two navigation layouts independent when a window rotates.
    // Changing both anchors and size on one item could leave it full-screen.
    Rectangle {
        id: phoneBar
        objectName: "compactNav"
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 56
        visible: host.compact && browseRoot.showNav
        color: theme.colors.lighter_background || theme.background
        RowLayout {
            anchors.fill: parent
            spacing: 0
            Repeater {
                model: phoneBar.visible ? [qsTr("Home"), qsTr("Search"), qsTr("Apps"), qsTr("Controls")] : []
                delegate: AbstractButton {
                    id: nav
                    required property string modelData
                    required property int index
                    objectName: index === 2 ? "compactApps" : "compactAction" + index
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    padding: 0
                    text: modelData
                    readonly property bool selected: index === 0 ? !host.typing && !backend.activeWebUrl.length
                        : index === 1 ? searchField.activeFocus : index === 2 ? host.servicesModal.visible : host.controlCenter.visible
                    background: Rectangle { color: nav.down || nav.hovered || nav.visualFocus ? theme.colors.selection : "transparent" }
                    contentItem: Label {
                        objectName: "caption-" + nav.objectName
                        text: nav.text
                        font.pixelSize: 13
                        font.weight: nav.selected ? Font.Bold : Font.Medium
                        color: nav.selected ? theme.accent : theme.foreground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }
                    onClicked: {
                        if (index === 2) host.servicesModal.open()
                        else if (index === 3) host.openControlCenter()
                        else {
                            backend.closeWebService()
                            if (index === 1) host.openSearch()
                            else browseRoot.forceActiveFocus()
                        }
                    }
                }
            }
        }
    }
    Rectangle {
        id: navRail
        objectName: "hubRail"
        z: 20
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        width: 72
        visible: !host.compact && browseRoot.showNav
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
            readonly property bool shortRail: height < 550
            id: railLayout
            anchors.topMargin: backend.tvMode ? 10 : 16
            anchors.bottomMargin: anchors.topMargin
            spacing: shortRail ? 4 : 8

            // Search button
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 48
                Layout.preferredHeight: railLayout.shortRail ? 36 : 44
                radius: backend.tvMode ? 0 : (Math.min(12, theme.radius > 0 ? theme.radius : 10))
                color: navSearchMouse.containsMouse || searchField.activeFocus ? theme.colors.selection : "transparent"
                readonly property bool chosen: backend.tvMode && host.focusZone === "rail" && host.railIndex === -1
                border.width: chosen ? host.focusBorder : 0
                border.color: theme.accent
                ToolTip.visible: navSearchMouse.containsMouse || (chosen && !host.typing)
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
                        host.openSearch()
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

            // Keep the fixed actions available even with every provider enabled.
            Flickable {
                id: serviceScroll
                Layout.fillWidth: true
                Layout.preferredHeight: serviceColumn.implicitHeight
                Layout.maximumHeight: Math.max(46, railLayout.height - (railLayout.shortRail ? 172 : 226))
                contentHeight: serviceColumn.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                function reveal() {
                    const target = serviceRepeater.itemAt(host.railIndex)
                    if (!target || !backend.tvMode || host.focusZone !== "rail") return
                    contentY = Math.max(0, Math.min(target.y, Math.max(contentY, target.y + target.height - height)))
                }
                onHeightChanged: Qt.callLater(reveal)
                Connections {
                    target: host
                    function onRailIndexChanged() { serviceScroll.reveal() }
                    function onFocusZoneChanged() { serviceScroll.reveal() }
                }
                ColumnLayout {
                    id: serviceColumn
                    width: serviceScroll.width
                    spacing: railLayout.spacing
                    Repeater {
                        id: serviceRepeater
                        model: navRail.visible ? backend.services : []
                        delegate: Rectangle {
                            id: svcBtn
                            required property var modelData
                            required property int index
                            readonly property bool active: backend.activeServiceId === modelData.id
                            readonly property bool focused: host.focusZone === "rail" && host.railIndex === index
                            Layout.alignment: Qt.AlignHCenter
                            Layout.preferredWidth: 50
                            Layout.preferredHeight: railLayout.shortRail ? 40 : 46
                            radius: backend.tvMode ? 0 : (Math.min(12, theme.radius > 0 ? theme.radius : 10))
                            color: active || focused || svcMouse.containsMouse ? theme.colors.selection : "transparent"
                            border.width: focused ? host.focusBorder : 0
                            border.color: theme.accent
                            scale: backend.tvMode ? 1 : (focused ? 1.08 : 1.0)
                            Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
                            ToolTip.visible: svcMouse.containsMouse || (backend.tvMode && focused && !host.typing)
                            ToolTip.text: backend.tvMode && modelData.id === "youtube" ? qsTr("Open YouTube in browser") : modelData.name

                            Rectangle {
                                visible: svcBtn.active
                                anchors.left: parent.left
                                anchors.leftMargin: -11
                                anchors.verticalCenter: parent.verticalCenter
                                width: 4
                                height: 24
                                radius: backend.tvMode ? 0 : 2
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
                                radius: backend.tvMode ? 0 : 7
                                visible: !(svcBtn.modelData.icon && svcBtn.modelData.icon.length > 0)
                                color: svcBtn.active ? theme.accent : "transparent"
                                border.width: svcBtn.active ? 0 : 1
                                border.color: svcMouse.containsMouse ? theme.accent : theme.colors.selection
                                Label {
                                    anchors.centerIn: parent
                                    text: svcBtn.modelData.badge || "?"
                                    font.pixelSize: backend.tvMode ? 15 : 11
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
                                        host.activateService(svcBtn.modelData.id)
                                }
                            }
                        }
                    }
                }
            }
            Item { Layout.fillHeight: true }

            // tvOS Control Center (Audio Output & Makase Modes) button
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 44
                Layout.preferredHeight: railLayout.shortRail ? 36 : 44
                radius: backend.tvMode ? 0 : (Math.min(10, theme.radius > 0 ? theme.radius : 8))
                color: navCcMouse.containsMouse || host.controlCenter.opened ? theme.colors.selection : "transparent"
                readonly property bool chosen: backend.tvMode && host.focusZone === "rail" && host.railIndex === backend.services.length
                border.width: chosen ? host.focusBorder : 0
                border.color: theme.accent
                ToolTip.visible: navCcMouse.containsMouse || (chosen && !host.typing)
                ToolTip.text: qsTr("Control Center")

                Image {
                    anchors.centerIn: parent
                    width: 20
                    height: 20
                    source: backend.themedIcon("qrc:/icons/ui/sliders.svg", host.controlCenter.opened ? theme.accent : theme.foreground)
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
                    onClicked: host.openControlCenter()
                }
            }

            // Manage Services & Accounts (+) button
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 44
                Layout.preferredHeight: railLayout.shortRail ? 36 : 44
                radius: backend.tvMode ? 0 : (Math.min(10, theme.radius > 0 ? theme.radius : 8))
                color: navAddMouse.containsMouse || host.servicesModal.opened ? theme.colors.selection : "transparent"
                readonly property bool chosen: backend.tvMode && host.focusZone === "rail" && host.railIndex === backend.services.length + 1
                border.width: chosen ? host.focusBorder : 0
                border.color: theme.accent
                ToolTip.visible: navAddMouse.containsMouse || (chosen && !host.typing)
                objectName: "manageApps"
                ToolTip.text: qsTr("Apps & accounts")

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
                    onClicked: host.servicesModal.open()
                }
            }

            // Shortcuts (?) button
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 44
                Layout.preferredHeight: railLayout.shortRail ? 36 : 44
                radius: backend.tvMode ? 0 : (Math.min(10, theme.radius > 0 ? theme.radius : 8))
                color: navHelpMouse.containsMouse ? theme.colors.selection : "transparent"
                readonly property bool chosen: backend.tvMode && host.focusZone === "rail" && host.railIndex === backend.services.length + 2
                border.width: chosen ? host.focusBorder : 0
                border.color: theme.accent
                ToolTip.visible: navHelpMouse.containsMouse || (chosen && !host.typing)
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
                    onClicked: host.appHelp.open()
                }
            }
        }
    }
}
