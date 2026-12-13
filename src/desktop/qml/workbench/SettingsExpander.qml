pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: section
    required property string name
    required property string title
    required property string glyph
    required property string summary
    required property Component content
    property bool first: false
    property color foreground: "transparent"
    property color backgroundColor: "transparent"

    Layout.fillWidth: true
    Layout.minimumWidth: 0
    spacing: 0
    Button {
        id: toggle
        objectName: section.name
        checkable: true
        implicitHeight: contentItem.implicitHeight
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        padding: 0
        Accessible.name: section.title + " " + section.summary
        Accessible.description: checked ? "已展开" : "已折叠"
        background: Rectangle {
            color: toggle.hovered || toggle.down ? WorkbenchTheme.hover : "transparent"
            radius: WorkbenchMetrics.cardRadius
            border.width: toggle.visualFocus ? 1 : 0
            border.color: WorkbenchTheme.accent
        }
        contentItem: SettingsRow {
            title: section.title
            glyph: section.glyph
            first: section.first
            component Dot: Rectangle {
                visible: color.a > 0
                implicitWidth: 17
                implicitHeight: 17
                radius: 4
                border.color: WorkbenchTheme.line
            }
            Dot { color: section.foreground }
            Dot { color: section.backgroundColor }
            Label {
                text: section.summary
                textFormat: Text.PlainText
                elide: Text.ElideRight
                Layout.minimumWidth: 0
                Layout.maximumWidth: Math.max(130, toggle.width - 250)
                color: WorkbenchTheme.muted
                font.pixelSize: 13
            }
            WorkbenchIcon {
                name: toggle.checked ? "chevron-up" : "chevron-down"
                size: 15
                color: WorkbenchTheme.muted
            }
        }
    }
    Loader {
        active: toggle.checked
        visible: active
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        sourceComponent: section.content
    }
}
