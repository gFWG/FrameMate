import QtQuick
import QtQuick.Layouts

Rectangle {
    default property alias rows: body.data
    Layout.fillWidth: true
    Layout.minimumWidth: 0
    implicitHeight: body.implicitHeight + 2
    radius: WorkbenchMetrics.cardRadius
    color: WorkbenchTheme.surface
    border.color: WorkbenchTheme.line
    ColumnLayout {
        id: body
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 1 }
        spacing: 0
    }
}
