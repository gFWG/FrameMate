import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Basic.SpinBox {
    required property var form
    property string prefix: ""
    component Arrow: Rectangle {
        required property bool increment
        required property var control
        width: 21
        opacity: control.hovered || control.activeFocus ? 1 : 0
        height: control.height / 2
        x: control.width - width
        y: increment ? 0 : height
        radius: 4
        color: (increment ? control.up.hovered : control.down.hovered) ? control.form.line : "transparent"
        Label {
            anchors.centerIn: parent
            text: parent.increment ? "\uE70E" : "\uE70D"
            font.family: "Segoe MDL2 Assets"
            font.pixelSize: 9
            color: control.form.muted
        }
    }

    id: control
    required property string field
    required property string label
    property string unit: "pt"
    property int factor: 1
    objectName: prefix + field
    Layout.fillWidth: true
    Layout.minimumWidth: 74
    Layout.preferredWidth: 92
    implicitWidth: 87
    implicitHeight: 34
    editable: true
    from: 8
    to: 72
    value: Math.round((control.form.value(objectName) ?? 0) * factor)
    stepSize: factor === 1 ? 1 : 5
    Accessible.name: label
    leftPadding: 8
    rightPadding: 26
    topPadding: 0
    bottomPadding: 0
    validator: DoubleValidator {
        bottom: control.from / control.factor
        top: control.to / control.factor
        decimals: control.factor === 1 ? 0 : 1
        locale: control.locale.name
        notation: DoubleValidator.StandardNotation
    }
    textFromValue: (v, locale) => Number(v / factor).toLocaleString(locale, "f", v % factor ? 1 : 0)
    valueFromText: (s, locale) => Math.round(Number.fromLocaleString(locale, s) * factor)
    onValueModified: control.form.edit(objectName, value / factor)
    contentItem: TextInput {
        text: control.displayText
        font.pixelSize: 13
        color: control.form.ink
        selectionColor: control.form.accent
        selectedTextColor: control.form.palette.highlightedText
        verticalAlignment: Text.AlignVCenter
        validator: control.validator
        inputMethodHints: Qt.ImhFormattedNumbersOnly
        selectByMouse: true
        clip: true
    }
    up.indicator: Arrow { control: parent; increment: true }
    down.indicator: Arrow { control: parent; increment: false }
    background: Rectangle {
        radius: 5
        color: control.form.surface
        border.color: control.activeFocus ? control.form.accent : control.form.line
        Label {
            anchors { right: parent.right; rightMargin: 9; verticalCenter: parent.verticalCenter }
            visible: !control.hovered && !control.activeFocus
            text: control.unit; color: control.form.muted; font.pixelSize: 12
        }
    }
}
