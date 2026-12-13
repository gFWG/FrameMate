import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

RowLayout {
    required property string title
    id: heading
    Layout.fillWidth: true
    Layout.topMargin: WorkbenchMetrics.sectionGap
    Layout.bottomMargin: WorkbenchMetrics.gap
    Layout.minimumHeight: 24
    Label {
        Layout.fillWidth: true
        text: heading.title
        color: WorkbenchTheme.ink
        font.pixelSize: WorkbenchMetrics.headingSize
        font.weight: Font.DemiBold
    }
}
