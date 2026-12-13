import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

RowLayout {
    id: heading
    required property string title
    property string status
    property bool active: false
    property string description
    property string glyph

    Layout.fillWidth: true
    Layout.minimumWidth: 0
    Layout.minimumHeight: 56
    spacing: WorkbenchMetrics.gap
    ColumnLayout {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 10
            Label {
                color: WorkbenchTheme.ink
                text: heading.title
                font.pixelSize: heading.width < 520 ? 21 : WorkbenchMetrics.titleSize
                font.weight: Font.DemiBold
            }
            Rectangle {
                visible: !!heading.status
                Layout.minimumWidth: 0
                Layout.preferredWidth: stateText.implicitWidth + 31
                implicitHeight: stateText.implicitHeight + 6
                color: heading.active ? WorkbenchTheme.selected : WorkbenchTheme.line
                radius: height / 2
                Rectangle {
                    x: 9
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7; height: 7; radius: 4
                    color: stateText.color
                }
                Label {
                    id: stateText
                    anchors { left: parent.left; leftMargin: 22; right: parent.right; rightMargin: 9; verticalCenter: parent.verticalCenter }
                    text: heading.status
                    color: heading.active ? WorkbenchTheme.accentInk : WorkbenchTheme.muted
                    font.pixelSize: WorkbenchMetrics.hintSize
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                }
            }
            Item { Layout.fillWidth: true }
        }
        RowLayout {
            visible: !!heading.description
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 6
            WorkbenchIcon { visible: !!heading.glyph; name: heading.glyph; size: 15; color: WorkbenchTheme.muted }
            Label {
                text: heading.description
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: WorkbenchTheme.muted
                font.pixelSize: 13
            }
        }
    }
}
