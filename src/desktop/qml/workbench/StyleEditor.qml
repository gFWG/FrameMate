pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: editor
    required property WorkbenchViewModel vm
    required property bool voice
    readonly property string prefix: voice ? "display." : "ocr."
    readonly property string sizeLabel: voice ? "主字幕字号" : "对白字号上限"
    Layout.fillWidth: true
    Layout.minimumWidth: 0
    enabled: vm.ready && !vm.saving
    spacing: 0

    WorkbenchHeading {
        title: editor.voice ? "字幕外观" : "对白外观"
        WorkbenchButton {
            objectName: "resetStyle"
            text: "恢复默认"
            flat: true
            glyph: "rotate-ccw"
            iconSize: 14
            onClicked: editor.vm.restoreStyle()
        }
    }
    SettingsGroup {
        SettingsExpander {
            first: true
            name: "typeSection"
            title: "字体与排版"
            glyph: "type"
            summary: editor.vm.fontFamily + " · " + editor.vm.fontSizePt +
                (editor.voice ? " / " + editor.vm.secondaryFontSizePt + " pt" : " pt 上限")
            content: ColumnLayout {
                spacing: 0
                SettingsRow {
                    nested: true
                    title: "字体"
                    WorkbenchCombo {
                        objectName: "fontFamily"
                        Accessible.name: "字体"
                        model: editor.vm.fonts
                        currentIndex: editor.vm.fonts.indexOf(editor.vm.fontFamily)
                        displayText: currentText + (currentText === "Yu Gothic UI" ? " · 默认" : "")
                        onActivated: editor.vm.fontFamily = currentText
                    }
                }
                SettingsRow {
                    nested: true
                    title: "字重"
                    WorkbenchCombo {
                        objectName: "fontWeight"
                        Accessible.name: "字重"
                        model: ["常规", "中等", "半粗", "粗体"]
                        currentIndex: (editor.vm.fontWeight - 400) / 100
                        onActivated: editor.vm.fontWeight = 400 + currentIndex * 100
                    }
                }
                SettingsRow {
                    nested: true
                    title: editor.sizeLabel
                    description: editor.voice ? "" : "根据原画估算字号，最高不超过此值"
                    WorkbenchNumber {
                        objectName: editor.prefix + "fontSizePt"
                        label: editor.sizeLabel
                        currentValue: editor.vm.fontSizePt
                        onEdited: value => editor.vm.fontSizePt = value
                    }
                }
                SettingsRow {
                    nested: true
                    visible: editor.voice
                    title: "次字幕字号"
                    WorkbenchNumber {
                        objectName: "display.secondaryFontSizePt"
                        label: "次字幕字号"
                        currentValue: editor.vm.secondaryFontSizePt
                        onEdited: value => editor.vm.secondaryFontSizePt = value
                    }
                }
                SettingsRow {
                    nested: true
                    title: "字间距"
                    WorkbenchNumber {
                        objectName: editor.prefix + "letterSpacing"
                        label: "字间距"
                        factor: 10
                        from: -10; to: 50; unit: "px"
                        currentValue: editor.vm.letterSpacing
                        onEdited: value => editor.vm.letterSpacing = value
                    }
                }
            }
        }
        SettingsExpander {
            name: "colorSection"
            title: editor.voice ? "配色与背景" : "文字颜色"
            glyph: "palette"
            summary: editor.voice ? Math.round(editor.vm.backgroundOpacity * 100) + "%" : editor.vm.foreground
            foreground: editor.vm.foreground
            backgroundColor: editor.voice ? editor.vm.background : "transparent"
            content: ColumnLayout {
                spacing: 0
                SettingsRow {
                    nested: true
                    title: "文字颜色"
                    ColorField {
                        vm: editor.vm
                        title: "文字颜色"
                        key: editor.prefix + "foreground"
                        hex: editor.vm.foreground
                        onEdited: value => editor.vm.foreground = value
                    }
                }
                SettingsRow {
                    visible: editor.voice
                    nested: true
                    title: "背景颜色"
                    ColorField {
                        vm: editor.vm
                        title: "背景颜色"
                        key: "display.background"
                        hex: editor.vm.background
                        onEdited: value => editor.vm.background = value
                    }
                }
                SettingsRow {
                    visible: editor.voice
                    nested: true
                    title: "背景不透明度"
                    RowLayout {
                        Layout.preferredWidth: WorkbenchMetrics.fieldWidth
                        Layout.minimumWidth: WorkbenchMetrics.fieldMinimumWidth
                        spacing: WorkbenchMetrics.gap
                        Slider {
                            id: opacitySlider
                            objectName: "opacitySlider"
                            Accessible.name: "背景不透明度"
                            Layout.fillWidth: true
                            implicitHeight: WorkbenchMetrics.controlHeight
                            stepSize: 0.01
                            value: editor.vm.backgroundOpacity
                            onMoved: editor.vm.backgroundOpacity = Math.round(value * 100) / 100
                            background: Rectangle {
                                x: opacitySlider.leftPadding
                                y: (opacitySlider.height - height) / 2
                                width: opacitySlider.availableWidth
                                height: 4
                                radius: 2
                                color: WorkbenchTheme.line
                                Rectangle {
                                    width: opacitySlider.visualPosition * parent.width
                                    height: parent.height
                                    radius: 2
                                    color: WorkbenchTheme.accent
                                }
                            }
                            handle: Rectangle {
                                implicitWidth: WorkbenchMetrics.sliderThumbSize
                                implicitHeight: implicitWidth
                                x: opacitySlider.leftPadding + opacitySlider.visualPosition * (opacitySlider.availableWidth - width)
                                y: (opacitySlider.height - height) / 2
                                radius: width / 2
                                color: WorkbenchTheme.surface
                                border.width: opacitySlider.visualFocus || opacitySlider.pressed ? 6 : 4
                                border.color: WorkbenchTheme.accent
                            }
                        }
                        Label {
                            Layout.preferredWidth: 40
                            horizontalAlignment: Text.AlignRight
                            text: Math.round(opacitySlider.value * 100) + "%"
                            color: WorkbenchTheme.ink
                            font.pixelSize: WorkbenchMetrics.controlTextSize
                        }
                    }
                }
            }
        }
        SettingsExpander {
            name: "effectsSection"
            title: "描边与阴影"
            glyph: "layers"
            summary: (editor.vm.outlineWidth ? editor.vm.outlineWidth + " px 描边" : "无描边")
                + (editor.vm.shadow ? " · 有阴影" : " · 无阴影")
            content: ColumnLayout {
                spacing: 0
                SettingsRow {
                    nested: true
                    title: "描边宽度"
                    WorkbenchNumber {
                        objectName: editor.prefix + "outlineWidth"
                        label: "描边宽度"
                        factor: 10
                        from: 0; to: 30; unit: "px"
                        currentValue: editor.vm.outlineWidth
                        onEdited: value => editor.vm.outlineWidth = value
                    }
                }
                SettingsRow {
                    nested: true
                    title: "描边颜色"
                    ColorField {
                        vm: editor.vm
                        title: "描边颜色"
                        key: editor.prefix + "outlineColor"
                        hex: editor.vm.outlineColor
                        allowAutomatic: true
                        onEdited: value => editor.vm.outlineColor = value
                    }
                }
                SettingsRow {
                    nested: true
                    title: "阴影"
                    WorkbenchSwitch {
                        objectName: "shadow"
                        Accessible.name: "阴影"
                        checked: editor.vm.shadow
                        onClicked: editor.vm.shadow = checked
                    }
                }
            }
        }
    }
    SettingsGroup {
        objectName: "contrastWarning"
        Layout.topMargin: WorkbenchMetrics.gap
        color: WorkbenchTheme.warningBackground
        visible: editor.voice && editor.vm.lowContrast
        SettingsRow {
            first: true
            title: "文字对比度低"
            glyph: "circle-alert"
            WorkbenchButton {
                objectName: "restoreContrast"
                text: "使用高对比配色"
                flat: true
                onClicked: editor.vm.restoreContrast()
            }
        }
    }
}
