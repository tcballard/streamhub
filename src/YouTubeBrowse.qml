import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The native launcher uses the same history, results and player as the hub.
// Only visible rows create delegates. A rotating screen never rebuilds the player.
Item {
    id: feed
    objectName: "youtubeBrowse"
    required property var host
    readonly property alias searchBox: query
    readonly property alias grid: results
    readonly property bool tv: backend.tvMode
    readonly property bool narrow: width < 560
    readonly property bool low: height < 460
    readonly property int outer: tv ? 28 : narrow ? 14 : width < 980 ? 20 : 28
    readonly property int gap: tv ? 16 : narrow ? 12 : 18
    readonly property int barHeight: tv ? 50 : 44
    readonly property string zone: host.focusZone
    readonly property bool hasResume: !submitted && host.historyItems.length > 0
    readonly property bool failed: !!backend.searchError && !backend.searching
    readonly property bool noItems: !backend.results.length
    readonly property bool showWeb: failed && noItems
    readonly property string homeCategory: backend.cookieBrowser ? "Home" : "Trending"
    readonly property string submitted: backend.submittedQuery
    readonly property int shelfCount: Math.max(1, Math.round((width - 2 * outer + gap) / (narrow ? 150 : tv ? 205 : 216)))
    readonly property int shelfWidth: Math.max(1, Math.floor((width - 2 * outer + gap) / shelfCount) - gap)
    readonly property int shelfHeight: hasResume ? Math.round(shelfWidth * 9 / 16) + (tv ? 86 : 78) : 0
    readonly property int statusHeight: !noItems && (failed || backend.searching) ? 38 : 0
    LayoutMirroring.enabled: host.rightToLeft
    LayoutMirroring.childrenInherit: true

    function categoryName(category) {
        switch (category) {
        case "Home": return qsTr("Home")
        case "Trending": return qsTr("Trending")
        case "Tech": return qsTr("Tech")
        case "Music": return qsTr("Music")
        case "Gaming": return qsTr("Gaming")
        case "News": return qsTr("News")
        case "Science": return qsTr("Science")
        case "Subscriptions": return qsTr("Subscriptions")
        case "Watch Later": return qsTr("Watch Later")
        default: return category
        }
    }
    function leaveEditor() {
        if (query.activeFocus) {
            query.focus = false
            Qt.inputMethod.hide()
            feed.forceActiveFocus()
        }
    }
    function submit(text) {
        const value = text.trim()
        if (!value) return
        query.text = value
        leaveEditor()
        host.focusZone = "hero"
        backend.searchYouTube(value)
        results.positionViewAtBeginning()
    }
    function category(index) {
        leaveEditor()
        host.catIndex = Math.max(0, Math.min(host.categories.length - 1, index))
        query.text = ""
        backend.loadCategory(host.categories[host.catIndex])
        host.focusZone = noItems ? "hero" : "grid"
        results.positionViewAtBeginning()
    }
    function firstRow() {
        host.focusZone = hasResume ? "history" : noItems ? "hero" : "grid"
        if (hasResume) results.positionViewAtBeginning()
        else if (!noItems) results.revealSelection()
    }
    function back() {
        if (submitted) { category(host.catIndex); return }
        if (host.visibility === Window.FullScreen && !tv && !host.touchMode) {
            host.visibility = Window.Windowed
            return
        }
        if (tv || host.touchMode) host.close()
        else { query.text = ""; results.positionViewAtBeginning(); host.selectedIndex = noItems ? -1 : 0 }
    }
    function activate() {
        if (zone === "search") { host.openSearch(); return }
        if (zone === "options") { host.openControlCenter(); return }
        if (zone === "categories") { category(host.catIndex); return }
        if (zone === "web") { backend.launchYouTubeWeb(); return }
        if (zone === "history" && hasResume) {
            const video = host.historyItems[host.historyIndex]
            if (video) backend.playVideo(video.url, video.title, video.channel || "", video.thumbnail || "", video.position || 0)
            return
        }
        if (!noItems) { host.playSelected(); return }
        if (backend.searching) return
        if (backend.searchRetryable) backend.retrySearch()
        else if (submitted) host.openSearch()
        else category(host.categories.indexOf("Trending"))
    }
    function move(key) {
        const dx = (key === Qt.Key_Left ? -1 : key === Qt.Key_Right ? 1 : 0) * (host.rightToLeft ? -1 : 1)
        const dy = key === Qt.Key_Up ? -1 : key === Qt.Key_Down ? 1 : 0
        if (zone === "options" || zone === "search") {
            if (dx) host.focusZone = dx > 0 ? "options" : "search"
            else if (dy > 0) host.focusZone = "categories"
        } else if (zone === "categories") {
            if (dy < 0) host.focusZone = "search"
            else if (dy > 0) firstRow()
            else host.catIndex = Math.max(0, Math.min(host.categories.length - 1, host.catIndex + dx))
        } else if (zone === "history" && hasResume) {
            if (dy < 0) host.focusZone = "categories"
            else if (dy > 0) {
                host.focusZone = noItems ? "hero" : "grid"
                if (!noItems) results.revealSelection()
            } else {
                host.historyIndex = Math.max(0, Math.min(host.historyItems.length - 1, host.historyIndex + dx))
            }
        } else if (noItems) {
            if (dy < 0) {
                host.focusZone = hasResume ? "history" : "categories"
                results.positionViewAtBeginning()
            } else if (dx && showWeb) host.focusZone = dx > 0 ? "web" : "hero"
        } else {
            const i = host.selectedIndex
            const cols = results.columns
            if (dy < 0 && i < cols) {
                host.focusZone = hasResume ? "history" : "categories"
                results.positionViewAtBeginning()
                return
            }
            if ((dx > 0 && i % cols === cols - 1) || (dx < 0 && i % cols === 0)) return
            if (dy > 0 && Math.floor(i / cols + 1) * cols >= results.count) return
            host.selectedIndex = Math.max(0, Math.min(results.count - 1, i + dx + dy * cols))
            host.focusZone = "grid"
            results.revealSelection()
        }
    }
    onHasResumeChanged: if (!hasResume && zone === "history") host.focusZone = noItems ? "hero" : "grid"
    onShowWebChanged: if (!showWeb && zone === "web") host.focusZone = noItems ? "hero" : "grid"
    Component.onCompleted: {
        if (backend.activeCategory) host.catIndex = Math.max(0, host.categories.indexOf(backend.activeCategory))
        if (zone === "rail" || (zone === "history" && !hasResume)) host.focusZone = noItems ? "hero" : "grid"
    }

    RowLayout {
        id: toolbar
        anchors { top: parent.top; left: parent.left; right: parent.right; leftMargin: feed.outer; rightMargin: feed.outer; topMargin: feed.low ? 4 : feed.tv ? 18 : 12 }
        height: feed.barHeight
        spacing: feed.narrow ? 8 : 16

        RowLayout {
            spacing: 9
            Layout.preferredHeight: feed.barHeight
            Image {
                source: "qrc:/icons/youtube.svg"
                sourceSize.width: 96
                Layout.preferredWidth: feed.narrow ? 34 : feed.tv ? 45 : 39
                Layout.preferredHeight: Layout.preferredWidth * 0.71
                fillMode: Image.PreserveAspectFit
            }
            Label {
                visible: !feed.narrow
                text: "YouTube"
                color: theme.foreground
                font.pixelSize: feed.tv ? 26 : 23
                font.bold: true
                font.letterSpacing: -0.9
            }
            TapHandler { onTapped: feed.category(0) }
        }
        Item { Layout.fillWidth: true; visible: !feed.narrow }
        Rectangle {
            Layout.fillWidth: feed.narrow
            Layout.preferredWidth: Math.min(580, feed.width * 0.50)
            Layout.minimumWidth: 68
            Layout.preferredHeight: feed.barHeight
            color: theme.colors.lighter_background || theme.background
            border.width: query.activeFocus || feed.zone === "search" ? feed.tv ? 3 : 2 : 1
            border.color: query.activeFocus || feed.zone === "search" ? theme.accent : theme.colors.selection
            radius: feed.tv ? 0 : Math.min(4, theme.radius)
            TextField {
                id: query
                objectName: "searchField"
                anchors { fill: parent; rightMargin: feed.barHeight; leftMargin: 9 }
                verticalAlignment: TextInput.AlignVCenter
                visible: !feed.tv
                background: null
                font.pixelSize: 16
                maximumLength: 192
                selectByMouse: true
                color: theme.foreground
                // The surrounding rectangle owns the focus border. Material's
                // floating placeholder would overlap it on focus and after entry.
                padding: 0
                leftPadding: 4
                rightPadding: 4
                Accessible.name: qsTr("Search YouTube")
                inputMethodHints: Qt.ImhNoPredictiveText
                onAccepted: feed.submit(text)
            }
            Label {
                objectName: "searchHint"
                visible: feed.tv || (!query.length && !query.inputMethodComposing)
                anchors {
                    left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                    leftMargin: feed.tv ? 18 : 17; rightMargin: feed.barHeight
                }
                font.pixelSize: feed.tv ? 19 : query.font.pixelSize
                color: theme.foreground
                textFormat: Text.PlainText
                text: query.text || (!feed.tv && query.width < 160 ? qsTr("Search") : qsTr("Search YouTube"))
                elide: Text.ElideRight
                opacity: query.text ? 1 : 0.78
            }
            Item {
                objectName: "submitSearch"
                anchors.right: parent.right
                width: feed.barHeight
                height: width
                Image {
                    anchors.centerIn: parent
                    source: backend.themedIcon("qrc:/icons/ui/search.svg", theme.foreground)
                    width: 22; height: 22; sourceSize.width: 44
                }
                TapHandler {
                    enabled: !feed.tv
                    onTapped: if (query.text.trim()) feed.submit(query.text); else feed.host.openSearch()
                }
            }
            TapHandler { enabled: feed.tv; onTapped: feed.host.openSearch() }
        }
        Item { Layout.fillWidth: true; visible: !feed.narrow }
        Rectangle {
            objectName: "youtubeOptions"
            Layout.preferredWidth: feed.barHeight
            Layout.preferredHeight: feed.barHeight
            color: feed.zone === "options" || hover.hovered ? theme.colors.selection : "transparent"
            border.width: feed.zone === "options" ? feed.host.focusBorder : 0
            border.color: theme.accent
            Image {
                anchors.centerIn: parent
                source: backend.themedIcon("qrc:/icons/ui/sliders.svg", theme.foreground)
                width: 24; height: 24; sourceSize.width: 48
            }
            HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: { feed.leaveEditor(); feed.host.openControlCenter() } }
        }
    }

    ListView {
        id: tabs
        objectName: "categoryTabs"
        anchors { top: toolbar.bottom; left: parent.left; right: parent.right; leftMargin: feed.outer; rightMargin: feed.outer; topMargin: feed.low ? 2 : 10 }
        height: feed.tv ? 45 : 44
        orientation: ListView.Horizontal
        clip: true
        spacing: feed.tv ? 18 : feed.narrow ? 8 : 12
        model: feed.host.categories
        // Size a phone page in whole tabs, including translated labels.
        // Swiping reveals the remaining categories without resting on half a word.
        FontMetrics { id: tabMetrics; font.pixelSize: feed.tv ? 18 : 15; font.bold: true }
        readonly property int slots: {
            if (!feed.narrow) return 0
            let longest = 68
            for (const name of feed.host.categories)
                longest = Math.max(longest, Math.ceil(tabMetrics.advanceWidth(feed.categoryName(name))) + 12)
            return Math.max(1, Math.min(count, Math.floor((width + spacing) / (longest + spacing))))
        }
        snapMode: feed.narrow ? ListView.SnapToItem : ListView.NoSnap
        currentIndex: feed.host.catIndex
        highlightMoveDuration: 0
        boundsBehavior: Flickable.StopAtBounds
        delegate: Rectangle {
            id: tab
            required property int index
            required property string modelData
            readonly property bool chosen: feed.zone === "categories" && feed.host.catIndex === index
            readonly property bool selected: !feed.submitted && (backend.activeCategory || feed.homeCategory) === modelData
            objectName: "category" + index
            width: tabs.slots ? Math.floor((tabs.width + tabs.spacing) / tabs.slots) - tabs.spacing
                              : Math.ceil(tabMetrics.advanceWidth(categoryTitle.text)) + (feed.tv ? 24 : 18)
            height: tabs.height
            color: chosen ? theme.accent : hovered.hovered ? theme.colors.selection : "transparent"
            Label {
                id: categoryTitle
                anchors.fill: parent
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                text: feed.categoryName(tab.modelData)
                font.pixelSize: feed.tv ? 18 : 15
                font.bold: tab.selected
                color: tab.chosen ? theme.accentForeground : tab.selected ? theme.accent : theme.foreground
            }
            Rectangle {
                visible: tab.selected && !tab.chosen
                anchors.bottom: parent.bottom
                width: parent.width
                height: feed.tv ? 3 : 2
                color: theme.accent
            }
            HoverHandler { id: hovered; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: feed.category(tab.index) }
        }
    }

    // The thin status line also separates the navigation from the first row.
    Rectangle {
        anchors { top: tabs.bottom; left: tabs.left; right: tabs.right }
        height: backend.searching ? 2 : 1
        color: backend.searching ? theme.accent : theme.colors.selection
    }
    GridView {
        id: results
        objectName: "resultsList"
        anchors { left: parent.left; right: parent.right; top: tabs.bottom; bottom: parent.bottom
            leftMargin: feed.outer - feed.gap / 2; rightMargin: feed.outer - feed.gap / 2
            topMargin: feed.low ? 5 : feed.tv ? 13 : 10; bottomMargin: feed.tv ? 10 : 0 }
        readonly property int columns: Math.max(1, Math.min(8, Math.floor(width / (feed.tv ? 306 : feed.narrow ? 300 : 267))))
        cellWidth: Math.floor(width / columns)
        cellHeight: Math.round((cellWidth - feed.gap) * 9 / 16) + (feed.tv ? 86 : 78)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        currentIndex: -1
        model: backend.results
        cacheBuffer: feed.tv || backend.formFactor === "phone" ? 0 : Math.round(cellHeight / 2)
        reuseItems: true
        function revealSelection() {
            if (feed.zone === "history" || (feed.zone === "grid" && feed.host.selectedIndex < columns &&
                feed.shelfHeight + cellHeight + feed.statusHeight <= height)) positionViewAtBeginning()
            else if (feed.zone === "grid" && feed.host.selectedIndex >= 0 && feed.host.selectedIndex < count)
                positionViewAtIndex(feed.host.selectedIndex, feed.host.selectedIndex < columns ? GridView.Beginning : GridView.Contain)
            else if (feed.zone === "hero" || feed.zone === "web") positionViewAtEnd()
        }
        onWidthChanged: Qt.callLater(revealSelection)
        onHeightChanged: Qt.callLater(revealSelection)
        header: Item {
            width: results.width
            height: feed.shelfHeight + feed.statusHeight +
                (feed.noItems ? Math.max(160, results.height - feed.shelfHeight) : 0)
            RowLayout {
                id: shelfHeading
                anchors { left: parent.left; right: parent.right; margins: feed.gap/2 }
                height: feed.tv ? 38 : 34
                spacing: 16
                visible: feed.hasResume
                Label {
                    font.pixelSize: feed.tv ? 19 : 16
                    font.bold: true
                    text: qsTr("Continue Watching")
                    color: theme.foreground
                }
                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.pixelSize: 17
                    color: theme.foreground
                    textFormat: Text.PlainText
                    text: feed.tv && feed.zone === "history" ? (feed.host.historyItems[feed.host.historyIndex]?.title || "") : ""
                }
            }
            GridView {
                id: shelf
                objectName: "historyList"
                visible: feed.hasResume
                anchors { left: parent.left; right: parent.right; top: shelfHeading.bottom }
                height: Math.max(0, feed.shelfHeight - shelfHeading.height - 8)
                model: visible ? feed.host.historyItems : []
                // One row of uniform cells avoids estimating the scroll origin
                // from delegates whose widths are changing during rotation.
                flow: GridView.FlowTopToBottom
                cellWidth: feed.shelfWidth + feed.gap
                cellHeight: Math.max(1, height)
                boundsBehavior: Flickable.StopAtBounds
                currentIndex: -1
                readonly property int selected: feed.host.historyIndex
                function reveal() {
                    if (!visible || width <= 0 || selected < 0 || selected >= count) return
                    forceLayout()
                    positionViewAtIndex(selected, selected === 0 ? GridView.Beginning : GridView.Contain)
                }
                readonly property bool focusedRow: feed.zone === "history"
                onFocusedRowChanged: if (focusedRow) Qt.callLater(reveal)
                onSelectedChanged: Qt.callLater(reveal)
                onWidthChanged: Qt.callLater(reveal)
                onCountChanged: Qt.callLater(reveal)
                onEffectiveLayoutDirectionChanged: Qt.callLater(reveal)
                Component.onCompleted: Qt.callLater(reveal)
                cacheBuffer: 0
                clip: true
                delegate: Item {
                    id: resumeCell
                    required property int index
                    required property var modelData
                    width: shelf.cellWidth
                    height: shelf.cellHeight
                    Tile {
                        small: true
                        index: resumeCell.index
                        modelData: resumeCell.modelData
                        x: feed.gap / 2
                        width: feed.shelfWidth
                        height: parent.height
                    }
                }
            }
            Label {
                visible: feed.statusHeight > 0
                y: feed.shelfHeight
                x: feed.gap / 2
                width: parent.width - feed.gap
                height: feed.statusHeight
                verticalAlignment: Text.AlignVCenter
                text: backend.searching ? qsTr("Loading...") : qsTr("Showing cached videos")
                color: theme.foreground
                font.pixelSize: feed.tv ? 17 : 15
            }
            ColumnLayout {
                visible: feed.noItems
                x: feed.gap / 2
                y: feed.shelfHeight + Math.max(0, (parent.height - feed.shelfHeight - implicitHeight) / 2)
                width: parent.width - feed.gap
                spacing: 14
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: backend.searching ? qsTr("Loading...") : backend.searchError || qsTr("Search YouTube")
                    textFormat: Text.PlainText
                    color: theme.foreground
                    font.pixelSize: feed.tv ? 24 : feed.narrow ? 17 : 21
                    font.weight: Font.DemiBold
                    maximumLineCount: 2
                    wrapMode: Text.Wrap
                    elide: Text.ElideRight
                }
                Flow {
                    visible: !backend.searching
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width, mainAction.width + (webAction.visible ? webAction.width + spacing : 0))
                    spacing: 10
                    FeedAction {
                        id: mainAction
                        objectName: "feedAction"
                        title: backend.searchRetryable ? qsTr("Retry") : feed.submitted ? qsTr("Search") : qsTr("Trending")
                        targetZone: "hero"
                    }
                    FeedAction {
                        id: webAction
                        visible: feed.showWeb
                        objectName: "openWeb"
                        title: qsTr("Open YouTube in browser")
                        targetZone: "web"
                    }
                }
            }
        }
        delegate: Tile {
            width: results.cellWidth
            height: results.cellHeight
        }
    }

    component FeedAction: Rectangle {
        id: action
        required property string title
        required property string targetZone
        readonly property bool selected: feed.zone === targetZone
        width: Math.min(feed.width - 2 * feed.outer, label.implicitWidth + 32)
        height: feed.tv ? 50 : 44
        color: selected ? theme.accent : theme.colors.selection
        Label {
            id: label
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width - 16)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            font.pixelSize: feed.tv ? 18 : 15
            font.bold: true
            text: action.title
            color: action.selected ? theme.accentForeground : theme.foreground
        }
        TapHandler {
            onTapped: { feed.leaveEditor(); feed.host.focusZone = action.targetZone; feed.activate() }
        }
    }

    component Tile: Item {
        id: tile
        required property int index
        required property var modelData
        property bool small: false
        property bool pooled: false
        GridView.onPooled: pooled = true
        GridView.onReused: pooled = false
        readonly property int gutter: small ? 0 : feed.gap / 2
        readonly property bool current: !query.activeFocus && (small ? feed.zone === "history" && feed.host.historyIndex === index
                                              : feed.zone === "grid" && feed.host.selectedIndex === index)
        readonly property int inset: small ? 3 : 0
        objectName: (small ? "resumeTile" : "videoTile") + index
        Rectangle {
            anchors.fill: parent
            anchors.margins: tile.small ? 0 : tile.gutter - 4
            border.color: theme.accent
            border.width: tile.current ? (feed.tv ? 3 : 2) : 0
            color: tile.current || pointer.hovered ? theme.colors.selection : "transparent"
        }
        Rectangle {
            id: art
            x: tile.gutter + tile.inset
            y: tile.gutter + tile.inset
            width: parent.width - 2 * x
            height: Math.round(width * 9 / 16)
            color: theme.colors.lighter_background || theme.colors.selection
            clip: true
            Thumbnail {
                id: thumbnail
                objectName: (tile.small ? "historyThumbnail" : "thumbnail") + tile.index
                anchors.fill: parent
                sourceSize.width: tile.small ? 240 : feed.tv ? 320 : Math.min(512, Math.ceil(art.width * Screen.devicePixelRatio / 64) * 64)
                artwork: tile.pooled ? "" : tile.modelData.thumbnail || ""
            }
            Image {
                anchors.centerIn: parent
                visible: thumbnail.status !== Image.Ready
                width: 30; height: 30; sourceSize.width: 60
                source: visible ? "qrc:/icons/ui/play.svg" : ""
                opacity: 0.45
            }
            Label {
                visible: !tile.small && !!tile.modelData.duration
                anchors { right: parent.right; bottom: parent.bottom; margins: 6 }
                text: String(tile.modelData.duration || "")
                textFormat: Text.PlainText
                font.pixelSize: feed.tv ? 15 : 13
                font.bold: true
                color: "white"
                background: Rectangle { color: "#d9000000" }
                leftPadding: 5; rightPadding: 5; topPadding: 2; bottomPadding: 2
            }
            Rectangle {
                visible: tile.small
                anchors.bottom: parent.bottom
                width: parent.width
                height: 4
                color: "#80000000"
                Rectangle {
                    width: parent.width * Math.max(0, Math.min(1, tile.modelData.progress || 0))
                    height: parent.height
                    color: theme.accent
                }
            }
        }
        Label {
            id: title
            anchors { left: art.left; right: art.right; top: art.bottom; topMargin: tile.small ? 4 : 6 }
            text: tile.modelData.title || ""
            textFormat: Text.PlainText
            font.pixelSize: feed.tv ? tile.small ? 16 : 18 : tile.small ? 13 : 15
            font.weight: Font.DemiBold
            color: theme.foreground
            elide: Text.ElideRight
            maximumLineCount: tile.small ? 1 : 2
            wrapMode: Text.Wrap
        }
        Label {
            anchors { left: art.left; right: art.right; top: title.bottom; topMargin: 3 }
            visible: !tile.small && (title.lineCount === 1 || y + implicitHeight <= tile.height - tile.gutter)
            textFormat: Text.PlainText
            text: [tile.modelData.channel, tile.modelData.views].filter(Boolean).join("  ·  ")
            color: theme.foreground
            opacity: 0.72
            font.pixelSize: feed.tv ? 16 : 13
            elide: Text.ElideRight
        }
        HoverHandler { id: pointer; cursorShape: Qt.PointingHandCursor }
        TapHandler {
            gesturePolicy: TapHandler.DragThreshold
            onTapped: {
                feed.leaveEditor()
                if (tile.small) feed.host.historyIndex = tile.index
                else feed.host.selectedIndex = tile.index
                feed.host.focusZone = tile.small ? "history" : "grid"
                feed.activate()
            }
        }
    }
}
