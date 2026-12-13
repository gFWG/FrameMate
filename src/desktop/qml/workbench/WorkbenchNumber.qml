pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Basic.SpinBox {
    required property real currentValue
    signal edited(real newValue)
    component Arrow: Rectangle {
        required property bool increment
        required property Basic.SpinBox control
        width: 21
        opacity: control.hovered || control.activeFocus ? 1 : 0
        height: control.height / 2
        x: control.width - width
        y: increment ? 0 : height
        radius: 4
        color: (increment ? control.up.hovered : control.down.hovered) ? WorkbenchTheme.line : "transparent"
        Label {
            anchors.centerIn: parent
            text: parent.increment ? "\uE70E" : "\uE70D"
            font.family: "Segoe MDL2 Assets"
            font.pixelSize: 9
            color: WorkbenchTheme.muted
        }
    }

    id: fieldControl
    required property string label
    property string unit: "pt"
    property int factor: 1
    Layout.fillWidth: false
    Layout.minimumWidth: 74
    Layout.preferredWidth: 92
    implicitWidth: 87
    implicitHeight: WorkbenchMetrics.controlHeight
    editable: true
    from: 8
    to: 72
    value: Math.round(currentValue * factor)
    stepSize: factor === 1 ? 1 : 5
    Accessible.name: label
    leftPadding: 8
    rightPadding: 26
    topPadding: 0
    bottomPadding: 0
    validator: DoubleValidator {
        bottom: fieldControl.from / fieldControl.factor
        top: fieldControl.to / fieldControl.factor
        decimals: fieldControl.factor === 1 ? 0 : 1
        locale: fieldControl.locale.name
        notation: DoubleValidator.StandardNotation
    }
    textFromValue: (v, locale) => Number(v / factor).toLocaleString(locale, "f", v % factor ? 1 : 0)
    valueFromText: (s, locale) => Math.round(Number.fromLocaleString(locale, s) * factor)
    onValueModified: fieldControl.edited(value / factor)
    contentItem: TextInput {
        text: fieldControl.displayText
        font.pixelSize: 13
        color: WorkbenchTheme.ink
        selectionColor: WorkbenchTheme.accent
        selectedTextColor: WorkbenchTheme.selectedText
        verticalAlignment: Text.AlignVCenter
        validator: fieldControl.validator
        inputMethodHints: Qt.ImhFormattedNumbersOnly
        selectByMouse: true
        clip: true
    }
    up.indicator: Arrow { control: fieldControl; increment: true }
    down.indicator: Arrow { control: fieldControl; increment: false }
    background: Rectangle {
        radius: 5
        color: WorkbenchTheme.surface
        border.color: fieldControl.activeFocus ? WorkbenchTheme.accent : WorkbenchTheme.line
        Label {
            anchors { right: parent.right; rightMargin: 9; verticalCenter: parent.verticalCenter }
            visible: !fieldControl.hovered && !fieldControl.activeFocus
            text: fieldControl.unit; color: WorkbenchTheme.muted; font.pixelSize: 12
        }
    }
}
