import QtQuick
import QtQuick.Controls.Basic
import MyASR.Desktop 1.0

Rectangle {
    id: root
    color: desktop.view.background
    radius: 8
    readonly property real desiredHeight: 86 + mainPane.neededHeight
            + (previewPane.visible ? previewPane.neededHeight + 5 : 0)
    onDesiredHeightChanged: overlayHost.layoutLater()
    HoverHandler { acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onPressed: overlayHost.moveOverlay()
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: (eventPoint) => menu.popup(eventPoint.position)
    }
    Menu {
        id: menu
        popupType: Popup.Item
        MenuItem { text: "隐藏浮窗"; onTriggered: desktop.command(Commands.ToggleVisible) }
        MenuItem { text: "设置"; onTriggered: desktop.command(Commands.Settings) }
        MenuItem { text: "退出"; onTriggered: desktop.command(Commands.Quit) }
    }
    Text {
        id: status
        x: 12; y: 5; width: parent.width - 24
        color: desktop.view.foreground
        elide: Text.ElideRight
        textFormat: Text.PlainText
        text: [desktop.view.status, desktop.view.route, desktop.view.model,
               desktop.view.target].filter(s => s).join("  ·  ")
    }
    component CaptionPane: Flickable {
        id: pane
        required property string value
        required property string documentName
        readonly property real neededHeight: document.contentHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: width
        contentHeight: document.height
        onValueChanged: {
            contentY = 0
            overlayHost.invalidateWordHover()
        }
        onXChanged: overlayHost.invalidateWordHover()
        onYChanged: overlayHost.invalidateWordHover()
        onWidthChanged: overlayHost.invalidateWordHover()
        onHeightChanged: overlayHost.invalidateWordHover()
        onVisibleChanged: overlayHost.invalidateWordHover()
        onContentYChanged: overlayHost.invalidateWordHover()
        ScrollBar.vertical: ScrollBar { }
        TextEdit {
            id: document
            objectName: pane.documentName
            width: parent.width
            text: pane.value
            color: desktop.view.foreground
            font: desktop.view.font
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            readOnly: true
            activeFocusOnPress: false
            selectByMouse: false
            selectByKeyboard: false
            padding: 0
            onContentHeightChanged: overlayHost.invalidateWordHover()
            onFontChanged: overlayHost.invalidateWordHover()
        }
    }
    Item {
        onYChanged: overlayHost.invalidateWordHover()
        anchors { top: status.bottom; topMargin: 5; left: parent.left; right: parent.right
                  leftMargin: 12; rightMargin: 12; bottom: nav.top; bottomMargin: 5 }
        CaptionPane {
            id: mainPane
            objectName: "mainPane"
            width: parent.width
            height: parent.height - (previewPane.visible ? previewPane.height + 5 : 0)
            value: desktop.view.main
            documentName: "mainText"
        }
        CaptionPane {
            id: previewPane
            objectName: "previewPane"
            anchors.bottom: parent.bottom
            width: parent.width
            height: Math.min(neededHeight, parent.height / 2)
            visible: value.length > 0
            value: desktop.view.preview
            documentName: "previewText"
        }
    }
    component NavButton: Button {
        id: button
        required property int commandId
        property bool holding: false
        focusPolicy: Qt.NoFocus
        width: 40; height: 32
        onPressed: {
            holding = true
            desktop.command(commandId)
            if (holding) delay.start()
        }
        function cancelHold() {
            holding = false
            delay.stop()
            repeatTimer.stop()
        }
        onReleased: cancelHold()
        onCanceled: cancelHold()
        onEnabledChanged: if (!enabled) cancelHold()
        onDownChanged: if (!down) cancelHold()
        Connections {
            target: overlayHost
            function onVisibleChanged() { if (!overlayHost.visible) button.cancelHold() }
        }
        Timer {
            id: delay
            interval: 400
            onTriggered: if (button.holding) repeatTimer.start()
        }
        Timer {
            id: repeatTimer
            interval: 110; repeat: true
            onTriggered: if (button.holding) desktop.command(button.commandId)
        }
    }
    Row {
        id: nav
        anchors { bottom: parent.bottom; bottomMargin: 5; horizontalCenter: parent.horizontalCenter }
        spacing: 6
        NavButton {
            objectName: "previous"; text: "‹"; Accessible.name: "上一句"
            enabled: desktop.view.previous; commandId: Commands.Previous
        }
        NavButton {
            objectName: "next"; text: "›"; Accessible.name: "下一句"
            enabled: desktop.view.next; commandId: Commands.Next
        }
        Button {
            text: "回到实时"; enabled: desktop.view.live
            height: 32; focusPolicy: Qt.NoFocus
            onClicked: desktop.command(Commands.Live)
        }
    }
    Rectangle {
        id: wordTip
        objectName: "wordTip"
        readonly property var hit: overlayHost.wordTip
        readonly property string wordKey: hit.reading === undefined ? "" :
            [hit.historyId, hit.version, hit.begin16, hit.end16, hit.preview].join("/")
        onWordKeyChanged: tipViewport.contentY = 0
        visible: wordKey.length > 0
        z: 2
        x: Math.max(4, Math.min((hit.x || 0) + 12, root.width - width - 4))
        y: {
            const mouseY = hit.y || 0
            const below = mouseY + 16
            return below + height < root.height - 4 ? below : Math.max(4, mouseY - height - 8)
        }
        width: Math.min(root.width - 8, 460, tipText.implicitWidth + 20)
        height: Math.min(root.height - 8, tipText.contentHeight + 14)
        color: "#161b22"
        border.color: "#767e8c"
        radius: 6
        Flickable {
            id: tipViewport
            objectName: "wordTipViewport"
            anchors.fill: parent
            anchors.margins: 7
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            contentWidth: width
            contentHeight: tipText.contentHeight
            interactive: false
            clip: true
            ScrollIndicator.vertical: ScrollIndicator {
                active: tipViewport.contentHeight > tipViewport.height
            }
            Text {
                id: tipText
                width: tipViewport.width
                text: [wordTip.hit.reading, wordTip.hit.definition].filter(v => v).join("\n")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: "#f5f6f7"
                font.pointSize: 11
            }
        }
    }
    MouseArea {
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        width: 8
        cursorShape: Qt.SizeHorCursor
        onPressed: overlayHost.resizeOverlay()
    }
}
