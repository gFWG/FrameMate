import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic

Basic.Label {
    id: label
    property bool highlighted: false

    textFormat: Text.PlainText
    elide: Text.ElideRight
    color: WorkbenchTheme.muted
    font.pixelSize: WorkbenchMetrics.controlTextSize
    HoverHandler { id: hover }
    ToolTip.visible: label.truncated && (hover.hovered || label.highlighted)
    ToolTip.delay: 600
    ToolTip.text: label.text
}
