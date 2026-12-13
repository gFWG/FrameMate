import QtQuick

Rectangle {
    property bool emphasized: false

    radius: WorkbenchMetrics.controlRadius
    color: enabled ? WorkbenchTheme.surface : WorkbenchTheme.panel
    border.color: emphasized && enabled ? WorkbenchTheme.accent : WorkbenchTheme.line
}
