import QtQuick
import QtQuick.Controls.Basic as Basic

Basic.TextField {
    id: field

    implicitHeight: WorkbenchMetrics.controlHeight
    leftPadding: WorkbenchMetrics.fieldPadding
    rightPadding: WorkbenchMetrics.fieldPadding
    topPadding: 0
    bottomPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    font.pixelSize: WorkbenchMetrics.controlTextSize
    color: enabled ? WorkbenchTheme.ink : WorkbenchTheme.disabledInk
    placeholderTextColor: WorkbenchTheme.muted
    selectionColor: WorkbenchTheme.accent
    selectedTextColor: WorkbenchTheme.selectedText
    hoverEnabled: true
    selectByMouse: true
    background: WorkbenchFieldFrame { emphasized: field.hovered || field.activeFocus }
}
