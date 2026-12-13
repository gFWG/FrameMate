pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Basic.ComboBox {
    id: field
    implicitWidth: WorkbenchMetrics.fieldWidth
    implicitHeight: WorkbenchMetrics.controlHeight
    Layout.minimumWidth: WorkbenchMetrics.fieldMinimumWidth
    font.pixelSize: WorkbenchMetrics.controlTextSize
    leftPadding: WorkbenchMetrics.fieldPadding
    rightPadding: WorkbenchMetrics.fieldPadding + 17
    topPadding: 0
    bottomPadding: 0
    hoverEnabled: true
    FontMetrics { id: metrics; font: field.font }
    delegate: Basic.ItemDelegate {
        id: option
        required property int index
        readonly property bool selected: index === field.currentIndex
        highlighted: index === field.highlightedIndex
        width: ListView.view ? ListView.view.width : field.width
        implicitHeight: WorkbenchMetrics.menuRowHeight
        leftPadding: WorkbenchMetrics.fieldPadding
        rightPadding: 32
        text: field.textAt(index)
        contentItem: WorkbenchSummary {
            text: option.text
            highlighted: field.popup.visible && option.highlighted
            font: field.font
            color: option.highlighted ? field.palette.highlightedText : field.palette.text
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 4
            color: option.highlighted ? field.palette.highlight
                  : option.selected ? field.palette.alternateBase : field.palette.base
            WorkbenchIcon {
                visible: option.selected
                anchors { right: parent.right; rightMargin: 11; verticalCenter: parent.verticalCenter }
                size: 15
                name: "check"
                color: option.highlighted ? field.palette.highlightedText : WorkbenchTheme.accentInk
            }
        }
    }
    popup: Basic.Popup {
        y: field.height + 3
        margins: 6
        padding: 4
        palette: field.palette
        width: {
            const limit = Math.max(0, Math.min(field.Window.width - 2 * margins, WorkbenchMetrics.menuMaximumWidth))
            let preferred = Math.max(field.width, WorkbenchMetrics.fieldMinimumWidth)
            if (visible) {
                for (let i = 0; i < field.count && preferred < limit; ++i)
                    preferred = Math.max(preferred, Math.ceil(metrics.advanceWidth(field.textAt(i))) + 56)
            }
            return Math.min(limit, preferred)
        }
        height: Math.min(field.Window.height - 2 * margins,
                         Math.min(8, field.count) * WorkbenchMetrics.menuRowHeight + 2 * padding)
        contentItem: ListView {
            clip: true
            model: field.delegateModel
            currentIndex: field.highlightedIndex
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            Basic.ScrollBar.vertical: Basic.ScrollBar {
                visible: size < 1
                width: 7
                padding: 1
                contentItem: Rectangle { radius: 3; color: field.palette.placeholderText }
                background: null
            }
        }
        background: Rectangle {
            radius: 7
            color: field.palette.base
            border.color: field.palette.mid
        }
    }
    indicator: WorkbenchIcon {
        name: "chevron-down"
        color: field.palette.text
        size: 14
        x: field.width - width - WorkbenchMetrics.fieldPadding
        y: (field.height - height) / 2
    }
    contentItem: Text {
        id: currentTextLabel
        text: field.displayText
        textFormat: Text.PlainText
        font: field.font
        color: field.palette.text
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    ToolTip.visible: (hovered || visualFocus) && !down && !popup.visible && currentTextLabel.truncated
    ToolTip.delay: 600
    ToolTip.text: displayText
    background: WorkbenchFieldFrame { emphasized: field.hovered || field.activeFocus }
}
