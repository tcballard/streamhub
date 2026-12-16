import QtQuick
import QtQuick.Controls
import QtWebEngine
import OmarchyStreaming 1.0

Rectangle {
    id: root
    color: "#000000"
    property string serviceName: ""
    property string serviceUrl: ""
    property bool initialLoaded: false
    signal requestClose()
    signal requestFullscreen(bool on)

    readonly property string stripJs:
        "(() => {"
        + "if (!document.getElementById('streamhub-css')) {"
        + "  let css = '::-webkit-scrollbar{display:none!important;width:0!important;height:0!important;}*{scrollbar-width:none!important;}';"
        + "  const h = location.hostname;"
        + "  if (h.endsWith('bbc.co.uk') && location.pathname.startsWith('/iplayer')) {"
        + "    css += '#orbit-header,#orb-banner,#orb-footer,.orbit-footer,[data-bbc-container=\"nav\"],.orb-nav-section{display:none!important;}';"
        + "  } else if (h.includes('primevideo.com') || h.includes('amazon.')) {"
        + "    css += '#navFooter,.dv-footer,footer,[data-testid=\"upsell-banner\"],#pv-nav-upsell{display:none!important;}';"
        + "  } else if (h.endsWith('netflix.com')) {"
        + "    css += '.member-footer,.site-footer-wrapper{display:none!important;}';"
        + "  } else if (h.endsWith('disneyplus.com')) {"
        + "    css += 'footer,#footer,.app-banner{display:none!important;}';"
        + "  } else if (h.endsWith('max.com')) {"
        + "    css += 'footer{display:none!important;}';"
        + "  } else if (h.endsWith('tv.apple.com')) {"
        + "    css += '#ac-globalnav,#ac-globalfooter,footer{display:none!important;}';"
        + "  } else if (h.endsWith('itv.com')) {"
        + "    css += 'footer,[data-testid=\"footer\"]{display:none!important;}';"
        + "  }"
        + "  const s = document.createElement('style'); s.id = 'streamhub-css'; s.textContent = css;"
        + "  (document.head || document.documentElement).appendChild(s);"
        + "}"
        + "if (!window.__streamhubAutoFs) {"
        + "  window.__streamhubAutoFs = true;"
        + "  document.addEventListener('play', (e) => {"
        + "    const v = e.target;"
        + "    if (!v || v.tagName !== 'VIDEO' || document.fullscreenElement) return;"
        + "    if (location.hostname === 'youtube.com' || location.hostname.endsWith('.youtube.com')) return;"
        + "    if (v.muted || (v.videoWidth && v.videoWidth < 320)) return;"
        + "    const target = v.closest('#smp-wrapper, .p_playerContainer, .webPlayerUIContainer, .dv-player-fullscreen, .watch-video, .btm-media-player, [data-testid=\"player-container\"]') || v;"
        + "    if (target && target.requestFullscreen) target.requestFullscreen().catch(() => {});"
        + "  }, true);"
        + "}"
        + "return true;"
        + "})();"

    onServiceUrlChanged: {
        initialLoaded = false
    }

    WebEngineView {
        id: webView
        anchors.fill: parent
        url: root.serviceUrl
        backgroundColor: "#000000"
        profile: StreamingProfile
        opacity: root.initialLoaded ? 1.0 : 0.0
        Behavior on opacity { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

        settings.fullScreenSupportEnabled: true
        settings.playbackRequiresUserGesture: false
        settings.pluginsEnabled: true
        settings.javascriptEnabled: true
        settings.javascriptCanOpenWindows: true
        settings.localStorageEnabled: true

        onLoadProgressChanged: {
            if (loadProgress >= 25) {
                webView.runJavaScript(root.stripJs)
            }
        }

        onLoadingChanged: (loadRequest) => {
            if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                // Inject CSS first and only fade the view in once it has been applied,
                // so BBC's Orbit header/footer never flash on screen.
                webView.runJavaScript(root.stripJs, () => {
                    root.initialLoaded = true
                })
            } else if (loadRequest.status === WebEngineView.LoadFailedStatus) {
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

    // Smooth dark loading stage until initial CSS-stripped page is ready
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
