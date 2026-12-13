import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window

Window {
    id: tipWindow
    required property Item anchorItem
    required property ThemePalette theme
    property var hit: ({})
    objectName: "wordTipWindow"
    transientParent: anchorItem.Window.window
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus
           | Qt.WindowStaysOnTopHint
    color: "transparent"
    readonly property rect work: desktop.screenWorkArea(anchor)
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
    Rectangle {
        id: wordTip
        objectName: "wordTip"
        readonly property var hit: tipWindow.hit
        readonly property string wordKey: hit.reading === undefined ? "" :
            [hit.line, hit.historyId, hit.version, hit.begin16, hit.end16, hit.preview].join("/")
        onWordKeyChanged: tipViewport.contentY = 0
        visible: tipWindow.visible
        width: Math.min(tipWindow.work.width, 560, Math.max(192, 29 + Math.max(tipText.implicitWidth,
                        tipHeader.preferredWidth, tipReading.implicitWidth + 16)))
        height: Math.min(tipWindow.work.height / 2, tipContent.implicitHeight + 20)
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
        color: tipWindow.theme.window
        border.color: tipWindow.theme.controlBorder
        radius: 9
        Flickable {
            id: tipViewport
            objectName: "wordTipViewport"
            anchors.fill: parent
            anchors.margins: 10
            contentWidth: width
            contentHeight: tipContent.implicitHeight
            interactive: false
            clip: true
            ScrollIndicator.vertical: ScrollIndicator {
                active: tipViewport.contentHeight > tipViewport.height
                palette.mid: tipWindow.theme.accentInk
            }
            Column {
                id: tipContent
                width: Math.max(0, tipViewport.width - 9)
                spacing: 8
                Rectangle {
                    id: tipHeader
                    readonly property int inset: 10
                    readonly property int gap: 8
                    readonly property bool hasLevel: tipLevel.text.length > 0
                    readonly property real preferredWidth: 2 * inset + 3 + tipHeadword.implicitWidth +
                        (hasLevel ? gap + levelBadge.width : 0)
                    width: parent.width
                    height: Math.max(tipHeadword.height, hasLevel ? levelBadge.height : 0) + 14
                    color: tipWindow.theme.selected
                    radius: 6
                    Rectangle {
                        objectName: "wordTipAccent"
                        anchors { left: parent.left; top: parent.top; bottom: parent.bottom; margins: 4 }
                        width: 3
                        radius: 2
                        color: tipWindow.theme.accent
                    }
                    Text {
                        id: tipHeadword
                        x: tipHeader.inset + 3
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, tipHeader.width - x - tipHeader.inset -
                                        (tipHeader.hasLevel ? levelBadge.width + tipHeader.gap : 0))
                        wrapMode: Text.WrapAnywhere
                        text: wordTip.hit.surface || ""
                        textFormat: Text.PlainText
                        color: tipWindow.theme.ink
                        font.family: "Yu Gothic UI"
                        font.pointSize: desktop.view.lookupFontSize + 2
                        font.weight: Font.DemiBold
                    }
                    Rectangle {
                        id: levelBadge
                        objectName: "wordTipLevel"
                        anchors { right: parent.right; rightMargin: tipHeader.inset; verticalCenter: parent.verticalCenter }
                        width: tipLevel.implicitWidth + 12
                        height: tipLevel.implicitHeight + 4
                        visible: tipHeader.hasLevel
                        radius: height / 2
                        color: tipWindow.theme.detail
                        Text {
                            id: tipLevel
                            anchors.centerIn: parent
                            text: wordTip.hit.level || ""
                            textFormat: Text.PlainText
                            color: tipWindow.theme.selectedText
                            font.family: "Segoe UI"
                            font.pointSize: Math.max(1, desktop.view.lookupFontSize - 2)
                            font.weight: Font.DemiBold
                        }
                    }
                }
                Rectangle {
                    objectName: "wordTipReading"
                    width: Math.min(parent.width, tipReading.implicitWidth + 16)
                    height: tipReading.height + 8
                    visible: tipReading.text.length > 0
                    color: tipWindow.theme.secondary
                    radius: 5
                    Text {
                        id: tipReading
                        x: 8
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, parent.width - 16)
                        text: [wordTip.hit.reading, wordTip.hit.pos1].filter(value => !!value).join("  ·  ")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: tipWindow.theme.selectedText
                        font.family: "Yu Gothic UI"
                        font.pointSize: desktop.view.lookupFontSize
                    }
                }
                Text {
                    id: tipText
                    width: parent.width
                    text: wordTip.hit.definition || ""
                    visible: text.length > 0
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: tipWindow.theme.ink
                    font.family: "Microsoft YaHei UI"
                    font.pointSize: desktop.view.lookupFontSize
                }
            }
        }
    }
}
