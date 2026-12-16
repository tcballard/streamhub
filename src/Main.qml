import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import OmarchyStreaming 1.0

ApplicationWindow {
    id: win
    // Set the initial size from a constant. Rebinding it to the current
    // provider would undo the user's resize or compositor tile on switch.
    width: backend.formFactor === "phone" ? 375 : backend.formFactor === "tablet" ? 768 : 1280
    height: backend.formFactor === "phone" ? 667 : backend.formFactor === "tablet" ? 1024 : 760
    minimumWidth: standalone || backend.formFactor === "phone" ? 280 : 360
    minimumHeight: standalone || backend.formFactor === "phone" ? 240 : 420
    visible: true
    visibility: backend.tvMode ? Window.FullScreen : Window.AutomaticVisibility
    readonly property bool standalone: backend.youtubeMode
    readonly property bool touchMode: !backend.tvMode && (backend.formFactor === "phone" || backend.formFactor === "tablet" || width < 890)
    title: standalone ? "YouTube" : "StreamHub"
    color: theme.background

    font.family: backend.tvMode ? "monospace" : Qt.application.font.family
    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property int focusBorder: backend.tvMode ? 3 : 2
    readonly property bool hasResults: backend.results.length > 0
    readonly property bool tvEmpty: backend.tvMode && !hasResults
    // The result already includes the title and playback action. Leave room
    // for a complete focused row below Continue Watching on short displays.
    readonly property bool tvGrid: backend.tvMode && hasResults
    onTvGridChanged: if (tvGrid && focusZone === "hero") focusZone = "grid"
    function openSearch() {
        if (!searchField) return
        if (backend.tvMode) {
            tvSearch.query = searchField.text
            tvSearch.open()
        } else {
            searchField.forceActiveFocus()
            searchField.selectAll()
        }
    }
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool compact: !backend.tvMode && (win.width < 640 || backend.formFactor === "phone")
    readonly property bool typing: transport.opened || help.visible || tvSearch.visible || (searchField && searchField.activeFocus) || backend.activeWebUrl.length > 0 || servicesModal.visible || controlCenter.visible
    property string focusZone: hasResults ? "grid" : "hero"
    property string railReturn: "grid"
    function enterRail() {
        railReturn = focusZone
        focusZone = "rail"
    }
    function leaveRail() {
        focusZone = railReturn === "history" && historyItems.length ? "history" :
                    railReturn === "categories" ? "categories" : hasResults ? "grid" : "hero"
        if (focusZone === "grid" && selectedIndex < 0) selectedIndex = 0
    }
    property int compactIndex: 0
    function activateCompact(index) {
        compactIndex = index
        if (index === 2) servicesModal.open()
        else if (index === 3) openControlCenter()
        else {
            backend.closeWebService()
            if (index === 1) openSearch()
            else {
                focusZone = hasResults ? "grid" : "hero"
                browseRoot.item.forceActiveFocus()
            }
        }
    }
    property int railIndex: 0
    // Keep the selected provider or fixed action when the manager reloads
    // preferences, including edits made by another process.
    property var railIds: []
    function syncRail() {
        const ids = backend.services.map(s => s.id)
        if (railIds.length && railIndex >= 0) {
            if (railIndex >= railIds.length) railIndex += ids.length - railIds.length
            else {
                const index = ids.indexOf(railIds[railIndex])
                railIndex = index >= 0 ? index : Math.min(railIndex, ids.length - 1)
            }
        }
        railIds = ids
    }
    Component.onCompleted: syncRail()
    property int catIndex: 0
    property int historyIndex: 0
    // Keep completed plays in the user's history, but offer only unfinished
    // videos on the TV shelf. Preserve entries from older profiles without a duration.
    readonly property var historyItems: (backend.tvMode || standalone) ? backend.history.filter(item =>
        !(item.duration > 0) || (item.position >= 5 && item.position < item.duration * .95
                                && item.duration - item.position >= 5)) : backend.history
    onHistoryItemsChanged: {
        if (!backend.tvMode && !standalone) return
        const current = focusZone === "history" && backend.playing
            ? historyItems.findIndex(item => item.url === backend.currentUrl) : -1
        historyIndex = current >= 0 ? current : Math.max(0, Math.min(historyIndex, historyItems.length - 1))
        if (!historyItems.length && focusZone === "history") focusZone = hasResults ? "grid" : "hero"
    }
    property int selectedIndex: hasResults ? 0 : -1
    property bool cursorHidden: false
    property bool osdVisible: true
    property bool webFullscreen: false
    property double lastSponsorSkipEnd: -1
    property bool muted: false
    property real savedVolume: 100
    property bool resumeApplied: false
    readonly property bool playbackFailed: backend.streamError.length > 0 || playerErrorText.length > 0
    property bool secondaryAction: false
    readonly property bool watchAvailable: playbackFailed && backend.youtubeVideo &&
                                           (backend.watchInBrowser || backend.hasWebPlayer())
    property bool watchFocused: false
    onWatchAvailableChanged: if (!watchAvailable) watchFocused = false
    onPlaybackFailedChanged: {
        watchFocused = false
        if (playbackFailed) {
            secondaryAction = backend.streamRefused
            transport.dismiss()
        }
    }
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

    Binding {
        target: backend
        property: "searchActive"
        value: tvSearch.opened && win.active && !backend.playing
    }
    Connections {
        target: backend
        function onServicesChanged() { win.syncRail() }
        function onRemoteEditing(active) {
            tvSearch.remoteEditing = active && backend.searchActive
        }
        function onRemoteSearchText(value, submit) {
            if (!backend.searchActive) return
            tvSearch.query = value
            tvSearch.selection = 39
            if (submit) tvSearch.choose(39)
        }
        function onPlaybackNotice(message) { win.showHud(message) }
        function onWebNotice(message) {
            webNotice.text = message
            noticeTimer.restart()
        }
        function onYoutubeModeChanged() {
            tvSearch.close()
            help.close()
            nameInput.close()
            addressInput.close()
            tvServices.close()
            tvControl.close()
            win.focusZone = win.hasResults ? "grid" : "hero"
            if (backend.activeCategory) win.catIndex = Math.max(0, win.categories.indexOf(backend.activeCategory))
            win.railIndex = 0
        }
        function onActiveCategoryChanged() {
            if (!backend.activeCategory) return
            win.catIndex = Math.max(0, win.categories.indexOf(backend.activeCategory))
            if (win.searchField) win.searchField.text = ""
        }
        function onResultsChanged() {
            const previous = win.selectedUrl
            const index = previous ? backend.results.findIndex(v => v.url === previous) : -1
            win.selectedIndex = index >= 0 ? index : backend.results.length > 0 ? 0 : -1
            win.selectedUrl = win.featuredVideo ? win.featuredVideo.url : ""
            if (resultsGrid) {
                if (index < 0) resultsGrid.positionViewAtBeginning()
                else Qt.callLater(resultsGrid.revealSelection)
            }
            // Enter must reach Retry even after an empty desktop launch.
            // Leave the rail, history and search controls alone during a refresh.
            if (!win.hasResults && win.focusZone === "grid") win.focusZone = "hero"
            if (win.hasResults && win.focusZone === "hero" && index < 0) win.focusZone = "grid"
        }
        function onCurrentVideoChanged() {
            win.playerErrorText = ""
            win.watchFocused = false
            win.hudText = ""
            hudTimer.stop()
            win.muted = !!playerLoader.item && playerLoader.item.volume === 0
            const index = backend.results.findIndex(v => v.url === backend.currentUrl)
            if (index >= 0 && win.focusZone === "grid") win.selectedIndex = index
        }
        function onPlayingChanged() {
            if (backend.playing) {
                // A dock resume can arrive while any browse dialog has focus.
                tvSearch.close()
                nameInput.close()
                addressInput.close()
                servicesModal.close()
                help.close()
                controlCenter.close()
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
                if (win.focusZone === "grid" && resultsGrid) Qt.callLater(resultsGrid.revealSelection)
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
                if (!backend.playNext()) backend.stopPlayback()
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

    property string selectedUrl: ""
    onSelectedIndexChanged: {
        selectedUrl = selectedIndex >= 0 && selectedIndex < backend.results.length ? backend.results[selectedIndex].url : ""
    }

    function cycleQuality() {
        const list = [0].concat(backend.availableQualities.filter(h => h > 0))
        if (!list || list.length <= 1)
            return
        let idx = list.indexOf(backend.preferredQuality)
        const nextH = list[(idx + 1) % list.length]
        const pos = playerLoader.item ? playerLoader.item.position : 0
        backend.setPreferredQuality(nextH, pos)
        win.showHud(nextH ? nextH + "p" : qsTr("Auto"))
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
        if (!win.standalone) backend.refreshControlCenter()
        controlCenter.open()
    }

    function activateHero() {
        if (backend.searching && !win.featuredVideo) return
        if (win.featuredVideo)
            backend.playVideo(win.featuredVideo.url, win.featuredVideo.title,
                              win.featuredVideo.channel, win.featuredVideo.thumbnail)
        else if (backend.searchRetryable)
            backend.retrySearch()
        else if (backend.tvMode && backend.searchError.length)
            win.openSearch()
        else if (backend.searchError.length)
            backend.openYouTubeWeb()
        else
            backend.loadCategory("Trending")
    }

    function activateService(id) {
        if (backend.tvMode && id === "youtube") backend.openYouTubeWeb()
        else backend.openService(id)
    }

    function activateFocused() {
        win.dpadUsed()
        if (win.standalone) { browseRoot.item.activate(); return }
        if (win.focusZone === "rail") {
            if (win.compact) { win.activateCompact(win.compactIndex); return }
            if (win.railIndex >= 0 && win.railIndex < backend.services.length)
                win.activateService(backend.services[win.railIndex].id)
            else {
                if (win.railIndex === -1) win.openSearch()
                else if (win.railIndex === backend.services.length) win.openControlCenter()
                else if (win.railIndex === backend.services.length + 1) servicesModal.open()
                else if (win.railIndex === backend.services.length + 2) help.open()
            }
        } else if (win.focusZone === "categories") {
            if (win.catIndex >= 0 && win.catIndex < win.categories.length) {
                searchField.text = ""
                backend.loadCategory(win.categories[win.catIndex])
                win.focusZone = win.hasResults ? "grid" : "hero"
            }
        } else if (win.focusZone === "hero") {
            win.activateHero()
        } else if (win.focusZone === "history") {
            if (win.historyIndex >= 0 && win.historyIndex < win.historyItems.length) {
                const h = win.historyItems[win.historyIndex]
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

    function showHud(msg, duration = 900) {
        hudTimer.interval = duration
        win.hudText = msg
        hudTimer.restart()
    }

    function seekBy(seconds) {
        if (!playerLoader.item || !playerLoader.item.seekable) return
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
        backend.stopPlayback()
    }

    function confirmPlayback() {
        if (playbackFailed || upNextVideo) {
            if (watchAvailable && watchFocused) { backend.openWatchPage(); return }
            if (secondaryAction) { stopAndSave(); return }
            if (playbackFailed) {
                playerErrorText = ""
                backend.retryCurrentVideo()
            } else {
                upNextTimer.stop()
                upNextVideo = null
                upNextCountdown = 0
                if (!backend.playNext()) stopAndSave()
            }
        } else if (playerLoader.item && playerLoader.item.loaded) {
            playerLoader.item.togglePause()
            wakeOsd()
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

    function gridColumns(view) {
        const grid = view || resultsGrid
        if (!grid) return 1
        if (win.standalone) return grid.columns
        if (win.compact) return 1
        if (!backend.tvMode) return Math.max(2, Math.floor(grid.width / 290))
        const maxWidth = Math.max(232, Math.floor((grid.height - 98) * 16 / 9) + 16)
        // Aim for two complete rows with the history shelf visible at 720p.
        const columns = Math.round(grid.width / (win.historyItems.length ? 300 : 365))
        return Math.max(2, columns, Math.ceil(grid.width / maxWidth))
    }

    // ─── Keyboard & Siri Remote Shortcuts ──────────────────────────────────
    Shortcut {
        sequence: "Ctrl+,"
        autoRepeat: false
        enabled: !win.standalone && !win.typing && !backend.playing
        onActivated: servicesModal.open()
    }
    Shortcut {
        sequence: "?"
        enabled: help.visible || !win.typing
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
            win.openSearch()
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
        autoRepeat: false
        enabled: !win.typing && backend.playing
        onActivated: {
            if (playerLoader.item) playerLoader.item.togglePause()
            win.wakeOsd()
        }
    }
    Shortcut {
        sequence: "K"
        autoRepeat: false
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
        autoRepeat: false
        onActivated: {
            if (playerLoader.item && playerLoader.item.captionsAvailable) {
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
            if (win.standalone && !backend.playing) { browseRoot.item.move(Qt.Key_Left); return }
            if (backend.playing) {
                if (win.playbackFailed || win.upNextVideo) {
                    win.watchFocused = false
                    win.secondaryAction = false
                    if (win.upNextVideo) upNextTimer.stop()
                } else win.seekBy(-5)
                return
            }
            if (win.focusZone === "rail" && win.compact) {
                win.compactIndex = Math.max(0, win.compactIndex - 1)
            } else if (win.focusZone === "grid") {
                const cols = win.gridColumns()
                if (win.selectedIndex <= 0 || (win.selectedIndex % cols) === 0) {
                    win.enterRail()
                } else {
                    win.selectedIndex -= 1
                    resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
                }
            } else if (win.focusZone === "history") {
                if (win.historyIndex <= 0)
                    win.enterRail()
                else
                    win.historyIndex -= 1
            } else if (win.focusZone === "categories") {
                if (win.catIndex <= 0)
                    win.enterRail()
                else
                    win.catIndex -= 1
            } else if (win.focusZone === "hero") {
                win.enterRail()
            }
        }
    }
    Shortcut {
        sequence: "Right"
        enabled: !win.typing
        onActivated: {
            win.dpadUsed()
            if (win.standalone && !backend.playing) { browseRoot.item.move(Qt.Key_Right); return }
            if (backend.playing) {
                if (win.playbackFailed || win.upNextVideo) {
                    win.watchFocused = false
                    win.secondaryAction = true
                    if (win.upNextVideo) upNextTimer.stop()
                } else win.seekBy(5)
                return
            }
            if (win.focusZone === "rail") {
                if (win.compact) win.compactIndex = Math.min(3, win.compactIndex + 1)
                else win.leaveRail()
            } else if (win.focusZone === "categories") {
                win.catIndex = Math.min(win.categories.length - 1, win.catIndex + 1)
            } else if (win.focusZone === "history") {
                win.historyIndex = Math.min(win.historyItems.length - 1, win.historyIndex + 1)
            } else if (win.focusZone === "grid" && backend.results.length > 0) {
                if (backend.tvMode && (win.selectedIndex + 1) % win.gridColumns() === 0) return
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
            if (win.standalone && !backend.playing) { browseRoot.item.move(Qt.Key_Up); return }
            if (backend.playing) {
                if (win.playbackFailed || win.upNextVideo) { win.watchFocused = false; return }
                win.adjustVolume(5)
                return
            }
            if (win.focusZone === "rail") {
                if (win.compact) win.leaveRail()
                else win.railIndex = Math.max(-1, win.railIndex - 1)
            } else if (win.focusZone === "grid") {
                const cols = win.gridColumns()
                if (win.selectedIndex < cols) {
                    win.focusZone = win.historyItems.length > 0 ? "history" : win.tvGrid ? "categories" : "hero"
                } else {
                    win.selectedIndex -= cols
                    resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
                }
            } else if (win.focusZone === "history") {
                win.focusZone = win.tvGrid ? "categories" : "hero"
            } else if (win.focusZone === "hero") {
                win.focusZone = "categories"
            } else if (win.focusZone === "categories" && backend.tvMode) {
                win.openSearch()
            }
        }
    }
    Shortcut {
        sequence: "Down"
        enabled: !win.typing
        onActivated: {
            win.dpadUsed()
            if (win.standalone && !backend.playing) { browseRoot.item.move(Qt.Key_Down); return }
            if (backend.playing) {
                if (win.playbackFailed || win.upNextVideo) { win.watchFocused = win.watchAvailable; return }
                if (backend.tvMode) transport.open()
                else win.adjustVolume(-5)
                return
            }
            if (win.focusZone === "rail") {
                if (!win.compact) win.railIndex = Math.min(backend.services.length + 2, win.railIndex + 1)
            } else if (win.focusZone === "categories") {
                win.focusZone = !win.tvGrid ? "hero" : win.historyItems.length ? "history" : "grid"
            } else if (win.focusZone === "hero") {
                if (win.historyItems.length > 0) {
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
                if ((Math.floor(win.selectedIndex / win.gridColumns()) + 1) * win.gridColumns() >= backend.results.length) {
                    if (win.compact) { win.enterRail(); return }
                    if (backend.tvMode) return
                }
                win.selectedIndex = Math.min(backend.results.length - 1, win.selectedIndex + win.gridColumns())
                resultsGrid.positionViewAtIndex(win.selectedIndex, GridView.Contain)
            }
        }
    }
    Shortcut {
        sequences: ["Return", "Enter"]
        autoRepeat: false
        enabled: !win.typing
        onActivated: {
            if (!backend.playing) win.activateFocused()
            else win.confirmPlayback()
        }
    }
    Shortcut {
        sequences: ["Escape", "Back"]
        autoRepeat: false
        enabled: !tvSearch.visible && !nameInput.visible && !addressInput.visible
        onActivated: {
            if (transport.opened) {
                transport.dismiss()
            } else if (controlCenter.opened) {
                controlCenter.close()
            } else if (help.opened) {
                help.close()
            } else if (servicesModal.opened) {
                if (desktopDialogs.item) servicesModal.back()
                else servicesModal.close()
            } else if (backend.playing) {
                win.stopAndSave()
            } else if (backend.activeWebUrl.length > 0) {
                backend.closeWebService()
            } else if (searchField && searchField.activeFocus) {
                searchField.focus = false
                searchField.text = backend.submittedQuery
                Qt.inputMethod.hide()
                browseRoot.item.forceActiveFocus()
            } else if (win.standalone) {
                browseRoot.item.back()
            } else if (win.focusZone !== "rail") {
                win.enterRail()
            } else if (win.compact) {
                win.leaveRail()
            } else if (backend.tvMode) {
                Qt.quit()
            } else if (win.visibility === Window.FullScreen && !backend.tvMode) {
                win.visibility = Window.Windowed
            }
        }
    }

    Timer { id: noticeTimer; interval: 4000; onTriggered: webNotice.text = "" }
    Label {
        id: webNotice
        z: 1000
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 32 }
        visible: text.length > 0
        width: Math.min(implicitWidth, win.width - 64)
        padding: 16
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        font.pixelSize: 19
        color: theme.foreground
        background: Rectangle { color: theme.background; border.color: theme.accent; border.width: 2 }
    }

    TvSearch {
        id: tvSearch
        onSubmit: text => {
            if (win.standalone) { browseRoot.item.submit(text); return }
            searchField.text = text
            win.focusZone = win.hasResults ? "grid" : "hero"
            backend.searchYouTube(text)
        }
        onClosed: browseRoot.forceActiveFocus()
    }

    // Exactly one browse scene lives alongside the shared, lazy player.
    Loader {
        id: browseRoot
        anchors.fill: parent
        visible: !backend.playing
        focus: visible
        sourceComponent: win.standalone ? youtubePane : hubPane
        onLoaded: {
            // The backend owns the displayed results through a launcher handoff.
            // Restore only the submitted search, never an unfinished edit.
            item.searchBox.text = backend.submittedQuery
            if (!backend.playing) forceActiveFocus()
        }
    }
    Component { id: hubPane; HubBrowse { host: win } }
    Component { id: youtubePane; YouTubeBrowse { host: win } }
    readonly property var searchField: browseRoot.item ? browseRoot.item.searchBox : null
    readonly property var resultsGrid: browseRoot.item ? browseRoot.item.grid : null
    readonly property alias appHelp: help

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
                    property bool replacingTrack: false
                    property bool restoreCaptions: false
                    captionInset: subtitlesEnabled && ((backend.tvMode && transport.showing) || (win.touchMode && (win.osdVisible || paused)))
                    onCaptionsUnavailable: win.showHud(qsTr("Captions unavailable"))
                    onAudioUnavailable: win.showHud(qsTr("Audio track unavailable"), 3500)
                    onVolumeChanged: win.muted = (volume === 0)
                    anchors.fill: parent
                    Component.onCompleted: {
                        backend.attachPlayer(mpv)
                        if (backend.currentVideoStreamUrl.length > 0)
                            mpv.loadDirectStream(backend.currentVideoStreamUrl, backend.currentAudioStreamUrl, backend.currentCaptionUrl, backend.selectedAt)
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
                    onDurationChanged: applyResume()
                    onLoadedChanged: {
                        if (!loaded) return
                        applyResume()
                        if (restoreCaptions && captionsAvailable && !subtitlesEnabled)
                            toggleSubtitles()
                        restoreCaptions = false
                        win.wakeOsd()
                    }
                    onPausedChanged: if (loaded) win.wakeOsd()
                    onBufferingChanged: if (loaded && !buffering && win.osdVisible) osdTimer.restart()
                    onSeekableChanged: applyResume()
                    function applyResume() {
                        if (!mpv.loaded || !mpv.seekable || win.resumeApplied) return
                        const position = backend.currentResumePosition
                        // The history cutoffs don't apply to quality changes
                        // during the first or last few seconds of a video.
                        if (position <= (replacingTrack ? 0 : 3) || mpv.duration <= position + (replacingTrack ? 0 : 5)) return
                        win.resumeApplied = true
                        mpv.seekAbsolute(position)
                    }
                    onPlaybackError: (msg, failedToOpen, allowRefresh) => {
                        if (failedToOpen && backend.refreshFailedStart(allowRefresh)) return
                        win.playerErrorText = msg
                        if (failedToOpen && !allowRefresh) win.secondaryAction = true
                        win.wakeOsd()
                    }
                    onPlaybackEnded: {
                        if (backend.benchmarkMode) return
                        const next = backend.nextVideo()
                        if (next && next.url) {
                            win.secondaryAction = false
                            win.upNextVideo = next
                            win.upNextCountdown = 5
                            upNextTimer.restart()
                            win.wakeOsd()
                        } else {
                            // Do not destroy the loader while libmpv is dispatching EOF.
                            const endedAt = backend.selectedAt
                            Qt.callLater(() => {
                                if (backend.playing && backend.selectedAt === endedAt && !mpv.loaded)
                                    backend.stopPlayback()
                            })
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
                                // playVideo stops the old file first. Only a
                                // replacement track has a loaded predecessor.
                                mpv.replacingTrack = mpv.loaded
                                mpv.restoreCaptions = mpv.loaded && mpv.subtitlesEnabled
                                mpv.loadDirectStream(videoUrl, audioUrl, captionUrl, backend.selectedAt, backend.currentQuality)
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
            enabled: !win.playbackFailed && !win.upNextVideo
            onPositionChanged: if (!win.touchMode) win.wakeOsd()
            onClicked: {
                if (win.touchMode) {
                    if (win.osdVisible && playerLoader.item && playerLoader.item.loaded && !playerLoader.item.paused) win.osdVisible = false
                    else win.wakeOsd()
                    return
                }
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
            radius: backend.tvMode ? 0 : 18
            color: "#CC000000"
            border.width: 1
            border.color: theme.accent
            width: Math.min(parent.width - 24, hudLbl.implicitWidth + 32)
            height: Math.max(36, hudLbl.implicitHeight + 16)
            z: 18

            Label {
                id: hudLbl
                anchors.centerIn: parent
                width: parent.width - 32
                text: win.hudText
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: "#FFFFFF"
                font.pixelSize: backend.tvMode ? 18 : 14
                font.bold: true
                font.family: "monospace"
            }
        }

        // Center error card (shown if YouTube resolution or mpv fails)
        Rectangle {
            id: errCard
            readonly property bool tight: win.width < 360 || win.height < 300
            readonly property int inset: tight ? 12 : 20
            readonly property string errText: backend.streamError.length > 0 ? backend.streamError : win.playerErrorText
            anchors.centerIn: parent
            visible: errText.length > 0
            width: Math.min(460, parent.width - (tight ? 24 : 48))
            implicitHeight: errCol.implicitHeight + inset * 2
            radius: backend.tvMode ? 0 : 16
            color: "#E612121A"
            border.width: 1
            border.color: "#38FFFFFF"
            z: 16

            ColumnLayout {
                id: errCol
                anchors.fill: parent
                anchors.margins: errCard.inset
                spacing: errCard.tight ? 8 : 12

                Label {
                    text: qsTr("Playback error")
                    color: "#FFFFFF"
                    font.pixelSize: backend.tvMode ? 21 : 16
                    font.weight: Font.Bold
                }

                Label {
                    textFormat: Text.PlainText
                    text: parent.parent.errText
                    color: "#CCCCCC"
                    font.pixelSize: backend.tvMode ? 17 : 13
                    wrapMode: Text.Wrap
                    maximumLineCount: Math.max(2, Math.floor((win.height - (win.watchAvailable ? 220 : 170)) / 22))
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: 10
                    Layout.fillWidth: true
                    Layout.topMargin: 4

                    Rectangle {
                        readonly property bool chosen: !win.secondaryAction && !win.watchFocused
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        implicitHeight: win.touchMode ? 44 : 36
                        radius: backend.tvMode || win.touchMode ? 0 : 18
                        color: chosen ? theme.accent : "#33FFFFFF"
                        scale: backend.tvMode ? 1 : (retryMouse.pressed ? 0.96 : 1.0)
                        Label {
                            id: retryLbl
                            anchors.centerIn: parent
                            text: qsTr("Retry")
                            color: parent.chosen ? theme.accentForeground : "#FFFFFF"
                            font.pixelSize: backend.tvMode ? 17 : 13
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
                        readonly property bool chosen: win.secondaryAction && !win.watchFocused
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        implicitHeight: win.touchMode ? 44 : 36
                        radius: backend.tvMode || win.touchMode ? 0 : 18
                        color: chosen ? theme.accent : errBackMouse.containsMouse ? "#33FFFFFF" : "#1FFFFFFF"
                        border.width: 1
                        border.color: "#33FFFFFF"
                        Label {
                            id: errBackLbl
                            anchors.centerIn: parent
                            text: qsTr("Back")
                            color: parent.chosen ? theme.accentForeground : "#FFFFFF"
                            font.pixelSize: backend.tvMode ? 17 : 13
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
                Rectangle {
                    objectName: "watchPageAction"
                    visible: win.watchAvailable
                    Layout.fillWidth: true
                    implicitHeight: win.touchMode ? 44 : 36
                    radius: backend.tvMode || win.touchMode ? 0 : 18
                    color: win.watchFocused ? theme.accent : watchMouse.containsMouse ? "#33FFFFFF" : "#1FFFFFFF"
                    border.width: 1
                    border.color: "#33FFFFFF"
                    Label {
                        anchors.centerIn: parent
                        text: backend.watchInBrowser ? qsTr("Open in browser") : qsTr("Open on YouTube")
                        color: win.watchFocused ? theme.accentForeground : "#FFFFFF"
                        font.pixelSize: backend.tvMode ? 17 : 13
                        font.weight: Font.Medium
                    }
                    MouseArea {
                        id: watchMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.openWatchPage()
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
            radius: backend.tvMode ? 0 : 26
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
                    font.pixelSize: backend.tvMode ? 18 : 14
                    font.weight: Font.DemiBold
                }
            }
        }

        // Center Apple TV / YouTube glass Play indicator when paused
        Rectangle {
            readonly property bool hasError: backend.streamError.length > 0 || win.playerErrorText.length > 0
            readonly property bool isLoading: backend.resolvingStream || !playerLoader.item || playerLoader.item.buffering
            anchors.centerIn: parent
            visible: !win.touchMode && !hasError && !isLoading && playerLoader.item && playerLoader.item.paused
            width: 72
            height: 72
            radius: backend.tvMode ? 0 : 36
            color: centerPlayMouse.containsMouse ? "#CC181822" : "#A612121A"
            border.width: 1.5
            border.color: "#4DFFFFFF"
            scale: backend.tvMode ? 1 : (centerPlayMouse.pressed ? 0.92 : (centerPlayMouse.containsMouse ? 1.06 : 1.0))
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
            anchors.rightMargin: backend.tvMode ? 24 : win.touchMode ? 16 : 28
            anchors.bottomMargin: backend.tvMode ? 24 : win.touchMode ? 16 : 124
            width: backend.tvMode ? Math.min(420, parent.width - 48) : Math.min(340, parent.width - 32)
            implicitHeight: upNextCol.implicitHeight + 28
            radius: backend.tvMode ? 0 : (theme.radius > 0 ? Math.min(theme.radius + 2, 14) : 12)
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
                    text: upNextTimer.running ? qsTr("Up Next in %1 s").arg(win.upNextCountdown) : qsTr("Up Next")
                    font.pixelSize: backend.tvMode ? 17 : 11
                    font.bold: true
                    color: theme.accent
                }

                Label {
                    textFormat: Text.PlainText
                    text: win.upNextVideo ? (win.upNextVideo.title || "") : ""
                    font.pixelSize: backend.tvMode ? 18 : 14
                    font.weight: Font.DemiBold
                    maximumLineCount: 2
                    wrapMode: Text.WordWrap
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: 10
                    Repeater {
                        model: [qsTr("▶  Play Now"), qsTr("Cancel")]
                        delegate: Button {
                            id: actionButton
                            required property int index
                            required property string modelData
                            readonly property bool chosen: win.secondaryAction === (index === 1)
                            text: modelData
                            font.pixelSize: backend.tvMode ? 17 : 13
                            font.weight: Font.DemiBold
                            horizontalPadding: 14
                            implicitHeight: backend.tvMode ? 40 : win.touchMode ? 44 : 34
                            contentItem: Label {
                                text: actionButton.text
                                font: actionButton.font
                                color: actionButton.chosen ? theme.accentForeground : theme.foreground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                color: actionButton.chosen ? theme.accent : theme.colors.selection
                                radius: backend.tvMode ? 0 : 17
                            }
                            onClicked: {
                                win.secondaryAction = index === 1
                                win.confirmPlayback()
                            }
                        }
                    }
                }
            }
        }

        TvPlayback {
            id: transport
            anchors.fill: parent
            visible: backend.tvMode && backend.playing && !win.playbackFailed && !win.upNextVideo
            showing: win.osdVisible || !!(player && player.paused)
            player: playerLoader.item
            onVolume: delta => win.adjustVolume(delta)
            onMute: win.toggleMute()
            onRate: delta => win.stepSpeed(delta)
            onStop: win.stopAndSave()
            onStats: win.showStats = !win.showStats
        }

        Loader {
            anchors.fill: parent
            active: !backend.tvMode && backend.playing
            sourceComponent: win.touchMode ? touchControls : desktopControls
        }
        Component { id: desktopControls; DesktopPlayback { host: win; player: playerLoader.item } }
        Component { id: touchControls; TouchPlayback { host: win; player: playerLoader.item } }
    }

    // ─── Keyboard Shortcuts & System Info Overlay ──────────────────────────
    HelpPopup { id: help; rtl: win.rightToLeft }

    property bool showStats: Qt.application.arguments.indexOf("--stats") >= 0
    Shortcut { sequence: "F8"; onActivated: win.showStats = !win.showStats }
    Loader {
        active: win.showStats && backend.playing && !win.playbackFailed
        anchors { top: parent.top; left: parent.left; margins: 20 }
        z: 900
        sourceComponent: Component { PlaybackStats { player: playerLoader.item } }
    }

    // Keep pointer controls and their text fields out of the TV scene.
    Loader {
        id: desktopDialogs
        anchors.fill: parent
        active: !backend.tvMode && !win.standalone
        sourceComponent: DesktopDialogs { host: win }
    }
    readonly property var servicesModal: desktopDialogs.item ? desktopDialogs.item.services : tvServices
    readonly property var controlCenter: desktopDialogs.item ? desktopDialogs.item.control : tvControl

    TvMenu {
        id: tvServices
        objectName: backend.tvMode ? "servicesModal" : ""
        title: qsTr("Apps & accounts")
        property string lastProvider: ""
        initialRow: visible ? Math.max(0, backend.allServices.findIndex(s => s.id === lastProvider)) : 0
        onAboutToHide: {
            const service = backend.allServices[row]
            lastProvider = service ? service.id : ""
        }
        property string confirmId: ""
        property string customName: ""
        property string error: ""
        footer: backend.providerError || error
        onAboutToShow: backend.refreshProviderApps()
        onRowChanged: { confirmId = ""; error = "" }
        onColumnChanged: confirmId = ""
        onClosed: { confirmId = ""; customName = ""; error = "" }
        function provider(svc) {
            const added = backend.providerApps.indexOf(svc.id) >= 0
            const youtube = svc.id === "youtube"
            const custom = svc.custom
            const change = enabled => {
                if (backend.setProviderApp(svc.id, enabled)) {
                    win.railIndex = backend.services.length + 1
                    if (custom) column = enabled ? 1 : 0
                }
            }
            const actions = [
                {label: youtube ? qsTr("Home") : qsTr("Open"),
                    run: () => { close(); backend.openService(svc.id) }},
                {label: added ? qsTr("Hide app") : qsTr("Add app"), minWidth: 106,
                    run: () => change(!added)}
            ]
            if (youtube) actions.push({label: qsTr("Sign in"), run: () => { close(); backend.openYouTubeWeb() }})
            else if (svc.custom) actions.push({
                label: confirmId === svc.id ? qsTr("Confirm removal") : qsTr("Forget"),
                run: () => {
                    if (confirmId !== svc.id) { confirmId = svc.id; return }
                    backend.removeCustomService(svc.id)
                    win.railIndex = backend.services.length + 1
                    confirmId = ""
                    column = 0
                }
            })
            else if (svc.enabled && !added)
                actions.push({label: qsTr("Hide in hub"), run: () => { change(false); column = 1 }})
            // Hiding a saved address takes away Open. Keep the toggle
            // selected so another Select cannot fall through to Forget.
            if (custom && !svc.enabled) actions.shift()
            if (actions.length === 3) actions[2].minWidth = 136
            return {label: svc.name, installed: added, badge: svc.badge, icon: svc.icon,
                trailing: actions.length === 2 ? 144 : 0, actions: actions}
        }
        function cookie(label, spec) {
            const active = backend.cookieBrowser === spec
            return {label: (active ? "✓ " : "") + label, active: active, run: () => {
                backend.setCookieBrowser(spec)
                backend.loadCategory(spec ? "Home" : "Trending")
                win.catIndex = 0
                searchField.text = ""
            }}
        }
        rows: {
            if (!visible) return []
            const list = backend.allServices.map(svc => provider(svc))
            list.push({label: qsTr("YouTube login"), actions: [
                cookie(qsTr("Off"), ""), cookie("Chromium", "chromium+gnomekeyring"),
                cookie("Chrome", "chrome+gnomekeyring"), cookie("Firefox", "firefox")]})
            list.push({label: qsTr("Custom service"), actions: [{label: error ? qsTr("Retry") : qsTr("Add app"), run: () => {
                if (error && customName) {
                    error = ""
                    addressInput.query = ""
                    addressInput.open()
                } else {
                    nameInput.query = ""
                    nameInput.open()
                }
            }}]})
            return list
        }
    }
    TvSearch {
        id: nameInput
        objectName: "serviceName"
        purpose: TvSearch.ServiceName
        placeholder: qsTr("Name (e.g. Plex)")
        onSubmit: text => {
            tvServices.customName = text
            addressInput.query = ""
            Qt.callLater(() => {
                if (tvServices.visible && tvServices.customName === text && !nameInput.visible)
                    addressInput.open()
            })
        }
    }
    TvSearch {
        id: addressInput
        objectName: "serviceAddress"
        purpose: TvSearch.ServiceAddress
        placeholder: qsTr("https://...")
        onSubmit: text => {
            if (backend.addCustomService(tvServices.customName, text)) {
                win.railIndex = backend.services.length + 1
                tvServices.move(backend.allServices.length - 1)
            } else tvServices.error = qsTr("Check the service address and try again.")
        }
    }

    TvMenu {
        id: tvControl
        objectName: backend.tvMode || win.standalone ? "controlCenter" : ""
        title: win.standalone ? "YouTube" : qsTr("Control Center")
        footer: win.standalone ? "" : backend.hwLabel
        function mode(name, label) {
            const active = backend.makaseMode === name
            return {label: (active ? "✓ " : "") + label, active: active, run: () => backend.switchMakaseMode(name)}
        }
        rows: {
            if (!visible) return []
            if (win.standalone) return [
                {label: qsTr("Open YouTube in browser"), actions: [{label: qsTr("Open"), run: () => {
                    close(); backend.launchYouTubeWeb()
                }}]},
                {label: qsTr("SponsorBlock auto-skip"), actions: [{
                    label: backend.sponsorBlockEnabled ? qsTr("On") : qsTr("Off"),
                    run: () => backend.setSponsorBlockEnabled(!backend.sponsorBlockEnabled)}]},
                {label: "YouTube", actions: [{label: qsTr("Quit"), run: () => Qt.quit()}]}
            ]
            const list = [
                {label: qsTr("Display Mode"), actions: [mode("tv", qsTr("TV")), mode("desktop", qsTr("Desktop")), mode("focus", qsTr("Focus"))]},
                {label: qsTr("Audio Output"), actions: [
                    {label: qsTr("Refresh"), run: backend.audioBusy ? null : () => backend.refreshControlCenter()},
                    {label: qsTr("Bluetooth"), run: () => backend.launchBluetoothSettings()}
                ]}
            ]
            if (backend.audioBusy) list[1].label = qsTr("Loading...")
            else if (backend.audioError) list[1].label = backend.audioError
            else if (!backend.audioSinks.length) list[1].label = qsTr("No audio output detected")
            for (const sink of backend.audioSinks)
                list.push({label: sink.description, actions: [{label: sink.active ? "✓" : qsTr("Select"),
                    active: sink.active, run: backend.audioBusy || sink.active ? null : () => backend.setAudioSink(sink.name)}]})
            list.push({label: qsTr("SponsorBlock auto-skip"), actions: [{
                label: backend.sponsorBlockEnabled ? qsTr("On") : qsTr("Off"),
                run: () => backend.setSponsorBlockEnabled(!backend.sponsorBlockEnabled)}]})
            list.push({label: "StreamHub", actions: [{label: qsTr("Quit"), run: () => Qt.quit()}]})
            return list
        }
    }
}
