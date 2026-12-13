import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Basic.Button {
    id: button
    property string glyph
    property color ink: flat ? WorkbenchTheme.accentInk : palette.text
    property int iconSize: 16
    property bool compact: false
    property bool pageAction: false
    property bool large: highlighted || pageAction
    readonly property color contentColor: !enabled ? palette.text : highlighted ? palette.highlightedText : ink
    implicitWidth: Math.max(pageAction ? WorkbenchMetrics.pageActionWidth : large ? WorkbenchMetrics.actionMinimumWidth : 0,
                           contentItem.implicitWidth + leftPadding + rightPadding)
    implicitHeight: large ? WorkbenchMetrics.actionHeight : WorkbenchMetrics.controlHeight
    horizontalPadding: compact ? 6 : pageAction ? 12 : large ? 21 : flat ? 8 : 12
    verticalPadding: 0
    font.pixelSize: WorkbenchMetrics.controlTextSize
    font.weight: highlighted ? Font.DemiBold : Font.Normal
    background: Rectangle {
        radius: WorkbenchMetrics.controlRadius
        color: !button.enabled ? (button.flat ? "transparent" : button.palette.alternateBase)
                : button.highlighted ? (button.down ? Qt.darker(button.palette.accent, 1.14)
                : button.hovered ? Qt.lighter(button.palette.accent, 1.09) : button.palette.accent)
                : button.hovered || button.down ? button.palette.alternateBase
                : button.flat ? "transparent" : button.palette.base
        border.width: button.visualFocus || !(button.flat || button.highlighted) ? 1 : 0
        border.color: button.visualFocus ? button.contentColor : button.palette.mid
    }
    contentItem: Item {
        implicitWidth: caption.implicitWidth
        implicitHeight: caption.implicitHeight
        RowLayout {
            id: caption
            anchors.centerIn: parent
            spacing: 7
            WorkbenchIcon { visible: !!button.glyph; name: button.glyph; size: button.iconSize; color: button.contentColor }
            Text { text: button.text; color: button.contentColor; font: button.font }
        }
    }
}
