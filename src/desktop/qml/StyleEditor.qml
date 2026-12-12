import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Rectangle {
    id: editor
    required property var form
    required property bool voice
    readonly property string prefix: voice ? "display." : "ocr."
    readonly property string language: voice ? (form.value("recognition.language") || "ja") : "ja"
    readonly property var families: form.value(prefix + "fontFamilies") || ["Yu Gothic UI"]
    readonly property var installed: settingsStore.availableFonts(language)
    readonly property var choices: installed.includes(families[0]) ? installed : [families[0]].concat(installed)
    readonly property bool narrow: width < 565
    readonly property color ink: form.ink
    readonly property color backgroundColor: form.value("display.background") || "#192a26"
    readonly property var sample: ({
        font: sampleFont("fontSizePt", 20),
        secondaryFont: sampleFont("secondaryFontSizePt", 14),
        foreground: form.value(prefix + "foreground") || "#f7faf6",
        background: Qt.rgba(backgroundColor.r, backgroundColor.g, backgroundColor.b,
                            form.value("display.backgroundOpacity") ?? 0.92),
        outlineWidth: form.value(prefix + "outlineWidth") || 0,
        shadow: form.value(prefix + "shadow") ?? true
    })
    function sampleFont(field, fallback) {
        return settingsStore.previewFont(families, form.value(prefix + field) || fallback,
                                         form.value(prefix + "fontWeight") || 600,
                                         form.value(prefix + "letterSpacing") || 0)
    }
    function restore() {
        const defaults = { fontFamilies: ["Yu Gothic UI"], fontSizePt: 20, fontWeight: 600,
                           letterSpacing: 0, foreground: "#F7FAF6", outlineWidth: 0, shadow: true }
        if (voice) Object.assign(defaults, { secondaryFontSizePt: 14, background: "#192A26", backgroundOpacity: 0.92 })
        for (const key of Object.keys(defaults)) form.edit(prefix + key, defaults[key])
    }

    Layout.fillWidth: true
    Layout.minimumWidth: 0
    implicitHeight: content.implicitHeight + 26
    radius: 8
    border.color: form.line
    color: form.surface
    enabled: settingsStore.ready && !settingsStore.saving

    component Title: RowLayout {
        required property string glyph
        required property string label
        spacing: 7
        WorkbenchIcon { name: parent.glyph; color: editor.form.accent }
        Label { text: parent.label; font.pixelSize: 14; color: editor.ink; font.weight: Font.DemiBold }
    }
    component Field: ColumnLayout {
        required property string title
        spacing: 6
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Label { text: parent.title; color: editor.form.muted; font.pixelSize: 12 }
    }
    component Quantity: WorkbenchNumber {
        form: editor.form
        prefix: editor.prefix
    }
    component Swatch: Field {
        id: swatch
        required property string field
        readonly property string key: editor.prefix + field
        readonly property string hex: editor.form.value(key) || "#FFFFFF"
        property string beforePicker: ""
        property bool previewing: false
        function colorHex(color) {
            const component = value => Math.round(value * 255).toString(16).padStart(2, "0")
            return ("#" + component(color.r) + component(color.g) + component(color.b)).toUpperCase()
        }
        Button {
            objectName: swatch.key
            Accessible.name: swatch.title + " " + swatch.hex
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            implicitHeight: 34
            leftPadding: 9
            rightPadding: 9
            background: Rectangle {
                radius: 5; color: editor.form.surface
                border.color: parent.hovered || parent.visualFocus ? editor.form.accent : editor.form.line
            }
            contentItem: RowLayout {
                spacing: 8
                Rectangle { implicitWidth: 26; implicitHeight: 20; radius: 4; color: swatch.hex; border.color: "#66888888" }
                Label { Layout.fillWidth: true; text: swatch.hex.toUpperCase(); color: editor.ink; font.pixelSize: 13 }
                WorkbenchIcon { name: "chevron-down"; size: 14; color: editor.form.muted }
            }
            onClicked: {
                swatch.beforePicker = swatch.hex
                picker.selectedColor = swatch.hex
                swatch.previewing = true
                picker.open()
            }
        }
        Basic.Dialog {
            id: picker
            objectName: swatch.key + "Dialog"
            title: swatch.title
            palette: editor.form.palette
            header: null
            parent: editor.Window.window ? editor.Window.window.contentItem : null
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
                color: editor.form.surface
                border.color: editor.form.line
                radius: 8
            }
            footer: Basic.DialogButtonBox {
                alignment: Qt.AlignRight
                background: Item {}
                spacing: 9
                padding: 16
                topPadding: 0
                WorkbenchButton { objectName: swatch.key + "Cancel"; text: "取消"; Basic.DialogButtonBox.buttonRole: Basic.DialogButtonBox.RejectRole }
                WorkbenchButton { objectName: swatch.key + "Accept"; text: "确定"; enabled: hexInput.acceptableInput; highlighted: true; Basic.DialogButtonBox.buttonRole: Basic.DialogButtonBox.AcceptRole }
            }
            onOpened: setColor(selectedColor)
            onSelectedColorChanged: if (swatch.previewing)
                editor.form.edit(swatch.key, swatch.colorHex(selectedColor))
            onAccepted: {
                swatch.previewing = false
                editor.form.edit(swatch.key, swatch.colorHex(selectedColor))
            }
            onRejected: {
                swatch.previewing = false
                editor.form.edit(swatch.key, swatch.beforePicker)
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
                Label { text: swatch.title; color: editor.ink; font.weight: Font.DemiBold; font.pixelSize: 16 }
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
                    value: picker.hue
                    Accessible.name: "色相"
                    handle: Rectangle {
                        implicitWidth: 18; implicitHeight: 18; radius: 9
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
                    spacing: 10
                    Rectangle {
                        width: 32; height: 32; radius: 4
                        color: picker.selectedColor; border.color: editor.form.line
                    }
                    Label { text: "HEX"; color: editor.form.muted }
                    Basic.TextField {
                        id: hexInput
                        objectName: swatch.key + "HexInput"
                        Layout.fillWidth: true
                        color: editor.ink
                        selectionColor: editor.form.accent
                        selectedTextColor: editor.form.palette.highlightedText
                        selectByMouse: true
                        maximumLength: 7
                        background: Rectangle {
                            radius: 5
                            color: editor.form.surface
                            border.color: hexInput.activeFocus ? editor.form.accent : editor.form.line
                        }
                        validator: RegularExpressionValidator { regularExpression: /#?[0-9a-fA-F]{6}/ }
                        onTextEdited: {
                            if (!acceptableInput) return
                            picker.setColor(text.startsWith("#") ? text : "#" + text, true)
                        }
                        onEditingFinished: text = swatch.colorHex(picker.selectedColor)
                    }
                    Rectangle {
                        id: screenPicker
                        objectName: swatch.key + "ScreenPicker"
                        Layout.preferredWidth: 34
                        Layout.preferredHeight: 34
                        radius: 5
                        color: editor.form.surface
                        border.color: pickerMouse.containsMouse || activeFocus ? editor.form.accent : editor.form.line
                        Accessible.role: Accessible.Button
                        Accessible.name: "从屏幕取色，按住并拖动，松开选取，Esc 取消"
                        property color original: "white"
                        property bool selecting: false
                        property bool moved: false
                        function sample() {
                            const color = desktop.screenColorAtCursor()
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
                        WorkbenchIcon { anchors.centerIn: parent; name: "pipette"; size: 17; color: editor.ink }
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
                        ToolTip.text: "按住并拖动到屏幕取色，松开选取，Esc 取消"
                        ToolTip.delay: 500
                    }
                }
            }
        }
    }

    ColumnLayout {
        id: content
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 17; topMargin: 10 }
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Label { text: "文字样式"; font.pixelSize: 15; font.weight: Font.DemiBold; color: editor.ink; Layout.fillWidth: true }
            WorkbenchButton { glyph: "rotate-ccw"; iconSize: 14; ink: editor.form.muted; objectName: "resetStyle"; flat: true; text: "恢复默认"; font.pixelSize: 12; onClicked: editor.restore() }
        }
        Title { glyph: "type"; label: "排版" }
        GridLayout {
            Layout.fillWidth: true
            columns: editor.narrow ? 6 : editor.voice ? 5 : 4
            columnSpacing: editor.narrow ? 8 : 12
            rowSpacing: 10
            Field {
                title: "字体"
                Layout.columnSpan: editor.narrow ? 4 : 1
                Layout.preferredWidth: 174
                WorkbenchCombo {
                    objectName: "fontFamily"
                    Accessible.name: "字体"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    model: editor.choices
                    currentIndex: model.indexOf(editor.families[0])
                    displayText: currentText + (currentText === "Yu Gothic UI" && !editor.narrow ? " · 默认" : "")
                    onActivated: editor.form.edit(editor.prefix + "fontFamilies", [currentText])
                }
            }
            Field {
                title: "字重"
                Layout.columnSpan: editor.narrow ? 2 : 1
                Layout.preferredWidth: 94
                WorkbenchCombo {
                    objectName: "fontWeight"
                    Accessible.name: "字重"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    model: ["常规", "中等", "半粗", "粗体"]
                    currentIndex: (editor.form.value(editor.prefix + "fontWeight") || 600) / 100 - 4
                    onActivated: editor.form.edit(editor.prefix + "fontWeight", 400 + currentIndex * 100)
                }
            }
            Field {
                title: editor.voice ? "主字幕字号" : "字号"
                Layout.columnSpan: editor.narrow ? (editor.voice ? 2 : 3) : 1
                Quantity { field: "fontSizePt"; label: parent.title }
            }
            Field {
                visible: editor.voice
                title: "次字幕字号"
                Layout.columnSpan: editor.narrow ? 2 : 1
                Quantity { field: "secondaryFontSizePt"; label: parent.title }
            }
            Field {
                title: "字间距"
                Layout.columnSpan: editor.narrow ? (editor.voice ? 2 : 3) : 1
                Quantity { field: "letterSpacing"; label: parent.title; factor: 10; from: -10; to: 50; unit: "px" }
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: editor.form.line; Layout.topMargin: 5; Layout.bottomMargin: 4 }
        GridLayout {
            Layout.fillWidth: true
            columns: editor.narrow ? 1 : 3
            columnSpacing: 19
            rowSpacing: 12
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: editor.voice ? 360 : 216
                Layout.alignment: Qt.AlignTop
                spacing: 12
                Title { glyph: "palette"; label: "配色" }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Swatch { field: "foreground"; title: "文字颜色" }
                    Swatch { field: "background"; title: "背景颜色"; visible: editor.voice }
                }
                RowLayout {
                    visible: editor.voice
                    spacing: 10
                    Label { text: "背景不透明度"; color: editor.ink; font.pixelSize: 13 }
                    Basic.Slider {
                        id: opacitySlider
                        implicitHeight: 30
                        horizontalPadding: 0
                        background: Rectangle {
                            y: (opacitySlider.height - height) / 2
                            width: opacitySlider.width; height: 7; radius: 4
                            color: editor.form.line
                            Rectangle { height: parent.height; width: parent.width * opacitySlider.visualPosition; color: editor.form.accent; radius: 4 }
                        }
                        handle: Rectangle {
                            x: (opacitySlider.width - width) * opacitySlider.visualPosition
                            y: (opacitySlider.height - height) / 2
                            implicitWidth: 15; implicitHeight: 15; radius: 8
                            color: editor.form.accent
                            border.width: opacitySlider.visualFocus ? 1 : 0
                            border.color: editor.form.ink
                        }
                        Accessible.name: "背景不透明度"
                        objectName: "opacitySlider"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 40
                        value: editor.form.value("display.backgroundOpacity") ?? 0.92
                        onMoved: editor.form.edit("display.backgroundOpacity", Math.round(value * 100) / 100)
                    }
                    Label { text: Math.round(opacitySlider.value * 100) + "%"; color: editor.ink; Layout.preferredWidth: 39; horizontalAlignment: Text.AlignRight }
                }
            }
            Rectangle {
                Layout.fillHeight: !editor.narrow
                Layout.fillWidth: editor.narrow
                implicitWidth: 1; implicitHeight: 1; color: editor.form.line
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: editor.voice ? 205 : 320
                Layout.minimumWidth: 0
                spacing: 12
                Title { glyph: "layers"; label: "效果" }
                GridLayout {
                    Layout.fillWidth: true
                    columns: editor.voice && !editor.narrow ? 1 : 2
                    columnSpacing: 22
                    rowSpacing: 13
                    Layout.topMargin: editor.voice && !editor.narrow ? 16 : 0
                    GridLayout {
                        Layout.fillWidth: true
                        columns: editor.voice ? 2 : 1
                        rowSpacing: 4
                        Label { text: "描边"; color: editor.voice ? editor.ink : editor.form.muted; Layout.fillWidth: true; font.pixelSize: editor.voice ? 13 : 12 }
                        Quantity { field: "outlineWidth"; label: "描边"; from: 0; to: 30; factor: 10; unit: "px"; Layout.maximumWidth: editor.voice ? 87 : 200 }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignBottom
                        Layout.bottomMargin: editor.voice ? 0 : 4
                        Label { text: "阴影"; color: editor.ink; Layout.fillWidth: true; font.pixelSize: 13 }
                        WorkbenchSwitch {
                            objectName: "shadow"
                            Accessible.name: "阴影"
                            checked: editor.form.value(editor.prefix + "shadow") ?? true
                            onClicked: editor.form.edit(editor.prefix + "shadow", checked)
                        }
                    }
                }
            }
        }
    }
}
