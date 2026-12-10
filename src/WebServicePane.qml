import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtWebEngine

Item {
    id: root
    property string serviceName: ""
    property string serviceUrl: ""
    signal requestClose()
    signal requestFullscreen(bool on)

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Slim top bar (hidden when app window is fullscreen)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: theme.colors.lighter_background || theme.background
            visible: root.Window.window ? (root.Window.window.visibility !== Window.FullScreen) : true

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                Button {
                    text: qsTr("← Home")
                    flat: true
                    onClicked: root.requestClose()
                }

                Button {
                    text: "←"
                    flat: true
                    enabled: webView.canGoBack
                    onClicked: webView.goBack()
                }

                Button {
                    text: "↻"
                    flat: true
                    onClicked: webView.reload()
                }

                Label {
                    text: root.serviceName
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }

                Button {
                    text: qsTr("Fullscreen")
                    flat: true
                    onClicked: root.requestFullscreen(true)
                }
            }

            // Thin loading progress bar
            Rectangle {
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                height: 2
                width: webView.loading ? parent.width * (webView.loadProgress / 100.0) : 0
                color: theme.accent
                visible: webView.loading
                Behavior on width { NumberAnimation { duration: 120 } }
            }
        }

        WebEngineView {
            id: webView
            Layout.fillWidth: true
            Layout.fillHeight: true
            url: root.serviceUrl
            backgroundColor: "#000000"

            profile: WebEngineProfile {
                storageName: "omarchy-streaming"
                offTheRecord: false
                httpUserAgent: "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
            }

            settings.fullScreenSupportEnabled: true
            settings.playbackRequiresUserGesture: false
            settings.pluginsEnabled: true
            settings.javascriptCanOpenWindows: true

            onFullScreenRequested: (request) => {
                request.accept()
                root.requestFullscreen(request.toggleOn)
            }
        }
    }
}
