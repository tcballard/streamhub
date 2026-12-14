import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: overlay
    required property var player
    required property bool showing
    readonly property bool ready: !!player && player.loaded
    readonly property int queueIndex: backend.results.findIndex(item => item.url === backend.currentUrl)
    readonly property real position: player ? player.position : 0
    readonly property real duration: player ? player.duration : 0
    readonly property bool canSeek: ready && player.seekable && duration > 0
    readonly property bool opened: options.visible
    signal volume(int delta)
    signal mute()
    signal rate(int delta)
    signal stop()
    signal stats()

    function open() {
        if (ready && !options.visible) options.open()
    }
    function dismiss() { options.close() }
    onReadyChanged: if (!ready) dismiss()
    onVisibleChanged: if (!visible) dismiss()

    Rectangle {
        visible: overlay.showing && !options.visible && overlay.ready
        anchors { bottom: parent.bottom; left: parent.left; right: parent.right; margins: 24 }
        height: 104
        color: "#e6101013"
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 16
            spacing: 7
            RowLayout {
                Layout.fillWidth: true
                spacing: 18
                Label {
                    Layout.fillWidth: true
                    text: backend.currentTitle
                    textFormat: Text.PlainText
                    font.pixelSize: 21
                    font.bold: true
                    color: "white"
                    elide: Text.ElideRight
                }
                Label {
                    text: backend.formatTime(overlay.position) + (overlay.duration > 0 ? " / " + backend.formatTime(overlay.duration) : "")
                    font.pixelSize: 18
                    color: "white"
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 5
                visible: overlay.duration > 0
                color: "#66ffffff"
                Rectangle {
                    height: parent.height
                    width: overlay.duration > 0 ? parent.width * Math.max(0, Math.min(1, overlay.position / overlay.duration)) : 0
                    color: theme.accent
                }
                TapHandler {
                    enabled: overlay.canSeek
                    onTapped: point => overlay.player.seekAbsolute(overlay.duration * point.position.x / parent.width)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    text: [backend.currentChannel, backend.currentQuality > 0 ? backend.currentQuality + "p" : "",
                           overlay.player && overlay.player.subtitlesEnabled ? "CC" : "",
                           overlay.player && overlay.player.speed !== 1 ? overlay.player.speed + "×" : "",
                           overlay.player && !overlay.player.volume ? qsTr("Muted") : ""].filter(Boolean).join("  ·  ")
                    textFormat: Text.PlainText
                    color: "#dddddd"
                    font.pixelSize: 16
                    elide: Text.ElideRight
                }
                Label {
                    text: "↓  " + qsTr("Playback controls")
                    color: "white"
                    font.pixelSize: 16
                    TapHandler { onTapped: overlay.open() }
                }
            }
        }
    }

    TvMenu {
        id: options
        objectName: "playbackOptions"
        title: qsTr("Playback controls")
        // Modal popups own keyboard focus. Keep the remote's caption shortcut
        // local so it cannot also trigger the main window shortcut.
        Shortcut {
            sequence: "S"
            enabled: options.opened && overlay.ready && overlay.player.captionsAvailable
            autoRepeat: false
            onActivated: overlay.player.toggleSubtitles()
        }
        function quality(height) {
            const active = backend.preferredQuality === height
            return {label: (active ? "✓ " : "") + (height ? height + "p" : qsTr("Auto")), active: active,
                    run: () => { close(); backend.setPreferredQuality(height, overlay.position) }}
        }
        rows: {
            const p = overlay.player
            if (!visible || !p) return []
            const list = []
            const transport = [{label: p.paused ? qsTr("Play") : qsTr("Pause"), run: () => { close(); p.togglePause() }}]
            if (overlay.queueIndex > 0)
                transport.push({label: qsTr("Previous"), run: () => { close(); backend.playPrevious() }})
            if (overlay.queueIndex >= 0 && overlay.queueIndex + 1 < backend.results.length)
                transport.push({label: qsTr("Next"), run: () => { close(); backend.playNext() }})
            list.push({label: backend.currentTitle, actions: transport})
            if (overlay.canSeek) list.push({label: qsTr("Seek"), actions: [
                {label: "−10 s", run: () => p.seekRelative(-10)}, {label: "+10 s", run: () => p.seekRelative(10)}]})
            if (p.captionsAvailable) list.push({label: qsTr("Captions"), actions: [
                {label: p.subtitlesEnabled ? qsTr("On") : qsTr("Off"), run: () => p.toggleSubtitles()}]})
            const heights = backend.availableQualities.filter(h => h > 0)
            if (heights.length > 1) list.push({label: qsTr("Quality"), actions: [0].concat(heights).map(h => quality(h))})
            list.push({label: qsTr("Speed") + "  " + p.speed + "×", actions: [
                {label: "−", run: () => overlay.rate(-1)}, {label: "+", run: () => overlay.rate(1)}]})
            list.push({label: qsTr("Volume") + "  " + p.volume + "%", actions: [
                {label: "−", run: () => overlay.volume(-5)}, {label: "+", run: () => overlay.volume(5)},
                {label: p.volume ? qsTr("Mute") : qsTr("Unmute"), run: () => overlay.mute()}]})
            list.push({label: qsTr("Show or hide playback statistics"), actions: [{label: "F8", run: () => { close(); overlay.stats() }}]})
            list.push({label: "StreamHub", actions: [{label: qsTr("Stop"), run: () => { close(); overlay.stop() }}]})
            return list
        }
    }
}
