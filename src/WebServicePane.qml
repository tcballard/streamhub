import QtQuick
import QtWebEngine

Item {
    id: root
    property string serviceName: ""
    property string serviceUrl: ""
    signal requestClose()
    signal requestFullscreen(bool on)

    WebEngineView {
        id: webView
        anchors.fill: parent
        url: root.serviceUrl
        backgroundColor: "#000000"

        profile: WebEngineProfile {
            storageName: "streamhub"
            offTheRecord: false
            persistentCookiesPolicy: WebEngineProfile.ForcePersistentCookies
            httpUserAgent: "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36"
        }

        settings.fullScreenSupportEnabled: true
        settings.playbackRequiresUserGesture: false
        settings.pluginsEnabled: true
        settings.javascriptEnabled: true
        settings.javascriptCanOpenWindows: true
        settings.localStorageEnabled: true

        onLoadingChanged: (loadRequest) => {
            if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                webView.runJavaScript(
                    "(() => { if (!document.getElementById('streamhub-css')) {"
                    + "let css = '::-webkit-scrollbar{display:none!important;width:0!important;height:0!important;}*{scrollbar-width:none!important;}';"
                    + "if (location.hostname.endsWith('bbc.co.uk') && location.pathname.startsWith('/iplayer')) {"
                    + "  css += '#orbit-header,#orb-banner,#orb-footer,.orbit-footer{display:none!important;}';"
                    + "}"
                    + "const s = document.createElement('style'); s.id = 'streamhub-css'; s.textContent = css;"
                    + "document.head && document.head.appendChild(s); }"
                    + "if (!window.__streamhubAutoFs) {"
                    + "  window.__streamhubAutoFs = true;"
                    + "  document.addEventListener('play', (e) => {"
                    + "    const v = e.target;"
                    + "    if (!v || v.tagName !== 'VIDEO' || document.fullscreenElement) return;"
                    + "    if (v.muted || (v.videoWidth && v.videoWidth < 320)) return;"
                    + "    const target = v.closest('#smp-wrapper, .p_playerContainer, .webPlayerUIContainer, .watch-video, [data-testid=\"player-container\"]') || v;"
                    + "    if (target && target.requestFullscreen) target.requestFullscreen().catch(() => {});"
                    + "  }, true);"
                    + "} })();"
                )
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
