import QtQuick
import QtQuick.Controls.Basic as Basic

Basic.ComboBox {
    id: field
    implicitHeight: 34
    font.pixelSize: 13
    leftPadding: 9
    rightPadding: 22
    indicator: WorkbenchIcon {
        name: "chevron-down"
        color: field.palette.text
        size: 14
        x: field.width - width - 4
        y: (field.height - height) / 2
    }
    contentItem: Text {
        text: field.displayText
        font: field.font
        color: field.palette.text
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        color: field.palette.base
        border.color: field.hovered || field.activeFocus ? field.palette.accent : field.palette.mid
        radius: 6
    }
}
