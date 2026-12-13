import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window
import MyASR.Desktop 1.0

Rectangle {
    id: root
    readonly property var host: overlayHost
    readonly property color foregroundColor: desktop.view.foreground
    readonly property color backgroundColor: desktop.view.background
    readonly property real outlineWidth: desktop.view.outlineWidth || 0
    readonly property bool textShadow: desktop.view.shadow === true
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
    ThemePalette {
        id: chrome
        dark: desktop.view.darkTheme
    }
    ThemePalette {
        id: captionPalette
        dark: root.backgroundColor.hslLightness < 0.5
    }

    MouseArea {
        anchors.fill: parent
        enabled: !!root.host
        acceptedButtons: Qt.LeftButton
        onPressed: if (root.host) root.host.moveOverlay()
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: (eventPoint) => menu.popup(eventPoint.position)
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
        palette.window: chrome.surface
        palette.windowText: chrome.ink
        palette.text: chrome.ink
        palette.light: chrome.hover
        palette.midlight: chrome.selected
        background: Rectangle {
            implicitWidth: 180
            implicitHeight: 40
            radius: 6
            color: menu.palette.window
            border.color: chrome.controlBorder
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
            color: desktop.view.tone === "green" ? captionPalette.success
                 : desktop.view.tone === "amber" ? captionPalette.detail
                 : desktop.view.tone === "red" ? captionPalette.error : captionPalette.muted
            border.color: captionPalette.controlBorder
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
            if (root.host) root.host.invalidateWordHover()
        }
        onXChanged: if (root.host) root.host.invalidateWordHover()
        onYChanged: if (root.host) root.host.invalidateWordHover()
        onWidthChanged: if (root.host) root.host.invalidateWordHover()
        onHeightChanged: if (root.host) root.host.invalidateWordHover()
        onVisibleChanged: if (root.host) root.host.invalidateWordHover()
        onContentYChanged: if (root.host) root.host.invalidateWordHover()
        ScrollBar.vertical: ScrollBar { palette.mid: captionPalette.muted }
        CaptionEffects {
            width: document.width
            text: pane.value
            font: document.font
            foreground: root.foregroundColor
            outlineWidth: root.outlineWidth
            outlineColor: desktop.view.outlineColor
            shadow: root.textShadow
        }
        TextEdit {
            id: document
            objectName: pane.documentName
            width: parent.width
            text: pane.value
            color: root.foregroundColor
            font: pane.secondary ? desktop.view.secondaryFont : desktop.view.font
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            Component.onCompleted: desktop.markLookupWords(textDocument, pane.secondary)
            readOnly: true
            activeFocusOnTab: false
            activeFocusOnPress: false
            selectByMouse: false
            selectByKeyboard: false
            padding: 0
            Accessible.name: pane.secondary ? "最新一句" : "字幕"
            onContentHeightChanged: if (root.host) root.host.invalidateWordHover()
            onFontChanged: if (root.host) root.host.invalidateWordHover()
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
        property string glyph: ""
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        contentItem: Item { }
        background: OverlayButtonVisual {
            theme: chrome
            glyph: control.glyph
            highlighted: control.down || control.hovered
            opacity: control.enabled ? 1 : 0.38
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
        width: 133; height: 25
        spacing: 2
        visible: root.hovered
        ActionButton {
            objectName: "returnLive"
            glyph: "corner-up-left"; Accessible.name: "回到实时"; opacity: desktop.view.live === true ? 1 : 0
            enabled: desktop.view.live === true
            width: 25; height: 25
            onClicked: desktop.command(Commands.Live)
        }
        NavButton { objectName: "previous"; glyph: "chevron-left"; Accessible.name: "上一句"; enabled: desktop.view.previous; commandId: Commands.Previous }
        NavButton { objectName: "next"; glyph: "chevron-right"; Accessible.name: "下一句"; enabled: desktop.view.next; commandId: Commands.Next }
        ActionButton {
            glyph: "move"; Accessible.name: "移动浮窗"; width: 25; height: 25
            onPressed: if (root.host) root.host.moveOverlay()
        }
        ActionButton {
            objectName: "captionMenuButton"
            glyph: "menu"; Accessible.name: "浮窗选项"; width: 25; height: 25
            onClicked: menu.popup(mapToItem(root, 0, height))
        }
    }
    WordTip {
        id: tipWindow
        anchorItem: root
        theme: chrome
        hit: root.host ? root.host.wordTip : ({})
    }
    MouseArea {
        objectName: "resizeHandle"
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        width: 8
        cursorShape: Qt.SizeHorCursor
        onPressed: if (root.host) root.host.resizeOverlay()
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
