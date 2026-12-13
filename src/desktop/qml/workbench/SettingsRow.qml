import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: row
    required property string title
    property string glyph
    property string description
    property bool first: false
    property bool nested: false
    property bool stack: false
    default property alias controls: actions.data

    Layout.fillWidth: true
    Layout.minimumWidth: 0
    implicitHeight: Math.max(nested ? 48 : WorkbenchMetrics.rowHeight, body.implicitHeight + 16)
    Rectangle {
        anchors.fill: parent
        visible: row.nested
        color: WorkbenchTheme.panel
    }
    Rectangle {
        visible: !row.first
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 1
        color: WorkbenchTheme.line
    }
    GridLayout {
        id: body
        anchors {
            verticalCenter: parent.verticalCenter
            left: parent.left; right: parent.right
            leftMargin: row.nested && row.width >= 460 ? 46 : WorkbenchMetrics.inset
            rightMargin: WorkbenchMetrics.inset
        }
        columns: row.stack ? 1 : 2
        columnSpacing: 12
        rowSpacing: WorkbenchMetrics.gap
        RowLayout {
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            spacing: 12
            WorkbenchIcon {
                visible: !!row.glyph
                name: row.glyph
                color: WorkbenchTheme.muted
                size: 18
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 2
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: row.title
                    textFormat: Text.PlainText
                    color: WorkbenchTheme.ink
                    wrapMode: Text.Wrap
                    font.pixelSize: WorkbenchMetrics.textSize
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    visible: text.length > 0
                    text: row.description
                    color: WorkbenchTheme.muted
                    font.pixelSize: WorkbenchMetrics.hintSize
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }
            }
        }
        RowLayout {
            id: actions
            spacing: WorkbenchMetrics.gap
            Layout.fillWidth: false
            Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
            Layout.maximumWidth: Math.min(implicitWidth, row.stack ? body.width :
                Math.max(150, body.width - (row.glyph ? 140 : 110)))
            Layout.minimumWidth: 0
        }
    }
}
