import QtQuick

Canvas {
    id: backdrop
    property real radius: 8
    readonly property url landscape: Qt.resolvedUrl("images/caption-landscape.jpg")

    Component.onCompleted: loadImage(landscape)
    onImageLoaded: requestPaint()
    onRadiusChanged: requestPaint()
    onPaint: {
        if (!isImageLoaded(landscape) || width <= 0 || height <= 0)
            return
        const ctx = getContext("2d")
        ctx.clearRect(0, 0, width, height)
        ctx.save()
        ctx.beginPath()
        ctx.roundedRect(0, 0, width, height, radius, radius)
        ctx.clip()
        const aspect = 1420 / 473
        const drawWidth = Math.max(width, height * aspect)
        const drawHeight = drawWidth / aspect
        ctx.drawImage(landscape, (width - drawWidth) / 2, (height - drawHeight) / 2,
                      drawWidth, drawHeight)
        ctx.restore()
    }
}
