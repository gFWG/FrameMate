import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window

Window {
    id: tipWindow
    required property Item anchorItem
    readonly property bool hovered: tipHover.hovered
    property alias viewport: tipViewport
    property var hit: ({})
    objectName: "wordTipWindow"
    transientParent: anchorItem.Window.window
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus
           | (anchorItem.preview ? 0 : Qt.WindowStaysOnTopHint)
    color: "transparent"
    readonly property rect screenWork: desktop.screenWorkArea(anchor)
    readonly property rect work: {
        if (!anchorItem.preview || !anchorItem.Window.window) return screenWork
        const w = anchorItem.Window.window
        const left = Math.max(screenWork.x, w.x)
        const top = Math.max(screenWork.y, w.y)
        const right = Math.min(screenWork.x + screenWork.width, w.x + w.width)
        const bottom = Math.min(screenWork.y + screenWork.height, w.y + w.height)
        return Qt.rect(left, top, Math.max(1, right - left), Math.max(1, bottom - top))
    }
    readonly property point anchor: {
        // mapToGlobal does not itself notify bindings when an ancestor moves.
        const windowX = anchorItem.Window.window ? anchorItem.Window.window.x : 0
        const windowY = anchorItem.Window.window ? anchorItem.Window.window.y : 0
        const localX = anchorItem.x
        const localY = anchorItem.y
        return anchorItem.mapToGlobal(wordTip.hit.x || 0, wordTip.hit.y || 0)
    }
    x: Math.round(Math.max(work.x, Math.min(anchor.x + 12, work.x + work.width - width)))
    y: Math.round(anchor.y + 16 + height <= work.y + work.height
                  ? Math.max(work.y, anchor.y + 16)
                  : Math.max(work.y, Math.min(anchor.y - height - 8, work.y + work.height - height)))
    width: wordTip.width
    height: wordTip.height
    visible: wordTip.wordKey.length > 0 && anchorItem.visible && !!anchorItem.Window.window && anchorItem.Window.window.visible
             && (!anchorItem.preview || (anchorItem.Window.window.active && anchorItem.Window.window.visibility !== Window.Minimized))
    Rectangle {
        id: wordTip
        objectName: "wordTip"
        readonly property var hit: tipWindow.hit
        readonly property string wordKey: hit.reading === undefined ? "" :
            [hit.line, hit.historyId, hit.version, hit.begin16, hit.end16, hit.preview].join("/")
        onWordKeyChanged: tipViewport.contentY = 0
        visible: tipWindow.visible
        width: Math.min(tipWindow.work.width, 560, Math.max(130, tipText.implicitWidth + 20,
                        tipHeadword.implicitWidth + tipLevel.implicitWidth + 29, tipReading.implicitWidth + 20))
        height: Math.min(tipWindow.screenWork.height / 2, tipWindow.work.height, tipContent.implicitHeight + 14)
        HoverHandler {
            id: tipHover
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        }
        WheelHandler {
            onWheel: (event) => {
                const delta = event.pixelDelta.y || event.angleDelta.y / 120 * 48
                tipViewport.contentY = Math.max(0, Math.min(tipViewport.contentHeight - tipViewport.height,
                                                            tipViewport.contentY - delta))
                event.accepted = true
            }
        }
        color: desktop.view.darkTheme ? "#202b25" : "#f8faf8"
        border.color: desktop.view.darkTheme ? "#718077" : "#a9b9ae"
        radius: 6
        Flickable {
            id: tipViewport
            objectName: "wordTipViewport"
            anchors.fill: parent
            anchors.margins: 7
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            contentWidth: width
            contentHeight: tipContent.implicitHeight
            interactive: false
            clip: true
            ScrollIndicator.vertical: ScrollIndicator {
                active: tipViewport.contentHeight > tipViewport.height
            }
            Column {
                id: tipContent
                width: tipViewport.width
                spacing: 3
                Row {
                    id: tipHeader
                    width: parent.width
                    spacing: 9
                    Text {
                        id: tipHeadword
                        width: Math.min(implicitWidth, Math.max(0, tipHeader.width - tipLevel.implicitWidth - tipHeader.spacing))
                        wrapMode: Text.WrapAnywhere
                        text: wordTip.hit.surface || ""
                        textFormat: Text.PlainText
                        color: desktop.view.darkTheme ? "#f2f7f2" : "#263a2e"
                        font.family: "Yu Gothic UI"
                        font.pointSize: desktop.view.lookupFontSize + 2
                        font.weight: Font.DemiBold
                    }
                    Text {
                        id: tipLevel
                        anchors.verticalCenter: parent.verticalCenter
                        text: wordTip.hit.level || ""
                        visible: text.length > 0
                        color: desktop.view.darkTheme ? "#a1d9b8" : "#216248"
                        font.family: "Segoe UI"
                        font.pointSize: Math.max(1, desktop.view.lookupFontSize - 2)
                    }
                }
                Text {
                    id: tipReading
                    width: parent.width
                    text: [wordTip.hit.reading, wordTip.hit.pos1].filter(value => !!value).join("  ·  ")
                    visible: text.length > 0
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: desktop.view.darkTheme ? "#b7c2bc" : "#52615b"
                    font.family: "Yu Gothic UI"
                    font.pointSize: desktop.view.lookupFontSize
                }
                Text {
                    id: tipText
                    width: parent.width
                    text: wordTip.hit.definition || ""
                    visible: text.length > 0
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: desktop.view.darkTheme ? "#f2f7f2" : "#263a2e"
                    font.family: "Microsoft YaHei UI"
                    font.pointSize: desktop.view.lookupFontSize
                }
            }
        }
    }
}
