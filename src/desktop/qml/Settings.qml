import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import MyASR.Desktop 1.0

Pane {
    id: root
    objectName: "workbench"
    property var base: ({})
    property var edits: ({})
    property string keyIntent: "keep"
    property bool repairConfirmed: false
    property int formGeneration: 0
    property int page: 0
    onPageChanged: if (scroll.contentItem) scroll.contentItem.contentY = 0
    property int wordRevision: 0
    readonly property string theme: value("display.theme") || "system"
    onThemeChanged: if (root.Window.window && root.Window.window.visible) desktop.previewTheme(theme)
    readonly property bool dark: theme === "dark" || (theme === "system" && Qt.styleHints.colorScheme === Qt.Dark)
    readonly property color ink: dark ? "#f0f4f0" : "#1c2723"
    readonly property color muted: dark ? "#b7c2bc" : "#52615b"
    readonly property color disabledInk: dark ? "#97a39c" : "#68766f"
    readonly property color surface: dark ? "#29312d" : "#ffffff"
    readonly property color line: dark ? "#424d47" : "#d6dfda"
    readonly property color accent: dark ? "#a1d9b8" : "#216248"
    readonly property var history: desktop.view.history || []
    padding: 0
    font.family: "Microsoft YaHei UI"
    font.pixelSize: 14
    background: Rectangle { color: root.palette.window }
    palette.window: dark ? "#1d2523" : "#edf1ef"
    palette.windowText: ink
    palette.text: ink
    palette.buttonText: ink
    palette.base: surface
    palette.button: surface
    palette.accent: accent
    palette.highlight: accent
    palette.highlightedText: dark ? "#132c20" : "#ffffff"
    palette.placeholderText: muted
    palette.toolTipBase: surface
    palette.toolTipText: ink
    palette.disabled.text: disabledInk
    palette.disabled.buttonText: disabledInk
    palette.disabled.windowText: disabledInk

    function reset() {
        base = settingsStore.values
        edits = ({})
        keyIntent = "keep"
        repairConfirmed = false
        formGeneration++
    }
    function value(name) { return edits[name] !== undefined ? edits[name] : base[name] }
    function edit(name, v) {
        const delta = Object.assign({}, edits)
        if (name !== "dictionary.csvPath" && JSON.stringify(v) === JSON.stringify(base[name]))
            delete delta[name]
        else
            delta[name] = v
        edits = delta
    }
    function selectEntry(entry) { desktop.selectHistory(entry.id); page = 0 }
    Component.onCompleted: reset()
    Connections { target: settingsStore; function onSaved() { root.reset() } }
    Connections { target: desktop; function onWordContextChanged() { root.wordRevision++ } }
    Connections {
        target: root.Window.window
        function onVisibleChanged() {
            if (!root.Window.window)
                return
            if (root.Window.window.visible) {
                desktop.previewTheme(root.theme)
            } else {
                desktop.previewTheme("")
                root.reset()
            }
        }
    }
    property bool storeReady: settingsStore.ready
    readonly property bool showSaveBar: page >= 2 || Object.keys(edits).length > 0 || keyIntent !== "keep"
                                        || settingsStore.needsRepair || settingsStore.saving
    onStoreReadyChanged: if (storeReady) reset()

    component Heading: Label {
        color: root.ink
        font.pixelSize: 28
        font.weight: Font.DemiBold
    }
    component Hint: Label {
        color: root.muted
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        font.pixelSize: 12
    }
    component PageButton: Button {
        id: pageButton
        required property int pageIndex
        required property string glyph
        Layout.fillWidth: true
        Layout.minimumHeight: 0
        Layout.preferredHeight: root.height < 370 ? 24 : 38
        flat: true
        leftPadding: 12
        rightPadding: 8
        background: Rectangle {
            radius: 5
            color: root.page === pageButton.pageIndex
                   ? (root.dark ? "#344a3c" : "#dcece1")
                   : pageButton.down || pageButton.hovered || pageButton.visualFocus
                     ? (root.dark ? "#303e35" : "#e2ebe5") : "transparent"
            border.width: pageButton.visualFocus ? 1 : 0
            border.color: root.accent
            Rectangle {
                width: 3; height: Math.min(17, parent.height - 6); radius: 2
                anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                color: root.accent
                visible: root.page === pageButton.pageIndex
            }
        }
        contentItem: RowLayout {
            spacing: 9
            Label { text: pageButton.glyph; font.family: "Segoe MDL2 Assets"; font.pixelSize: 16; color: root.ink }
            Label { text: pageButton.text; font.pixelSize: 13; font.weight: root.page === pageButton.pageIndex ? Font.DemiBold : Font.Normal; color: root.ink; elide: Text.ElideRight; Layout.fillWidth: true }
        }
        onClicked: root.page = pageIndex
    }
    component Card: Rectangle {
        default property alias contents: body.data
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight + 30
        radius: 7
        color: root.surface
        border.color: root.line
        ColumnLayout { id: body; anchors { left: parent.left; right: parent.right; top: parent.top; margins: 15 }
            spacing: 14 }
    }
    component Choice: RowLayout {
        required property string field
        required property string title
        property var names: []
        property var codes: settingsStore.options[field] || []
        Label { text: title; color: root.ink; Layout.fillWidth: true }
        ComboBox {
            Accessible.name: title
            Layout.minimumWidth: 88
            Layout.preferredWidth: Math.min(210, root.width / 3)
            model: names.length ? names : codes
            currentIndex: codes.indexOf(root.value(field))
            onActivated: root.edit(field, codes[currentIndex])
        }
    }
    component NumberField: RowLayout {
        required property string field
        required property string title
        required property int minimum
        required property int maximum
        property int scale: 1
        Label { text: title; color: root.ink; Layout.fillWidth: true }
        SpinBox {
            Accessible.name: title
            editable: true; from: minimum; to: maximum
            value: Math.round((root.value(field) || 0) * scale)
            onValueModified: root.edit(field, value / scale)
        }
    }
    component ColorField: RowLayout {
        required property string field
        required property string title
        Label { text: title; color: root.ink; Layout.fillWidth: true }
        Rectangle { width: 24; height: 24; radius: 4; border.color: root.line; color: /^#[0-9a-f]{6}$/i.test(root.value(field)) ? root.value(field) : "transparent" }
        TextField { Accessible.name: title; Layout.preferredWidth: 125; text: root.value(field) || ""; maximumLength: 7; onTextEdited: root.edit(field, text) }
    }
    component HistoryList: ColumnLayout {
        id: historyList
        required property int limit
        spacing: 0
        property var entries: root.history.slice(0, limit)
        Hint { visible: parent.entries.length === 0; text: "暂无定稿，识别完成的语句会出现在这里。"; Layout.margins: 14 }
        Repeater {
            model: parent.entries
            delegate: Button {
                id: historyButton
                required property var modelData
                required property int index
                Layout.fillWidth: true
                implicitHeight: 48
                objectName: "historyEntry_" + modelData.id
                Accessible.name: "回看 " + (modelData.time || "") + " " + modelData.text
                flat: true
                background: Rectangle {
                    color: historyButton.down || historyButton.hovered
                           ? (root.dark ? "#37463d" : "#edf4ef") : "transparent"
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: 1
                        visible: historyButton.index < historyList.entries.length - 1
                        color: root.line
                        opacity: 0.65
                    }
                }
                contentItem: RowLayout {
                    spacing: 12
                    Label { text: historyButton.modelData.time || ""; color: root.muted; font.pixelSize: 12; Layout.preferredWidth: 56 }
                    Label { text: historyButton.modelData.text; color: root.ink; elide: Text.ElideRight; Layout.fillWidth: true }
                    Label { text: "›"; color: root.muted; font.pixelSize: 18 }
                }
                onClicked: root.selectEntry(modelData)
            }
        }
    }
    RowLayout {
        anchors.fill: parent
        spacing: 0
        ColumnLayout {
            readonly property int railWidth: root.width < 630 ? 115 : 150
            Layout.minimumWidth: railWidth
            Layout.preferredWidth: railWidth
            Layout.maximumWidth: railWidth
            Layout.fillHeight: true
            Layout.margins: root.height < 370 ? 8 : 12
            spacing: root.height < 370 ? 2 : 4
            Label { text: "工作区"; color: root.muted; font.pixelSize: 12; Layout.topMargin: 12; Layout.leftMargin: 10; Layout.bottomMargin: 6 }
            PageButton { objectName: "livePage"; pageIndex: 0; glyph: "\ue7f0"; text: "实时字幕" }
            PageButton { objectName: "historyPage"; pageIndex: 1; glyph: "\ue81c"; text: "字幕历史" }
            Label { text: "设置"; color: root.muted; font.pixelSize: 12; Layout.topMargin: 10; Layout.leftMargin: 10 }
            PageButton { objectName: "recognitionPage"; pageIndex: 2; glyph: "\ue9d9"; text: "语音识别" }
            PageButton { objectName: "appearancePage"; pageIndex: 3; glyph: "\ue8d2"; text: "字幕外观" }
            PageButton { objectName: "dictionaryPage"; pageIndex: 4; glyph: "\ue736"; text: "日语查词" }
            Item { Layout.fillHeight: true }
            Label { text: "界面主题"; color: root.muted; Layout.leftMargin: 8 }
            ComboBox {
                Layout.fillWidth: true
                objectName: "themeChoice"
                Accessible.name: "界面主题"
                model: ["跟随系统", "浅色", "深色"]
                currentIndex: Math.max(0, ["system", "light", "dark"].indexOf(root.theme))
                onActivated: { root.edit("display.theme", ["system", "light", "dark"][currentIndex]); root.page = 3 }
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true
            Layout.leftMargin: 0
            Layout.topMargin: 0
            Layout.rightMargin: 0
            Layout.bottomMargin: 0
            radius: 8
            color: root.dark ? "#202623" : "#f8faf9"
            border.color: root.line
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: root.width < 630 ? 12 : 22
                spacing: 10
                ScrollView {
                    id: scroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 0
                    Layout.minimumWidth: 0
                    contentWidth: availableWidth
                    clip: true
                    ColumnLayout {
                        width: scroll.availableWidth
                        spacing: 14
                        RowLayout {
                            Layout.fillWidth: true
                            Heading {
                                Layout.fillWidth: true
                                text: ["实时字幕", "字幕历史", "语音识别", "字幕外观", "日语查词"][root.page]
                            }
                            Button {
                                visible: root.page === 0
                                highlighted: true
                                text: desktop.view.visible ? "隐藏浮窗" : "显示浮窗"
                                onClicked: desktop.command(Commands.ToggleVisible)
                            }
                        }
                        Hint {
                            Layout.fillWidth: true
                            text: [desktop.view.device || "默认播放设备", "本次运行中的定稿", "选择识别方式并配置对应参数。", "调整浮窗中的文字与背景。", "在已定稿的日语字幕上查词。"][root.page]
                        }
                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 14; visible: root.page === 0
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: previewGroup.implicitHeight
                                radius: 7; color: root.surface; border.color: root.line
                                ColumnLayout {
                                    id: previewGroup
                                    width: parent.width
                                    spacing: 0
                                    PreviewBackdrop {
                                        Layout.fillWidth: true
                                        implicitHeight: Math.max(264, 142 + previewCaption.height + 22)
                                        radius: 7
                                        Rectangle {
                                            anchors { top: parent.top; left: parent.left; margins: 14 }
                                            width: stageLabel.implicitWidth + 18; height: 26; radius: 5
                                            color: "#eaf2e9"; opacity: 0.94
                                            Label { id: stageLabel; anchors.centerIn: parent; text: "浮窗预览"; color: "#253930"; font.pixelSize: 12 }
                                        }
                                        CaptionSurface {
                                            id: previewCaption
                                            anchors {
                                                left: parent.left; right: parent.right; top: parent.top
                                                leftMargin: Math.max(12, parent.width * 0.06)
                                                rightMargin: anchors.leftMargin
                                                topMargin: 142
                                            }
                                            height: Math.max(90, desiredHeight)
                                            preview: true
                                        }
                                    }
                                    Hint {
                                        Layout.fillWidth: true; Layout.margins: 12
                                        text: [desktop.view.device, desktop.view.route, desktop.view.model, desktop.view.language, desktop.view.target].filter(s => s).join("  ·  ")
                                    }
                                }
                            }
                            RowLayout { Layout.fillWidth: true; Label { text: "最近定稿"; color: root.ink; font.pixelSize: 17; font.bold: true; Layout.fillWidth: true }
                                Button { flat: true; text: "查看全部 →"; onClicked: root.page = 1 } }
                            Card { HistoryList { Layout.fillWidth: true; limit: 3 } }
                            Button {
                                id: lookupToggle
                                visible: !!desktop.view.main
                                flat: true; checkable: true
                                text: checked ? "收起键盘查词 ▴" : "键盘查词 ▾"
                                onClicked: if (checked) lookupText.forceActiveFocus()
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: lookupToggle.visible && lookupToggle.checked
                                Hint { Layout.fillWidth: true; text: "聚焦字幕后用左右方向键移动光标，查看对应词语。" }
                                TextField {
                                    id: lookupText
                                    objectName: "keyboardLookup"
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    Accessible.name: "字幕查词，使用方向键移动光标"
                                    text: desktop.view.main || ""
                                    property var hit: {
                                        const revision = root.wordRevision
                                        return desktop.wordAt(false, text, Math.min(cursorPosition, Math.max(0, text.length - 1)))
                                    }
                                }
                                Hint { Layout.fillWidth: true; text: [lookupText.hit.reading, lookupText.hit.definition].filter(s => s).join(" · ") || "当前位置没有词条" }
                            }
                        }
                        Card { visible: root.page === 1; HistoryList { Layout.fillWidth: true; limit: 50 } }
                        ColumnLayout {
                            visible: root.page === 2; Layout.fillWidth: true; spacing: 14
                            enabled: settingsStore.ready && !settingsStore.saving
                            Card {
                                Label { text: "识别方式"; color: root.ink; font.bold: true }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: ["本地识别", "云端分段", "云端实时"]
                                        delegate: Button {
                                            id: routeButton
                                            required property int index
                                            required property string modelData
                                            readonly property string route: ["local", "cloudFile", "cloudRealtime"][index]
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            Layout.preferredHeight: 49
                                            opacity: enabled ? 1 : 0.55
                                            text: modelData
                                            readonly property bool selected: root.value("recognition.route") === route
                                            background: Rectangle {
                                                radius: 6
                                                color: routeButton.selected ? (root.dark ? "#344a3c" : "#e1f0e5")
                                                       : routeButton.hovered || routeButton.down ? (root.dark ? "#37463d" : "#edf4ef") : root.surface
                                                border.color: routeButton.selected || routeButton.visualFocus ? root.accent : root.line
                                            }
                                            contentItem: Label {
                                                text: routeButton.text
                                                color: routeButton.selected ? root.accent : root.ink
                                                font.weight: routeButton.selected ? Font.DemiBold : Font.Normal
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                elide: Text.ElideRight
                                            }
                                            onClicked: root.edit("recognition.route", route)
                                        }
                                    }
                                }
                                Choice { Layout.fillWidth: true; visible: root.value("recognition.route") === "local"; title: "本地模型"; field: "recognition.localModelId" }
                                Choice { Layout.fillWidth: true; visible: root.value("recognition.route") === "cloudFile"; title: "分段模型"; field: "recognition.fileModelId" }
                                Choice { Layout.fillWidth: true; visible: root.value("recognition.route") === "cloudRealtime"; title: "实时模型"; field: "recognition.realtimeModelId" }
                                Choice {
                                    Layout.fillWidth: true; title: "识别语言"; field: "recognition.language"
                                    readonly property string route: root.value("recognition.route") || "local"
                                    readonly property var modelId: root.value(route === "cloudFile" ? "recognition.fileModelId" : "recognition.realtimeModelId")
                                    codes: route === "local" ? settingsStore.options[field] : (settingsStore.options.cloudLanguages[modelId] || [])
                                    names: codes.map(code => ({"ja":"日语", "en":"英语", "zh":"中文"}[code] || code))
                                }
                                ColumnLayout {
                                    id: modelActions
                                    Layout.fillWidth: true
                                    visible: !!modelStore && root.value("recognition.route") === "local"
                                    readonly property var status: modelStore ? modelStore.state : ({})
                                    readonly property string selected: root.value("recognition.localModelId") || ""
                                    Hint { text: (modelActions.status.installed || []).includes(modelActions.selected) ? "已安装" : (modelActions.status.recorded || []).includes(modelActions.selected) ? "需要重新下载" : "待下载" }
                                    Flow {
                                        Layout.fillWidth: true
                                        spacing: 6
                                        Button { objectName: "downloadModel"; text: "下载模型"; enabled: !!modelActions.status.canInstall; onClicked: modelStore.install(modelActions.selected) }
                                        Button { objectName: "cancelModel"; text: "取消下载"; enabled: !!modelActions.status.download; onClicked: modelStore.cancel() }
                                        Button { objectName: "deleteModel"; text: "删除模型"; enabled: (modelActions.status.removable || []).includes(modelActions.selected); onClicked: modelStore.remove(modelActions.selected) }
                                    }
                                    Hint { Layout.fillWidth: true; text: modelActions.status.download ? modelActions.status.download + " · " + modelActions.status.received + " / " + modelActions.status.total + " 字节" : (modelActions.status.message || "") }
                                }
                            }
                            Card {
                                id: segmentationCard
                                readonly property string prefix: "segmentation." + (root.value("recognition.route") || "local") + "."
                                Label { text: "断句"; color: root.ink; font.bold: true }
                                CheckBox { text: "按语音停顿断句（本机 VAD）"; checked: root.value(segmentationCard.prefix + "vadEnabled") === true; onClicked: root.edit(segmentationCard.prefix + "vadEnabled", checked) }
                                NumberField { Layout.fillWidth: true; visible: root.value(segmentationCard.prefix + "vadEnabled") === true; title: "句末静音（毫秒）"; field: segmentationCard.prefix + "endSilenceMs"; minimum: 100; maximum: 2000 }
                                NumberField { Layout.fillWidth: true; visible: root.value(segmentationCard.prefix + "vadEnabled") === false; title: "固定时窗（毫秒）"; field: segmentationCard.prefix + "fixedWindowMs"; minimum: 1000; maximum: 10000 }
                            }
                            Card {
                                visible: root.value("recognition.route") !== "local"
                                Label { text: "OpenAI 密钥 · " + (settingsStore.hasKey ? "已配置" : "未配置"); color: root.ink; font.bold: true }
                                TextField {
                                    id: secret; objectName: "cloudKey"; Layout.fillWidth: true; echoMode: TextInput.Password
                                    placeholderText: "输入新密钥，保留原值请留空"
                                    placeholderTextColor: root.muted
                                    onTextEdited: root.keyIntent = text.length ? "set" : "keep"
                                    Connections { target: root; function onFormGenerationChanged() { secret.clear() } }
                                }
                                Button { text: root.keyIntent === "clear" ? "撤销本次清除" : "清除密钥"; onClicked: { secret.clear(); root.keyIntent = root.keyIntent === "clear" ? "keep" : "clear" } }
                                Hint {
                                    Layout.fillWidth: true
                                    text: {
                                        const live = root.value("recognition.route") === "cloudRealtime"
                                        const model = root.value(live ? "recognition.realtimeModelId" : "recognition.fileModelId")
                                        return (live ? "云端实时" : "云端分段") + " · " + model + " · " + root.value("recognition.language") + "。将向 OpenAI 发送默认播放设备的混音，可能产生费用。" + (live ? "两种断句方式都会持续上传，包括停顿和静音帧。本机 VAD 只决定提交时机。" : "")
                                    }
                                }
                            }
                        }
                        ColumnLayout {
                            visible: root.page === 3; Layout.fillWidth: true; spacing: 14
                            enabled: settingsStore.ready && !settingsStore.saving
                            PreviewBackdrop {
                                Layout.fillWidth: true
                                implicitHeight: Math.max(130, displaySample.implicitHeight + 28)
                                radius: 7
                                Rectangle { anchors.fill: parent; anchors.margins: 17; radius: 6; color: /^#[0-9a-f]{6}$/i.test(root.value("display.background")) ? root.value("display.background") : desktop.view.background; opacity: root.value("display.backgroundOpacity") ?? 1 }
                                Label {
                                    id: displaySample
                                    anchors.centerIn: parent
                                    width: Math.max(0, parent.width - 32)
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WrapAnywhere
                                    text: "字幕の表示サンプル"
                                    font: settingsStore.previewFont(root.value("display.fontFamilies") || [], root.value("display.fontSizePt") || desktop.view.fontSize)
                                    color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : desktop.view.foreground
                                }
                            }
                            Card {
                                Label { text: "字体与回退顺序（逗号分隔）"; color: root.ink }
                                TextField { id: fontNames; Layout.fillWidth: true; text: (root.base["display.fontFamilies"] || []).join(", "); onTextEdited: root.edit("display.fontFamilies", text.split(",").map(f => f.trim()).filter(f => f.length)); Connections { target: root; function onFormGenerationChanged() { fontNames.text = (root.base["display.fontFamilies"] || []).join(", ") } } }
                                NumberField { Layout.fillWidth: true; title: "字号（pt）"; field: "display.fontSizePt"; minimum: 8; maximum: 72 }
                                ColorField { Layout.fillWidth: true; title: "文字色"; field: "display.foreground" }
                                ColorField { Layout.fillWidth: true; title: "背景色"; field: "display.background" }
                                NumberField { Layout.fillWidth: true; title: "背景不透明度（%）"; field: "display.backgroundOpacity"; minimum: 0; maximum: 100; scale: 100 }
                                NumberField { Layout.fillWidth: true; title: "保留定稿条数"; field: "display.historyLimit"; minimum: 1; maximum: 50 }
                                Hint { text: "缩小上限将在下一条定稿时生效。" }
                            }
                        }
                        ColumnLayout {
                            visible: root.page === 4; Layout.fillWidth: true; spacing: 14
                            enabled: settingsStore.ready && !settingsStore.saving
                            Card {
                                Label { text: "当前词表"; color: root.ink; font.bold: true }
                                Hint { Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; text: root.value("dictionary.csvPath") || "随包词表" }
                                Hint { Layout.fillWidth: true; visible: text.length > 0; text: settingsStore.dictionaryMessage }
                                RowLayout { Button { text: "选择 CSV…"; onClicked: chooser.open() }
                                    Button { text: "恢复随包词表"; onClicked: root.edit("dictionary.csvPath", null) } }
                                FileDialog { id: chooser; title: "选择日语词表"; nameFilters: ["CSV (*.csv)"]; onAccepted: root.edit("dictionary.csvPath", settingsStore.localPath(selectedFile)) }
                            }
                        }
                    }
                }
                Hint { Layout.fillWidth: true; text: settingsStore.message; visible: text.length > 0 && root.height >= 315 }
                CheckBox { visible: settingsStore.needsRepair; checked: root.repairConfirmed; text: "使用当前表单修复并替换设置文件"; onClicked: root.repairConfirmed = checked }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; visible: root.showSaveBar; color: root.line }
                RowLayout {
                    Layout.fillWidth: true
                    visible: root.showSaveBar
                    Hint { Layout.fillWidth: true; Layout.minimumWidth: 0; text: settingsStore.saving ? "正在保存…" : Object.keys(root.edits).length || root.keyIntent !== "keep" ? "有未保存的更改" : "设置已保存" }
                    Button { text: "放弃更改"; onClicked: root.reset() }
                    Button { objectName: "saveSettings"; text: "保存"; highlighted: true; enabled: settingsStore.ready && !settingsStore.saving && (!settingsStore.needsRepair || root.repairConfirmed); onClicked: settingsStore.save(root.edits, root.keyIntent, secret.text, root.repairConfirmed) }
                }
            }
        }
    }
}
