import QtQuick

Canvas {
    id: backdrop
    property real radius: 8
    readonly property url landscape: Qt.resolvedUrl("images/coast.png")

    Component.onCompleted: loadImage(landscape)
    onImageLoaded: requestPaint()
    onRadiusChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    onPaint: {
        if (!isImageLoaded(landscape) || width <= 0 || height <= 0)
            return
        const ctx = getContext("2d")
        ctx.clearRect(0, 0, width, height)
        ctx.save()
        ctx.beginPath()
        ctx.roundedRect(0, 0, width, height, radius, radius)
        ctx.clip()
        ctx.drawImage(landscape, 0, 0, width, height)
        ctx.restore()
    }
}
