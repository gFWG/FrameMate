import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window
import MyASR.Desktop 1.0

Rectangle {
    id: root
    property bool preview: false
    property bool previewEditable: false
    // A draft in the workbench can override the saved appearance.
    property var previewStyle: null
    readonly property color foregroundColor: previewStyle && previewStyle.foreground !== undefined
                                             ? previewStyle.foreground : desktop.view.foreground
    readonly property color backgroundColor: previewStyle && previewStyle.background !== undefined
                                             ? previewStyle.background : desktop.view.background
    readonly property real outlineWidth: previewStyle && previewStyle.outlineWidth !== undefined
                                         ? previewStyle.outlineWidth : (desktop.view.outlineWidth || 0)
    readonly property bool textShadow: previewStyle && previewStyle.shadow !== undefined
                                       ? previewStyle.shadow : desktop.view.shadow === true
    property real previewAnchorTop: 142
    property real previewMinY: 0
    property real previewLeftFraction: 0.06
    property real previewWidthFraction: 0.88
    property real previewVerticalOffset: 0
    readonly property real previewWidth: parent ? Math.min(parent.width, Math.max(260, parent.width * previewWidthFraction)) : 0
    readonly property real previewX: parent ? Math.max(0, Math.min(parent.width - previewWidth, parent.width * previewLeftFraction)) : 0
    readonly property real previewY: parent ? Math.max(Math.min(previewMinY, Math.max(0, parent.height - height)), Math.min(parent.height - height, previewAnchorTop + previewVerticalOffset)) : 0
    property var previewWordTip: ({})
    Timer {
        id: previewTipClose
        interval: 220
        onTriggered: if (!tipWindow.hovered) root.previewWordTip = ({})
    }
    property var host: preview ? null : overlayHost
    function validatePreviewTip() {
        if (previewWordTip.reading === undefined) return
        const pane = previewWordTip.preview ? previewPane : mainPane
        const hit = desktop.wordAt(!!previewWordTip.preview, pane.value, previewWordTip.begin16)
        if (hit.reading === undefined || hit.begin16 !== previewWordTip.begin16) {
            previewWordTip = ({})
            return
        }
        previewWordTip = Object.assign({}, hit, { x: previewWordTip.x, y: previewWordTip.y })
    }
    Connections {
        target: desktop
        function onWordContextChanged() { root.validatePreviewTip() }
    }
    readonly property bool compactToolbar: width < 420
    implicitHeight: desiredHeight
    color: backgroundColor
    radius: 9
    border.width: 1
    border.color: color.hslLightness < 0.5 ? "#26ffffff" : "#26000000"
    readonly property real desiredHeight: 67 + (compactToolbar ? 28 : 0) + mainPane.neededHeight
            + (previewPane.visible ? previewPane.neededHeight + 12 : 0)
    onDesiredHeightChanged: if (host) host.layoutLater()
    property bool hovered: hover.hovered
    HoverHandler { id: hover; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad }

    MouseArea {
        anchors.fill: parent
        enabled: !!root.host
        acceptedButtons: Qt.LeftButton
        onPressed: if (root.host) root.host.moveOverlay()
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: (eventPoint) => { if (!root.preview) menu.popup(eventPoint.position) }
    }
    Menu {
        id: menu
        objectName: "captionMenu"
        popupType: Popup.Window
        property bool workbenchPending: false
        property bool dismissalComplete: true
        function deliverWorkbench() {
            Qt.callLater(() => {
                if (!menu.workbenchPending || !menu.dismissalComplete) return
                menu.workbenchPending = false
                desktop.command(Commands.Settings)
            })
        }
        onAboutToShow: dismissalComplete = false
        onClosed: {
            dismissalComplete = true
            if (workbenchPending) deliverWorkbench()
        }
        onOpened: if (root.host) root.host.presentCaptionMenu(contentItem, Qt.size(implicitWidth, implicitHeight))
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
        MenuItem { objectName: "hideMenuItem"; text: "隐藏浮窗"; onTriggered: desktop.command(Commands.ToggleVisible) }
        MenuItem {
            objectName: "settingsMenuItem"
            text: "打开工作台"
            onTriggered: {
                menu.workbenchPending = true
                if (menu.dismissalComplete) menu.deliverWorkbench()
            }
        }
        MenuItem { objectName: "quitMenuItem"; text: "退出"; onTriggered: desktop.command(Commands.Quit) }
    }
    Row {
        id: status
        x: 17; y: 10
        width: Math.max(0, parent.width - 34 - (root.compactToolbar ? 0 : actions.width + 7))
        height: 25; spacing: 7
        Rectangle {
            id: dot
            objectName: "statusDot"
            anchors.verticalCenter: parent.verticalCenter
            width: 8; height: 8; radius: 4
            color: desktop.view.tone === "green" ? "#7ce5a1" : desktop.view.tone === "amber" ? "#f2bc66" : desktop.view.tone === "red" ? "#ff8179" : "#b0b7b3"
            border.color: "#7514251e"
            SequentialAnimation on opacity {
                running: desktop.view.processing && !desktop.view.reducedMotion && root.visible
                loops: Animation.Infinite
                NumberAnimation { to: 0.45; duration: 1600; easing.type: Easing.InOutSine }
                NumberAnimation { to: 1; duration: 1600; easing.type: Easing.InOutSine }
                onRunningChanged: if (!running) dot.opacity = 1
            }
        }
        Text {
            id: statusText
            objectName: "overlayStatus"
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, Math.max(0, parent.width - dot.width - language.width - divider.width - 3 * status.spacing))
            color: desktop.view.tone === "red" && root.color.hslLightness < 0.35
                   ? dot.color : root.foregroundColor
            text: desktop.view.indicator
            elide: Text.ElideRight
            textFormat: Text.PlainText
            Accessible.name: desktop.view.indicator
            Accessible.role: Accessible.StaticText
            font.pixelSize: 12
            font.family: "Microsoft YaHei UI"
            font.weight: Font.Medium
            opacity: 0.9
        }
        Text { id: divider; anchors.verticalCenter: parent.verticalCenter; text: "|"; color: root.foregroundColor; opacity: 0.5 }
        Text { id: language; anchors.verticalCenter: parent.verticalCenter; text: desktop.view.language; color: root.foregroundColor; font.pixelSize: 12; font.family: "Microsoft YaHei UI" }
    }
    component CaptionPane: Flickable {
        id: pane
        required property string value
        required property string documentName
        property bool secondary: false
        readonly property real neededHeight: document.contentHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: width
        contentHeight: document.height
        onValueChanged: {
            contentY = 0
            if (root.previewWordTip.preview === pane.secondary) root.previewWordTip = ({})
            if (root.host) root.host.invalidateWordHover()
        }
        onXChanged: if (root.host) root.host.invalidateWordHover()
        onYChanged: if (root.host) root.host.invalidateWordHover()
        onWidthChanged: if (root.host) root.host.invalidateWordHover()
        onHeightChanged: if (root.host) root.host.invalidateWordHover()
        onVisibleChanged: if (root.host) root.host.invalidateWordHover()
        onContentYChanged: {
            if (root.host) root.host.invalidateWordHover()
            if (root.previewEditable && previewHover.hovered)
                Qt.callLater(previewHover.updateTip)
        }
        Connections {
            target: desktop
            function onWordContextChanged() {
                if (root.previewEditable && previewHover.hovered)
                    Qt.callLater(previewHover.updateTip)
                else if (root.previewEditable && document.activeFocus)
                    Qt.callLater(document.showKeyboardTip)
            }
        }
        Rectangle {
            anchors.fill: parent
            color: "transparent"
            border.color: root.foregroundColor
            border.width: 1
            radius: 3
            visible: root.previewEditable && document.activeFocus
            z: 1
        }
        ScrollBar.vertical: ScrollBar { }
        CaptionEffects {
            width: document.width
            text: pane.value
            font: document.font
            foreground: root.foregroundColor
            outlineWidth: root.outlineWidth
            shadow: root.textShadow
        }
        TextEdit {
            id: document
            objectName: pane.documentName
            width: parent.width
            text: pane.value
            color: root.foregroundColor
            font: root.previewStyle
                  ? (pane.secondary ? root.previewStyle.secondaryFont : root.previewStyle.font)
                  : (pane.secondary ? desktop.view.secondaryFont : desktop.view.font)
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            Component.onCompleted: desktop.markLookupWords(textDocument, pane.secondary)
            readOnly: true
            activeFocusOnTab: root.previewEditable
            activeFocusOnPress: root.previewEditable
            selectByMouse: false
            selectByKeyboard: root.previewEditable
            padding: 0
            Accessible.name: pane.secondary ? "最新一句，使用方向键查词" : "字幕，使用方向键查词"
            function showKeyboardTip() {
                if (!root.previewEditable || !activeFocus)
                    return
                previewTipClose.stop()
                const position = Math.min(cursorPosition, Math.max(0, document.length - 1))
                const caret = positionToRectangle(position)
                const hit = desktop.wordAtCursor(pane.secondary, pane.value, textDocument, position)
                if (hit.reading === undefined) {
                    root.previewWordTip = ({})
                    return
                }
                const location = document.mapToItem(root, caret.x, caret.y + caret.height)
                root.previewWordTip = Object.assign({}, hit, { x: location.x, y: location.y })
            }
            onCursorPositionChanged: showKeyboardTip()
            onActiveFocusChanged: {
                if (activeFocus)
                    showKeyboardTip()
                else if (root.previewEditable && !previewHover.hovered)
                    root.previewWordTip = ({})
            }
            Keys.onEscapePressed: (event) => {
                if (!root.previewEditable) return
                root.previewWordTip = ({})
                event.accepted = true
            }
            onContentHeightChanged: if (root.host) root.host.invalidateWordHover()
            onFontChanged: if (root.host) root.host.invalidateWordHover()
            TapHandler {
                enabled: root.previewEditable
                acceptedButtons: Qt.LeftButton
                onTapped: (eventPoint) => {
                    document.forceActiveFocus(Qt.MouseFocusReason)
                    const hit = desktop.wordAtPoint(pane.secondary, pane.value, document, eventPoint.position)
                    if (hit.reading === undefined) {
                        root.previewWordTip = ({})
                        return
                    }
                    document.cursorPosition = document.positionAt(eventPoint.position.x, eventPoint.position.y)
                    const location = document.mapToItem(root, eventPoint.position.x, eventPoint.position.y)
                    root.previewWordTip = Object.assign({}, hit, { x: location.x, y: location.y })
                }
            }
            HoverHandler {
                id: previewHover
                enabled: root.previewEditable
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                function updateTip() {
                    if (!hovered) {
                        if (!document.activeFocus)
                            previewTipClose.restart()
                        return
                    }
                    previewTipClose.stop()
                    const hit = desktop.wordAtPoint(pane.secondary, pane.value, document, point.position)
                    if (hit.reading === undefined) {
                        previewTipClose.restart()
                        return
                    }
                    const location = document.mapToItem(root, point.position.x, point.position.y)
                    root.previewWordTip = Object.assign({}, hit, { x: location.x, y: location.y })
                }
                onHoveredChanged: updateTip()
                onPointChanged: updateTip()
            }
            WheelHandler {
                enabled: root.previewEditable
                onWheel: (event) => {
                    const hit = desktop.wordAtPoint(pane.secondary, pane.value, document, Qt.point(event.x, event.y))
                    if (hit.reading === undefined || hit.begin16 !== root.previewWordTip.begin16 ||
                            tipWindow.viewport.contentHeight <= tipWindow.viewport.height) {
                        event.accepted = false
                        return
                    }
                    const delta = event.pixelDelta.y || event.angleDelta.y / 120 * 48
                    tipWindow.viewport.contentY = Math.max(0, Math.min(tipWindow.viewport.contentHeight - tipWindow.viewport.height,
                                                                tipWindow.viewport.contentY - delta))
                    event.accepted = true
                }
            }
        }
    }
    Item {
        onYChanged: if (root.host) root.host.invalidateWordHover()
        anchors { top: status.bottom; topMargin: root.compactToolbar ? 41 : 13; left: parent.left; right: parent.right
                  leftMargin: 17; rightMargin: 17; bottom: parent.bottom; bottomMargin: 19 }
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
            color: root.foregroundColor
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
            secondary: true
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
            color: root.foregroundColor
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
        visible: root.hovered
        ActionButton {
            text: "回到实时"; opacity: desktop.view.live === true ? 1 : 0
            enabled: desktop.view.live === true
            width: 60; height: 25
            background: Rectangle {
                radius: 4
                color: parent.down || parent.hovered ? Qt.rgba(0.5, 0.56, 0.53, 0.24) : "transparent"
                border.color: root.foregroundColor
                border.width: 1
            }
            onClicked: desktop.command(Commands.Live)
        }
        NavButton { objectName: "previous"; usesGlyph: true; text: "\uE76B"; Accessible.name: "上一句"; enabled: desktop.view.previous; commandId: Commands.Previous }
        NavButton { objectName: "next"; usesGlyph: true; text: "\uE76C"; Accessible.name: "下一句"; enabled: desktop.view.next; commandId: Commands.Next }
        ActionButton {
            usesGlyph: true; text: "\uE7C2"; Accessible.name: "移动浮窗"; width: 25; height: 25
            onPressed: if (root.host) root.host.moveOverlay()
            MouseArea {
                anchors.fill: parent
                objectName: "previewMoveHandle"
                enabled: root.previewEditable
                cursorShape: Qt.SizeAllCursor
                property point startPoint
                property point startPosition
                onPressed: (mouse) => {
                    startPoint = mapToItem(root.parent, mouse.x, mouse.y)
                    startPosition = Qt.point(root.previewX, root.previewY)
                }
                onPositionChanged: (mouse) => {
                    if (!pressed) return
                    const point = mapToItem(root.parent, mouse.x, mouse.y)
                    root.previewLeftFraction = Math.max(0, Math.min(root.parent.width - root.width, startPosition.x + point.x - startPoint.x)) / root.parent.width
                    const bottom = Math.max(0, root.parent.height - root.height)
                    const top = Math.min(root.previewMinY, bottom)
                    root.previewVerticalOffset = Math.max(top, Math.min(bottom, startPosition.y + point.y - startPoint.y)) - root.previewAnchorTop
                }
            }
        }
        ActionButton {
            objectName: "captionMenuButton"
            usesGlyph: true; text: "\uE712"; Accessible.name: "浮窗选项"; width: 25; height: 25
            onClicked: menu.popup(mapToItem(root, 0, height))
        }
    }
    WordTip {
        id: tipWindow
        anchorItem: root
        hit: root.host ? root.host.wordTip : root.previewWordTip
        onHoveredChanged: {
            if (hovered) previewTipClose.stop()
            else if (root.previewEditable) previewTipClose.restart()
        }
    }
    MouseArea {
        objectName: "resizeHandle"
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        visible: !root.preview || root.previewEditable
        width: 8
        cursorShape: Qt.SizeHorCursor
        property real startX
        property real startWidth
        onPressed: (mouse) => {
            if (root.host) {
                root.host.resizeOverlay()
            } else if (root.previewEditable) {
                startX = mapToItem(root.parent, mouse.x, mouse.y).x
                startWidth = root.previewWidth
            }
        }
        onPositionChanged: (mouse) => {
            if (!pressed || !root.previewEditable) return
            const point = mapToItem(root.parent, mouse.x, mouse.y)
            root.previewWidthFraction = Math.max(Math.min(260, root.parent.width - root.previewX),
                                         Math.min(root.parent.width - root.previewX, startWidth + point.x - startX)) / root.parent.width
        }
        Rectangle {
            anchors.centerIn: parent
            width: 2
            height: 15
            radius: 1
            color: root.foregroundColor
            opacity: root.hovered ? 0.4 : 0
        }
    }
}
