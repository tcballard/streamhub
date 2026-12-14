import QtQuick

// Drop image references while a video is playing. After a failed download,
// a successful refresh can still return the same thumbnail URL. Reattach it
// once then, leaving ready images and ongoing requests untouched.
Image {
    id: thumbnail
    required property string artwork
    property bool retrying: false
    source: backend.playing || retrying ? "" : artwork
    asynchronous: true
    fillMode: Image.PreserveAspectCrop

    Connections {
        target: thumbnail.status === Image.Error ? backend : null
        function onSearchingChanged() {
            if (backend.searching || backend.searchError || !thumbnail.visible) return
            thumbnail.retrying = true
            Qt.callLater(thumbnail.finishRetry)
        }
    }
    function finishRetry() { retrying = false }
}
