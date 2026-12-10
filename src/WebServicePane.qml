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
            storageName: "omarchy-streaming"
            offTheRecord: false
            httpUserAgent: "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
        }

        userScripts: [
            WebEngineScript {
                name: "omarchy-tv-polish"
                injectionPoint: WebEngineScript.DocumentReady
                worldId: WebEngineScript.MainWorld
                sourceCode: "(() => {
                    const style = document.createElement('style');
                    style.textContent = `
                        ::-webkit-scrollbar { display: none !important; width: 0 !important; height: 0 !important; }
                        * { scrollbar-width: none !important; }
                        #onetrust-banner-sdk, .onetrust-pc-dark-filter, [data-testid='cookie-banner'],
                        .cookie-banner, .bbccookies-banner, .app-download-banner {
                            display: none !important;
                        }
                    `;
                    document.head && document.head.appendChild(style);
                })();"
            }
        ]

        settings.fullScreenSupportEnabled: true
        settings.playbackRequiresUserGesture: false
        settings.pluginsEnabled: true
        settings.javascriptCanOpenWindows: true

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
