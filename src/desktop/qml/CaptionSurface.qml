import QtQuick
import QtQuick.Controls.Basic
import MyASR.Desktop 1.0

Rectangle {
    id: root
    property bool preview: false
    property var host: preview ? null : overlayHost
    implicitHeight: desiredHeight
    color: desktop.view.background
    radius: 8
    readonly property real desiredHeight: 48 + mainPane.neededHeight
            + (previewPane.visible ? previewPane.neededHeight + 5 : 0)
    onDesiredHeightChanged: if (host) host.layoutLater()
    property bool hovered: hover.hovered
    HoverHandler { id: hover; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onPressed: if (root.host) root.host.moveOverlay()
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: (eventPoint) => { if (!root.preview) menu.popup(eventPoint.position) }
    }
    Menu {
        id: menu
        popupType: Popup.Item
        MenuItem { text: "隐藏浮窗"; onTriggered: desktop.command(Commands.ToggleVisible) }
        MenuItem { text: "打开工作台"; onTriggered: desktop.command(Commands.Settings) }
        MenuItem { objectName: "quitMenuItem"; text: "退出"; onTriggered: desktop.command(Commands.Quit) }
    }
    Row {
        id: status
        x: 12; y: 8
        width: Math.max(0, parent.width - 24 - (actions.visible ? actions.width + 5 : 0))
        height: 24; spacing: 4
        Rectangle {
            id: dot
            objectName: "statusDot"
            anchors.verticalCenter: parent.verticalCenter
            width: 7; height: 7; radius: 4
            color: desktop.view.tone === "green" ? "#45c77a" : desktop.view.tone === "amber" ? "#e7ad4b" : desktop.view.tone === "red" ? "#ed6a68" : "#9299a3"
            SequentialAnimation on opacity {
                running: desktop.view.processing && !desktop.view.reducedMotion && root.visible
                loops: Animation.Infinite
                NumberAnimation { to: 0.45; duration: 1500; easing.type: Easing.InOutSine }
                NumberAnimation { to: 1; duration: 1500; easing.type: Easing.InOutSine }
                onRunningChanged: if (!running) dot.opacity = 1
            }
        }
        Text {
            id: statusText
            objectName: "overlayStatus"
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, Math.max(0, parent.width - dot.width - language.width - divider.width - 3 * status.spacing))
            color: desktop.view.tone === "red" ? dot.color : desktop.view.foreground
            text: desktop.view.indicator
            elide: Text.ElideRight
            textFormat: Text.PlainText
            Accessible.name: desktop.view.indicator
            Accessible.role: Accessible.StaticText
            font.pixelSize: 12
        }
        Text { id: divider; anchors.verticalCenter: parent.verticalCenter; text: "|"; color: desktop.view.foreground; opacity: 0.5 }
        Text { id: language; anchors.verticalCenter: parent.verticalCenter; text: desktop.view.language; color: desktop.view.foreground; font.pixelSize: 12 }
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
            if (root.host) root.host.invalidateWordHover()
        }
        onXChanged: if (root.host) root.host.invalidateWordHover()
        onYChanged: if (root.host) root.host.invalidateWordHover()
        onWidthChanged: if (root.host) root.host.invalidateWordHover()
        onHeightChanged: if (root.host) root.host.invalidateWordHover()
        onVisibleChanged: if (root.host) root.host.invalidateWordHover()
        onContentYChanged: if (root.host) root.host.invalidateWordHover()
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
            onContentHeightChanged: if (root.host) root.host.invalidateWordHover()
            onFontChanged: if (root.host) root.host.invalidateWordHover()
        }
    }
    Item {
        onYChanged: if (root.host) root.host.invalidateWordHover()
        anchors { top: status.bottom; topMargin: 5; left: parent.left; right: parent.right
                  leftMargin: 12; rightMargin: 12; bottom: parent.bottom; bottomMargin: 8 }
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
    component ActionButton: Button {
        focusPolicy: Qt.NoFocus
        palette.button: desktop.view.darkTheme ? "#313a35" : "#edf2ed"
        palette.buttonText: desktop.view.darkTheme ? "#eef6ef" : "#263a2c"
    }
    component NavButton: ActionButton {
        id: button
        required property int commandId
        property bool holding: false
        focusPolicy: Qt.NoFocus
        width: 24; height: 28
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
            target: root.host
            function onVisibleChanged() { if (root.host && !root.host.visible) button.cancelHold() }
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
        id: actions
        objectName: "overlayActions"
        anchors { top: parent.top; topMargin: 4; right: parent.right; rightMargin: 12 }
        spacing: 3
        visible: !root.preview && root.hovered
        ActionButton {
            text: "回到实时"; visible: desktop.view.live === true
            width: 54; height: 28; focusPolicy: Qt.NoFocus
            onClicked: desktop.command(Commands.Live)
        }
        NavButton { objectName: "previous"; text: "‹"; Accessible.name: "上一句"; enabled: desktop.view.previous; commandId: Commands.Previous }
        NavButton { objectName: "next"; text: "›"; Accessible.name: "下一句"; enabled: desktop.view.next; commandId: Commands.Next }
        ActionButton { text: "⋯"; Accessible.name: "浮窗选项"; width: 24; height: 28; focusPolicy: Qt.NoFocus; onClicked: menu.popup() }
    }
    Rectangle {
        id: wordTip
        objectName: "wordTip"
        readonly property var hit: root.host ? root.host.wordTip : ({})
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
        visible: !root.preview
        width: 8
        cursorShape: Qt.SizeHorCursor
        onPressed: if (root.host) root.host.resizeOverlay()
    }
}