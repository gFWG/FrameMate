import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import MyASR.Workbench

Item {
    id: swatch
    Layout.preferredWidth: WorkbenchMetrics.fieldWidth
    Layout.minimumWidth: 135
    implicitHeight: WorkbenchMetrics.controlHeight
    required property WorkbenchViewModel vm
    required property string key
    required property string hex
    required property string title
    property bool allowAutomatic: false
    readonly property string colorLabel: allowAutomatic && hex.length === 0 ? "自动" : hex.toUpperCase()
    signal edited(string value)
    property string beforePicker
    property bool previewing: false
    function colorHex(color) {
        const component = value => Math.round(value * 255).toString(16).padStart(2, "0")
        return ("#" + component(color.r) + component(color.g) + component(color.b)).toUpperCase()
    }
    Basic.Button {
        id: colorButton
        objectName: swatch.key
        Accessible.name: swatch.title + " " + swatch.colorLabel
        anchors.fill: parent
        horizontalPadding: WorkbenchMetrics.fieldPadding
        background: WorkbenchFieldFrame { emphasized: colorButton.hovered || colorButton.visualFocus }
        contentItem: RowLayout {
            spacing: 8
            Rectangle {
                implicitWidth: 26
                implicitHeight: 20
                radius: 4
                visible: swatch.hex.length > 0
                color: visible ? swatch.hex : "transparent"
                border.color: "#66888888"
            }
            Label { Layout.fillWidth: true; text: swatch.colorLabel; color: WorkbenchTheme.ink; font.pixelSize: WorkbenchMetrics.controlTextSize }
            WorkbenchIcon { name: "chevron-down"; size: 14; color: WorkbenchTheme.muted }
        }
        onClicked: {
            swatch.beforePicker = swatch.hex
            picker.selectedColor = swatch.hex.length > 0 ? swatch.hex : "#161226"
            swatch.previewing = true
            picker.open()
        }
    }
    Basic.Dialog {
        id: picker
        objectName: swatch.key + "Dialog"
        title: swatch.title
        palette: colorButton.palette
        header: null
        parent: swatch.Window.window ? swatch.Window.window.contentItem : null
        anchors.centerIn: parent
        width: parent ? Math.min(390, parent.width - 24) : 390
        modal: true
        focus: true
        padding: 18
        property color selectedColor: "#ffffff"
        property real hue: 0
        property real saturation: 0
        property real brightness: 1
        background: Rectangle {
            color: WorkbenchTheme.surface
            border.color: WorkbenchTheme.line
            radius: 8
        }
        footer: Basic.DialogButtonBox {
            alignment: Qt.AlignRight
            background: Item {}
            spacing: 9
            padding: 16
            topPadding: 0
            WorkbenchButton {
                visible: swatch.allowAutomatic
                objectName: swatch.key + "Automatic"
                text: "自动颜色"
                large: true
                Basic.DialogButtonBox.buttonRole: Basic.DialogButtonBox.ResetRole
                onClicked: {
                    swatch.previewing = false
                    swatch.edited("")
                    picker.close()
                }
            }
            WorkbenchButton { objectName: swatch.key + "Cancel"; text: "取消"; large: true; Basic.DialogButtonBox.buttonRole: Basic.DialogButtonBox.RejectRole }
            WorkbenchButton { objectName: swatch.key + "Accept"; text: "确定"; enabled: hexInput.acceptableInput; highlighted: true; Basic.DialogButtonBox.buttonRole: Basic.DialogButtonBox.AcceptRole }
        }
        onOpened: setColor(selectedColor)
        onSelectedColorChanged: if (swatch.previewing)
            swatch.edited(swatch.colorHex(selectedColor))
        onAccepted: {
            swatch.previewing = false
            swatch.edited(swatch.colorHex(selectedColor))
        }
        onRejected: {
            swatch.previewing = false
            swatch.edited(swatch.beforePicker)
        }
        function updateColor() {
            selectedColor = Qt.hsva(hue, saturation, brightness, 1)
            hexInput.text = swatch.colorHex(selectedColor)
        }
        function setColor(color, editingHex = false) {
            selectedColor = color
            hue = selectedColor.hsvHue < 0 ? 0 : selectedColor.hsvHue
            saturation = selectedColor.hsvSaturation
            brightness = selectedColor.hsvValue
            if (!editingHex) hexInput.text = swatch.colorHex(selectedColor)
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label { text: swatch.title; color: WorkbenchTheme.ink; font.weight: Font.DemiBold; font.pixelSize: 16 }
            Rectangle {
                id: colorField
                objectName: swatch.key + "ColorField"
                Layout.fillWidth: true
                Layout.preferredHeight: picker.parent ? Math.min(175, Math.max(92, picker.parent.height - 249)) : 175
                color: Qt.hsva(picker.hue, 1, 1, 1)
                focus: true
                Accessible.role: Accessible.Slider
                Accessible.name: "饱和度和亮度"
                Rectangle {
                    anchors.fill: parent
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: "white" }
                        GradientStop { position: 1; color: "transparent" }
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    gradient: Gradient {
                        GradientStop { position: 0; color: "transparent" }
                        GradientStop { position: 1; color: "black" }
                    }
                }
                Rectangle {
                    x: picker.saturation * parent.width - width / 2
                    y: (1 - picker.brightness) * parent.height - height / 2
                    width: 14; height: 14; radius: 7
                    color: "transparent"; border.color: "white"; border.width: 2
                    Rectangle { anchors.fill: parent; anchors.margins: -1; radius: 8; color: "transparent"; border.color: "#80000000" }
                }
                function choose(x, y) {
                    picker.saturation = Math.max(0, Math.min(1, x / width))
                    picker.brightness = 1 - Math.max(0, Math.min(1, y / height))
                    picker.updateColor()
                }
                Keys.onPressed: event => {
                    if (event.key === Qt.Key_Left) picker.saturation = Math.max(0, picker.saturation - .01)
                    else if (event.key === Qt.Key_Right) picker.saturation = Math.min(1, picker.saturation + .01)
                    else if (event.key === Qt.Key_Up) picker.brightness = Math.min(1, picker.brightness + .01)
                    else if (event.key === Qt.Key_Down) picker.brightness = Math.max(0, picker.brightness - .01)
                    else return
                    picker.updateColor()
                    event.accepted = true
                }
                MouseArea {
                    anchors.fill: parent
                    onPressed: mouse => { colorField.forceActiveFocus(); colorField.choose(mouse.x, mouse.y) }
                    onPositionChanged: mouse => { if (pressed) colorField.choose(mouse.x, mouse.y) }
                }
            }
            Basic.Slider {
                id: hueSlider
                objectName: swatch.key + "Hue"
                Layout.fillWidth: true
                implicitHeight: WorkbenchMetrics.controlHeight
                value: picker.hue
                Accessible.name: "色相"
                handle: Rectangle {
                    implicitWidth: WorkbenchMetrics.sliderThumbSize
                    implicitHeight: implicitWidth
                    radius: width / 2
                    x: hueSlider.leftPadding + hueSlider.visualPosition * (hueSlider.availableWidth - width)
                    y: (hueSlider.height - height) / 2
                    color: Qt.hsva(picker.hue, 1, 1, 1)
                    border.width: 2; border.color: "white"
                    Rectangle { anchors.fill: parent; anchors.margins: -1; radius: 10; color: "transparent"; border.color: "#80000000" }
                }
                onMoved: { picker.hue = value; picker.updateColor() }
                background: Rectangle {
                    x: hueSlider.leftPadding; y: hueSlider.topPadding + (hueSlider.availableHeight - height) / 2
                    width: hueSlider.availableWidth; height: 12; radius: 6
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: "red" }
                        GradientStop { position: 0.1667; color: "yellow" }
                        GradientStop { position: 0.3333; color: "lime" }
                        GradientStop { position: 0.5; color: "cyan" }
                        GradientStop { position: 0.6667; color: "blue" }
                        GradientStop { position: 0.8333; color: "magenta" }
                        GradientStop { position: 1; color: "red" }
                    }
                }
            }
            RowLayout {
                spacing: WorkbenchMetrics.gap
                Rectangle {
                    implicitWidth: WorkbenchMetrics.controlHeight
                    implicitHeight: implicitWidth
                    radius: WorkbenchMetrics.controlRadius
                    color: picker.selectedColor; border.color: WorkbenchTheme.line
                }
                Label { text: "HEX"; color: WorkbenchTheme.muted }
                WorkbenchTextField {
                    id: hexInput
                    objectName: swatch.key + "HexInput"
                    Layout.fillWidth: true
                    Accessible.name: "HEX 色值"
                    maximumLength: 7
                    validator: RegularExpressionValidator { regularExpression: /#?[0-9a-fA-F]{6}/ }
                    onTextEdited: {
                        if (!acceptableInput) return
                        picker.setColor(text.startsWith("#") ? text : "#" + text, true)
                    }
                    onEditingFinished: text = swatch.colorHex(picker.selectedColor)
                }
                WorkbenchFieldFrame {
                    id: screenPicker
                    objectName: swatch.key + "ScreenPicker"
                    Layout.preferredWidth: WorkbenchMetrics.controlHeight
                    Layout.preferredHeight: WorkbenchMetrics.controlHeight
                    emphasized: pickerMouse.containsMouse || activeFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: "屏幕取色，按住拖动"
                    property color original: "white"
                    property bool selecting: false
                    property bool moved: false
                    function sample() {
                        const color = swatch.vm.screenColorAtCursor()
                        if (color) picker.setColor(color)
                    }
                    function cancel() {
                        if (!selecting) return
                        selecting = false
                        picker.setColor(original)
                    }
                    Keys.onEscapePressed: event => {
                        if (selecting) { cancel(); event.accepted = true }
                        else event.accepted = false
                    }
                    Timer {
                        interval: 33
                        repeat: true
                        running: screenPicker.selecting && screenPicker.moved
                        onTriggered: screenPicker.sample()
                    }
                    WorkbenchIcon { anchors.centerIn: parent; name: "pipette"; size: 17; color: WorkbenchTheme.ink }
                    MouseArea {
                        id: pickerMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.CrossCursor
                        onPressed: {
                            screenPicker.forceActiveFocus()
                            screenPicker.original = picker.selectedColor
                            screenPicker.selecting = true
                            screenPicker.moved = false
                        }
                        onPositionChanged: {
                            if (screenPicker.selecting && pressed) {
                                screenPicker.moved = true
                            }
                        }
                        onReleased: {
                            if (screenPicker.selecting && screenPicker.moved) screenPicker.sample()
                            screenPicker.selecting = false
                        }
                        onCanceled: screenPicker.cancel()
                    }
                    ToolTip.visible: pickerMouse.containsMouse && !screenPicker.selecting
                    ToolTip.text: "拖动取色，松开选取，按 Esc 取消"
                    ToolTip.delay: 500
                }
            }
        }
    }
}
