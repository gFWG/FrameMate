import QtQuick
import QtQuick.Controls.Basic
import MyASR.Desktop 1.0

Rectangle {
    id: root
    property bool preview: false
    property var host: preview ? null : overlayHost
    readonly property bool compactToolbar: !preview && width < 420
    implicitHeight: desiredHeight
    color: desktop.view.background
    radius: 9
    border.width: 1
    border.color: color.hslLightness < 0.5 ? "#26ffffff" : "#26000000"
    readonly property real desiredHeight: 57 + (compactToolbar ? 28 : 0) + mainPane.neededHeight
            + (previewPane.visible ? previewPane.neededHeight + 12 : 0)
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
        font.family: "Microsoft YaHei UI"
        font.pixelSize: 14
        palette.window: desktop.view.darkTheme ? "#2a312e" : "#ffffff"
        readonly property color menuInk: desktop.view.darkTheme ? "#f0f4f0" : "#1c2723"
        palette.windowText: menuInk
        palette.text: menuInk
        palette.highlight: desktop.view.darkTheme ? "#324a3d" : "#dcebe2"
        palette.highlightedText: menuInk
        background: Rectangle {
            implicitWidth: 180
            implicitHeight: 40
            radius: 6
            color: menu.palette.window
            border.color: desktop.view.darkTheme ? "#49554e" : "#d6dfda"
        }
        MenuItem { text: "隐藏浮窗"; onTriggered: desktop.command(Commands.ToggleVisible) }
        MenuItem { text: "打开工作台"; onTriggered: desktop.command(Commands.Settings) }
        MenuItem { objectName: "quitMenuItem"; text: "退出"; onTriggered: desktop.command(Commands.Quit) }
    }
    Row {
        id: status
        x: 17; y: 10
        width: Math.max(0, parent.width - 34 - (root.preview || root.compactToolbar ? 0 : actions.width + 7))
        height: 25; spacing: 7
        Rectangle {
            id: dot
            objectName: "statusDot"
            anchors.verticalCenter: parent.verticalCenter
            width: 8; height: 8; radius: 4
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
            color: desktop.view.tone === "red" && root.color.hslLightness < 0.35
                   ? dot.color : desktop.view.foreground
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
        anchors { top: status.bottom; topMargin: root.compactToolbar ? 36 : 8; left: parent.left; right: parent.right
                  leftMargin: 17; rightMargin: 17; bottom: parent.bottom; bottomMargin: 14 }
        CaptionPane {
            id: mainPane
            objectName: "mainPane"
            width: parent.width
            height: Math.max(0, parent.height - (previewPane.visible ? previewPane.height + 12 : 0))
            value: desktop.view.main
            documentName: "mainText"
        }
        Rectangle {
            visible: previewPane.visible
            anchors { left: parent.left; right: parent.right; bottom: previewPane.top; bottomMargin: 6 }
            height: 1
            color: desktop.view.foreground
            opacity: 0.25
        }
        CaptionPane {
            id: previewPane
            objectName: "previewPane"
            anchors.bottom: parent.bottom
            width: parent.width
            height: Math.min(neededHeight, parent.height / 2)
            visible: value.length > 0
            opacity: 0.82
            value: desktop.view.preview
            documentName: "previewText"
        }
    }
    component ActionButton: Button {
        id: control
        property bool usesGlyph: false
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        contentItem: Text {
            text: control.text
            color: desktop.view.foreground
            opacity: control.enabled ? 1 : 0.38
            font.pixelSize: 12
            font.family: control.usesGlyph ? "Segoe MDL2 Assets" : "Segoe UI"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 4
            color: control.down || control.hovered ? Qt.rgba(0.5, 0.56, 0.53, 0.24) : "transparent"
        }
    }
    component NavButton: ActionButton {
        id: button
        required property int commandId
        property bool holding: false
        focusPolicy: Qt.NoFocus
        width: 25; height: 25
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
        anchors { top: parent.top; topMargin: root.compactToolbar ? 38 : 10; right: parent.right; rightMargin: 17 }
        width: 168; height: 25
        spacing: 2
        visible: !root.preview && root.hovered
        ActionButton {
            text: "回到实时"; opacity: desktop.view.live === true ? 1 : 0
            enabled: desktop.view.live === true
            width: 60; height: 25
            background: Rectangle {
                radius: 4
                color: parent.down || parent.hovered ? Qt.rgba(0.5, 0.56, 0.53, 0.24) : "transparent"
                border.color: desktop.view.foreground
                border.width: 1
            }
            onClicked: desktop.command(Commands.Live)
        }
        NavButton { objectName: "previous"; usesGlyph: true; text: "\uE76B"; Accessible.name: "上一句"; enabled: desktop.view.previous; commandId: Commands.Previous }
        NavButton { objectName: "next"; usesGlyph: true; text: "\uE76C"; Accessible.name: "下一句"; enabled: desktop.view.next; commandId: Commands.Next }
        ActionButton { usesGlyph: true; text: "\uE7C2"; Accessible.name: "移动浮窗"; width: 25; height: 25; onPressed: if (root.host) root.host.moveOverlay() }
        ActionButton { usesGlyph: true; text: "\uE712"; Accessible.name: "浮窗选项"; width: 25; height: 25; onClicked: menu.popup() }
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
                color: desktop.view.darkTheme ? "#f2f7f2" : "#263a2e"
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