import QtQuick
import QtQuick.Controls.Basic as Basic

Basic.Switch {
    id: toggle
    padding: 0
    spacing: 10
    implicitHeight: WorkbenchMetrics.controlHeight
    implicitWidth: indicator.width + (text ? contentItem.implicitWidth + spacing : 0)
    font.pixelSize: WorkbenchMetrics.textSize
    indicator: Rectangle {
        implicitWidth: 34
        implicitHeight: 19
        x: toggle.width - width
        y: (toggle.height - height) / 2
        radius: 10
        color: toggle.checked ? toggle.palette.accent : toggle.palette.mid
        border.width: toggle.visualFocus || toggle.hovered ? 1 : 0
        border.color: toggle.palette.text
        Rectangle {
            width: 13; height: 13; radius: 7
            x: 3 + 15 * toggle.visualPosition; y: 3
            color: toggle.checked ? toggle.palette.highlightedText : toggle.palette.placeholderText
        }
    }
    contentItem: Text {
        text: toggle.text
        font: toggle.font
        color: toggle.palette.text
        verticalAlignment: Text.AlignVCenter
    }
}
