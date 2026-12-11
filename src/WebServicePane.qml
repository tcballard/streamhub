import QtQuick
import QtQuick.Controls
import QtWebEngine

Rectangle {
    id: root
    color: "#000000"
    property string serviceName: ""
    property string serviceUrl: ""
    property bool initialLoaded: false
    signal requestClose()
    signal requestFullscreen(bool on)

    onServiceUrlChanged: {
        initialLoaded = false
    }

    WebEngineView {
        id: webView
        anchors.fill: parent
        url: root.serviceUrl
        backgroundColor: "#000000"
        profile: webProfile
        opacity: root.initialLoaded ? 1.0 : 0.0
        Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }

        settings.fullScreenSupportEnabled: true
        settings.playbackRequiresUserGesture: false
        settings.pluginsEnabled: true
        settings.javascriptEnabled: true
        settings.javascriptCanOpenWindows: true
        settings.localStorageEnabled: true

        onLoadingChanged: (loadRequest) => {
            if (loadRequest.status === WebEngineView.LoadSucceededStatus
                || loadRequest.status === WebEngineView.LoadFailedStatus) {
                root.initialLoaded = true
            }
        }

        onNewWindowRequested: (request) => {
            request.openIn(webView)
        }

        onFullScreenRequested: (request) => {
            request.accept()
            root.requestFullscreen(request.toggleOn)
        }
    }

    // Smooth dark loading stage until initial CSS-stripped page is ready (no BBC header flash)
    BusyIndicator {
        anchors.centerIn: parent
        running: !root.initialLoaded
        visible: !root.initialLoaded
        implicitWidth: 32
        implicitHeight: 32
        z: 8
    }

    // Subtle 2px edge loading hairline (no browser toolbar)
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        height: 2
        width: webView.loading ? parent.width * (webView.loadProgress / 100.0) : 0
        color: theme.accent
        visible: webView.loading
        z: 10
        Behavior on width { NumberAnimation { duration: 120 } }
    }
}
