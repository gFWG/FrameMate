pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Basic

Basic.ComboBox {
    id: field
    implicitHeight: WorkbenchMetrics.controlHeight
    font.pixelSize: 13
    leftPadding: 9
    rightPadding: 22
    FontMetrics { id: metrics; font: field.font }
    delegate: Basic.ItemDelegate {
        id: option
        required property int index
        readonly property bool selected: index === field.currentIndex
        highlighted: index === field.highlightedIndex
        width: ListView.view ? ListView.view.width : field.width
        height: 34
        leftPadding: 9
        rightPadding: 32
        text: field.textAt(index)
        contentItem: Text {
            text: option.text
            textFormat: Text.PlainText
            font: field.font
            color: option.highlighted ? field.palette.highlightedText : field.palette.text
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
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
            let preferred = Math.max(field.width, 116)
            if (visible) {
                for (let i = 0; i < field.count; ++i)
                    preferred = Math.max(preferred, Math.ceil(metrics.advanceWidth(field.textAt(i))) + 56)
            }
            return Math.min(field.Window.width - 12, preferred)
        }
        height: Math.min(field.Window.height - 12, 8 * 34 + 8, field.count * 34 + 8)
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
        radius: WorkbenchMetrics.controlRadius
    }
}
