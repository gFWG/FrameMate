import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window

Item {
    id: surface
    readonly property bool preview: false

    OverlayButtonVisual {
        objectName: "ocrMenuButton"
        visible: ocrHost.showButton
        x: ocrHost.buttonRect.x
        y: ocrHost.buttonRect.y
        width: ocrHost.buttonRect.width
        height: ocrHost.buttonRect.height
        glyph: "menu"
        highlighted: ocrHost.hoveredButton === ocrHost.buttonRect
        Accessible.name: "浮窗选项"
        Accessible.role: Accessible.Button
    }

    OverlayButtonVisual {
        objectName: "ocrRefreshButton"
        visible: ocrHost.showButton
        x: ocrHost.refreshRect.x
        y: ocrHost.refreshRect.y
        width: ocrHost.refreshRect.width
        height: ocrHost.refreshRect.height
        glyph: "refresh-cw"
        highlighted: ocrHost.hoveredButton === ocrHost.refreshRect
        Accessible.name: "刷新识别"
        Accessible.role: Accessible.Button
    }

    WordTip {
        anchorItem: surface
        hit: ocrHost.wordTip
    }

    Window {
        id: menu
        objectName: "ocrMenu"
        transientParent: surface.Window.window
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus | Qt.WindowStaysOnTopHint
        width: 166
        height: items.implicitHeight + 10
        color: desktop.view.darkTheme ? "#202b25" : "#f8faf8"
        Column {
            id: items
            x: 5
            y: 5
            width: parent.width - 10
            Repeater {
                model: ["重新框选", "暂停识别", "打开工作台", "退出"]
                delegate: ItemDelegate {
                    required property string modelData
                    required property int index
                    width: items.width
                    height: 36
                    text: modelData
                    hoverEnabled: true
                    contentItem: Text {
                        text: parent.text
                        color: desktop.view.darkTheme ? "#f2f7f2" : "#263a2e"
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: 5
                        color: parent.hovered ? (desktop.view.darkTheme ? "#35463b" : "#deebe5") : "transparent"
                    }
                    onClicked: {
                        menu.hide()
                        ocrHost.menuAction(index)
                    }
                }
            }
        }
    }
}
