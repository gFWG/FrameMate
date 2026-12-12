import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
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
    readonly property bool ocrMode: ocrController ? ocrController.ocrMode : false
    property var submittedEdits: ({})
    property bool submittedKey: false
    readonly property bool bound: ocrMode && ocrController.selected >= 0
    readonly property bool voiceVisible: !ocrMode && desktop.view.visible === true
    readonly property bool canStart: settingsStore.ready && !settingsStore.needsRepair && !settingsStore.saving
    readonly property bool routeEdited: keyIntent !== "keep" || Object.keys(edits).some(name => name.startsWith("recognition."))
    readonly property string route: value("recognition.route") || "local"
    readonly property string voiceStatus: !voiceVisible ? "待启动" : desktop.view.tone === "green" ? "识别中" : desktop.view.indicator || "准备识别"
    readonly property string ocrStatus: !ocrMode ? "待选窗口" : ocrController.picking ? "选择窗口"
        : !bound ? "待选窗口" : ocrController.paused ? "已暂停" : ocrController.calibrated ? "已选窗口" : "待框选"
    onOcrModeChanged: page = ocrMode ? 5 : 0
    Connections {
        target: ocrController
        function onPickingFinished(selected) {
            if (!selected && settingsStore.ready) desktop.command(Commands.Settings)
        }
    }
    readonly property bool compactNavigation: width <= 720
    readonly property int navigationWidth: width <= 890 ? 136 : 169
    readonly property int navigationPadding: width <= 890 ? 6 : 10
    onPageChanged: if (scroll.contentItem) scroll.contentItem.contentY = 0
    property int wordRevision: 0
    readonly property string theme: value("display.theme") || "system"
    onThemeChanged: if (root.Window.window && root.Window.window.visible) desktop.previewTheme(theme)
    readonly property bool dark: theme === "dark" || (theme === "system" && Qt.styleHints.colorScheme === Qt.Dark)
    readonly property color ink: dark ? "#f1f6f4" : "#182523"
    readonly property color muted: dark ? "#afbfba" : "#586762"
    readonly property color disabledInk: dark ? "#a1b2ac" : "#596a63"
    readonly property color surface: dark ? "#242e2f" : "#ffffff"
    readonly property color line: dark ? "#3b4949" : "#d7dfdc"
    readonly property color accent: dark ? "#82dcb9" : "#116e57"
    readonly property var history: desktop.view.history || []
    padding: 0
    font.family: "Microsoft YaHei UI"
    font.pixelSize: 14
    background: Rectangle { color: root.palette.window }
    palette.window: dark ? "#141b1c" : "#eaf0ee"
    palette.windowText: ink
    palette.text: ink
    palette.buttonText: ink
    palette.base: surface
    palette.mid: line
    palette.alternateBase: dark ? "#2f4340" : "#e2eeeb"
    palette.button: surface
    palette.accent: accent
    palette.highlight: accent
    palette.highlightedText: dark ? "#0a3729" : "#ffffff"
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
    function selectEntry(entry) {
        stage.examples = false
        desktop.selectHistory(entry.id)
        page = 0
    }
    function saveAll() {
        submittedEdits = edits
        submittedKey = keyIntent !== "keep"
        settingsStore.save(submittedEdits, keyIntent, keyIntent === "set" ? secret.text : "", repairConfirmed)
    }
    Component.onCompleted: { reset(); page = ocrMode ? 5 : 0 }
    Connections { target: settingsStore; function onSaved() {
        const remaining = Object.assign({}, root.edits)
        for (const name of Object.keys(root.submittedEdits))
            if (JSON.stringify(remaining[name]) === JSON.stringify(root.submittedEdits[name])) delete remaining[name]
        root.base = settingsStore.values
        root.edits = remaining
        if (root.submittedKey) { root.keyIntent = "keep"; root.formGeneration++ }
        root.submittedEdits = ({})
        root.submittedKey = false
        root.repairConfirmed = false
    } }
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
    readonly property bool hasChanges: Object.keys(edits).length > 0 || keyIntent !== "keep"
    readonly property string problem: settingsStore.saving ? "" : settingsStore.problem
    readonly property bool showSaveBar: hasChanges || !!problem || settingsStore.needsRepair || settingsStore.saving
    onStoreReadyChanged: if (storeReady) reset()

    component RetryButton: WorkbenchButton {
        text: "重试"
        visible: desktop.view.canRetryRecognition === true
        enabled: visible && settingsStore.ready && !settingsStore.saving
        Accessible.description: "使用已保存的识别设置重新连接"
        ToolTip.text: Accessible.description
        ToolTip.visible: hovered
        ToolTip.delay: 600
        onClicked: desktop.command(Commands.Retry)
    }
    component Heading: Label {
        color: root.ink
        font.pixelSize: root.width < 610 ? 19 : 22
        font.weight: Font.DemiBold
    }
    component Hint: Label {
        color: root.muted
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        font.pixelSize: 12
    }
    component UiIcon: WorkbenchIcon {
        name: "info"
        color: root.muted
    }
    component PageButton: Basic.Button {
        id: pageButton
        required property int pageIndex
        required property string glyph
        readonly property bool current: root.page === pageIndex
        readonly property color tint: current ? root.accent : root.ink
        Layout.fillWidth: !root.compactNavigation
        Layout.preferredHeight: root.compactNavigation ? 33 : 38
        flat: true
        leftPadding: root.compactNavigation ? 6 : root.width <= 890 ? 9 : 12
        rightPadding: 8
        background: Rectangle {
            radius: 5
            color: root.page === pageButton.pageIndex
                   ? (root.dark ? "#2f4340" : "#e2eeeB")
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
            spacing: root.width <= 890 ? 9 : 11
            WorkbenchIcon {
                visible: root.width > 610
                name: pageButton.glyph
                color: pageButton.tint
            }
            Label {
                text: pageButton.text
                font.pixelSize: root.width <= 890 ? 13 : 14
                font.weight: pageButton.current ? Font.DemiBold : Font.Normal
                color: pageButton.tint
                Layout.fillWidth: !root.compactNavigation
            }
            Rectangle {
                visible: !root.compactNavigation && (pageButton.pageIndex === 0
                         ? root.voiceVisible && desktop.view.tone === "green"
                         : pageButton.pageIndex === 5 && root.bound && ocrController.calibrated && !ocrController.paused)
                implicitWidth: 7; implicitHeight: 7; radius: 4; color: root.accent
            }
        }
        ToolTip.visible: root.compactNavigation && hovered
        ToolTip.text: text
        Accessible.name: text
        onClicked: root.page = pageIndex
    }
    component Card: Rectangle {
        id: card
        readonly property int verticalPadding: 17
        default property alias contents: body.data
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight + 2 * verticalPadding
        radius: 7
        color: root.surface
        border.color: root.line
        ColumnLayout { id: body; anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 17; rightMargin: 17; topMargin: card.verticalPadding }
            spacing: 10 }
    }
    component SampleText: TextEdit {
        id: sampleLine
        width: parent.width
        color: stage.sample.foreground
        horizontalAlignment: TextEdit.AlignHCenter
        wrapMode: TextEdit.Wrap
        readOnly: true
        activeFocusOnPress: false
        textFormat: TextEdit.PlainText
        CaptionEffects {
            z: -1
            anchors.fill: parent
            text: sampleLine.text
            font: sampleLine.font
            foreground: sampleLine.color
            horizontalAlignment: sampleLine.horizontalAlignment
            outlineWidth: stage.sample.outlineWidth
            shadow: stage.sample.shadow
        }
    }
    component NumberField: RowLayout {
        required property string field
        required property string title
        required property int minimum
        required property int maximum
        id: numberField
        property string unit: ""
        spacing: 10
        Label { text: title; font.pixelSize: 13; color: root.ink; Layout.fillWidth: !numberField.unit }
        WorkbenchNumber {
            form: root
            field: numberField.field
            label: numberField.title
            unit: numberField.unit
            Layout.fillWidth: false
            Layout.preferredWidth: unit ? 87 : 115
            from: numberField.minimum; to: numberField.maximum
        }
    }
    component HistoryList: ColumnLayout {
        id: historyList
        required property int limit
        spacing: 0
        property var entries: root.history.slice(0, limit)
        Hint { visible: parent.entries.length === 0; text: "暂无定稿"; Layout.margins: 14 }
        Repeater {
            model: parent.entries
            delegate: Button {
                id: historyButton
                required property var modelData
                required property int index
                Layout.fillWidth: true
                implicitHeight: 48
                leftPadding: 8
                rightPadding: 15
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
                    spacing: 16
                    Label { text: historyButton.modelData.time || ""; color: root.muted; font.family: "Segoe UI"; font.pixelSize: 12; Layout.preferredWidth: 48 }
                    Label { text: historyButton.modelData.text; color: root.ink; font.family: "Yu Gothic UI"; font.pixelSize: 16; font.weight: Font.Normal; elide: Text.ElideRight; Layout.fillWidth: true }
                }
                onClicked: root.selectEntry(modelData)
            }
        }
    }
    component HistoryPanel: Rectangle {
        required property int limit
        Layout.fillWidth: true
        implicitHeight: historyRows.implicitHeight + 32
        radius: 7
        color: root.surface
        border.color: root.line
        HistoryList { id: historyRows; x: 16; y: 16; width: parent.width - 32; limit: parent.limit }
    }
    GridLayout {
        anchors.fill: parent
        columns: root.compactNavigation ? 1 : 2
        rowSpacing: 0
        columnSpacing: 0
        GridLayout {
            columns: root.compactNavigation ? 8 : 1
            Layout.fillWidth: root.compactNavigation
            Layout.fillHeight: !root.compactNavigation
            Layout.preferredWidth: root.compactNavigation ? -1 : root.navigationWidth - 2 * root.navigationPadding
            Layout.minimumWidth: root.compactNavigation ? 0 : Layout.preferredWidth
            Layout.maximumWidth: root.compactNavigation ? Infinity : Layout.preferredWidth
            Layout.leftMargin: root.navigationPadding
            Layout.rightMargin: root.navigationPadding
            Layout.topMargin: root.compactNavigation ? 4 : 12
            Layout.bottomMargin: root.compactNavigation ? 9 : 12
            rowSpacing: 4
            columnSpacing: 4
            Label { visible: !root.compactNavigation; text: "识别"; color: root.muted; font.pixelSize: 12; Layout.leftMargin: 12; Layout.bottomMargin: 6 }
            PageButton { objectName: "livePage"; pageIndex: 0; glyph: "audio-lines"; text: "语音字幕" }
            PageButton { objectName: "ocrPage"; pageIndex: 5; glyph: "scan-text"; text: "窗口 OCR" }
            Rectangle { visible: !root.compactNavigation; Layout.fillWidth: true; implicitHeight: 1; color: root.line; Layout.margins: 10 }
            PageButton { objectName: "historyPage"; pageIndex: 1; glyph: "history"; text: "语音历史" }
            PageButton { objectName: "dictionaryPage"; pageIndex: 4; glyph: "book-open"; text: "日语查词" }
            Item { Layout.fillHeight: !root.compactNavigation; Layout.fillWidth: root.compactNavigation }
            Basic.Button {
                id: themeButton
                Layout.fillWidth: !root.compactNavigation
                Layout.preferredWidth: root.compactNavigation ? 36 : -1
                Layout.preferredHeight: root.compactNavigation ? 33 : 38
                objectName: "themeChoice"
                Accessible.name: "界面主题"
                flat: true
                enabled: settingsStore.ready && !settingsStore.saving
                background: Rectangle {
                    radius: 5
                    color: themeButton.hovered || themeButton.down ? root.palette.alternateBase : "transparent"
                    border.width: themeButton.visualFocus ? 1 : 0
                    border.color: root.accent
                }
                horizontalPadding: root.compactNavigation ? 8 : 12
                contentItem: RowLayout {
                    spacing: 11
                    WorkbenchIcon {
                        name: root.theme === "light" ? "sun" : root.theme === "dark" ? "moon" : "monitor"
                        color: root.ink
                    }
                    Label { visible: !root.compactNavigation; text: root.theme === "light" ? "浅色" : root.theme === "dark" ? "深色" : "跟随系统"; color: root.ink; font.pixelSize: 13; Layout.fillWidth: true }
                }
                onClicked: themeMenu.open()
                Basic.Menu {
                    id: themeMenu
                    objectName: "themeMenu"
                    palette: root.palette
                    padding: 4
                    width: 134
                    y: root.compactNavigation ? themeButton.height : -height
                    background: Rectangle { radius: 7; color: root.surface; border.color: root.line }
                    component ThemeItem: Basic.MenuItem {
                        id: option
                        required property string mode
                        checkable: true
                        checked: root.theme === mode
                        onTriggered: root.edit("display.theme", mode)
                        implicitHeight: 34
                        indicator: null
                        leftPadding: 10
                        rightPadding: 10
                        background: Rectangle {
                            radius: 4
                            color: option.highlighted || option.hovered ? root.accent : "transparent"
                        }
                        contentItem: RowLayout {
                            Label {
                                Layout.fillWidth: true
                                color: option.highlighted || option.hovered ? root.palette.highlightedText : root.ink
                                text: option.text
                                font.pixelSize: 13
                            }
                            WorkbenchIcon {
                                visible: option.checked
                                name: "check"
                                color: option.highlighted || option.hovered ? root.palette.highlightedText : root.accent
                            }
                        }
                    }
                    ThemeItem { text: "跟随系统"; mode: "system" }
                    ThemeItem { text: "浅色"; mode: "light" }
                    ThemeItem { text: "深色"; mode: "dark" }
                }
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true
            Layout.leftMargin: 0
            Layout.topMargin: 0
            Layout.rightMargin: -8
            Layout.bottomMargin: -8
            radius: 8
            color: root.dark ? "#1b2224" : "#f6f8f8"
            border.color: root.line
            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: root.width <= 890 ? 15 : Math.min(28, Math.round(root.width * 0.025))
                anchors.rightMargin: anchors.leftMargin + 8
                anchors.topMargin: root.width <= 890 ? 15 : 19
                anchors.bottomMargin: 21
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
                        spacing: 16
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            Layout.minimumHeight: root.page === 4 ? 32 : 36
                            Heading {
                                text: root.page === 0 ? "语音字幕" : root.page === 5 ? "窗口 OCR" : root.page === 1 ? "语音历史" : "日语查词"
                            }
                            Rectangle {
                                visible: root.page === 0 || root.page === 5
                                implicitWidth: 7; implicitHeight: 7; radius: 4
                                color: root.page === 5 ? root.bound && !ocrController.paused ? root.accent : root.muted
                                       : root.voiceVisible && desktop.view.tone === "green" ? root.accent : root.muted
                            }
                            Label {
                                visible: root.page === 0 || root.page === 5
                                text: root.page === 0 ? root.voiceStatus : root.ocrStatus
                                color: root.muted; font.pixelSize: 12; elide: Text.ElideRight
                                Layout.minimumWidth: 0
                            }
                            Hint { visible: root.page === 4; text: "语音字幕与窗口 OCR 共用" }
                            Item { Layout.fillWidth: true }
                            NumberField { visible: root.page === 1; enabled: settingsStore.ready && !settingsStore.saving; Layout.fillWidth: false; title: "保留"; field: "display.historyLimit"; minimum: 1; maximum: 50; unit: "条" }
                            RetryButton { objectName: "retryRecognition"; visible: root.page === 0 && desktop.view.canRetryRecognition === true }
                            WorkbenchButton {
                                objectName: "desktopView"
                       glyph: "monitor"
                                visible: root.page === 0 && root.voiceVisible
                                text: "桌面视图"; flat: true
                                onClicked: root.Window.window.showMinimized()
                            }
                            WorkbenchButton {
                                objectName: "voiceAction"
                       glyph: root.voiceVisible ? "square" : "play"
                                visible: root.page === 0
                                highlighted: true
                                enabled: root.canStart && (root.voiceVisible || !root.routeEdited)
                                text: root.voiceVisible ? "停止" : root.ocrMode ? "切换到语音" : "开始"
                                onClicked: {
                                    if (root.ocrMode) ocrController.setOcrMode(false)
                                    else desktop.command(Commands.ToggleVisible)
                                }
                            }
                            WorkbenchButton {
                                objectName: "startOcr"
                       glyph: root.bound ? "app-window" : "play"
                                visible: root.page === 5
                                highlighted: !root.bound
                                enabled: root.canStart && !!ocrController && !ocrController.picking
                                text: root.bound ? "换窗" : root.voiceVisible ? "开始 OCR" : "开始"
                                onClicked: {
                                    root.Window.window.showMinimized()
                                    ocrController.startPicking()
                                }
                            }
                            WorkbenchButton {
                                objectName: "resumeOcr"
                       glyph: "play"
                                visible: root.page === 5 && root.bound && ocrController.calibrated
                                text: root.bound && ocrController.paused ? "继续" : "返回游戏"
                                highlighted: true
                                onClicked: {
                                    root.Window.window.showMinimized()
                                    ocrController.returnToTarget()
                                }
                            }
                        }
                        ColumnLayout {
                            visible: root.page === 5 && root.bound
                            Layout.fillWidth: true
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideMiddle
                                textFormat: Text.PlainText
                                text: root.bound ? ocrController.targetTitle : ""
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                WorkbenchButton {
                                    objectName: "calibrateOcr"
                           glyph: "scan"
                                    text: "重新框选"
                                    onClicked: {
                                        root.Window.window.showMinimized()
                                        ocrController.calibrate()
                                        ocrController.returnToTarget()
                                    }
                                }
                                WorkbenchButton {
                                    objectName: "pauseOcr"
                           glyph: "pause"
                                    visible: root.bound && ocrController.calibrated && !ocrController.paused
                                    text: "暂停"
                                    onClicked: ocrController.togglePause()
                                }
                                WorkbenchButton { glyph: "square"; flat: true; text: "结束"; onClicked: ocrController.stopCapture() }
                            }
                        }
                        Hint {
                            visible: root.page === 5 && text.length > 0
                            Layout.fillWidth: true
                            text: {
                                if (!root.ocrMode) return root.voiceVisible ? "开始后将暂停语音识别" : ""
                                const state = ocrController.status
                                return ["请选择游戏窗口", "等待目标窗口处于前台", "识别已暂停，继续后切回游戏",
                                        "已暂停", "正在识别游戏窗口"].includes(state) ? "" : state
                            }
                        }
                        Card {
                            visible: root.page === 0
                            enabled: settingsStore.ready && !settingsStore.saving
                            GridLayout {
                                Layout.fillWidth: true
                                columns: width < 460 ? 2 : 4
                                columnSpacing: 9
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    spacing: 9
                                    WorkbenchIcon { name: "volume-2"; color: root.ink }
                                    Label {
                                        Layout.fillWidth: true; Layout.minimumWidth: 0
                                        elide: Text.ElideRight
                                        text: desktop.view.device || "默认播放设备"
                                        textFormat: Text.PlainText
                                        font.pixelSize: 13
                                    }
                                }
                                WorkbenchCombo {
                                    objectName: "recognitionRoute"
                                    Accessible.name: "识别方式"
                                    Layout.preferredWidth: 89
                                    model: ["本地识别", "云端分段", "云端实时"]
                                    readonly property var routes: settingsStore.options["recognition.route"]
                                    currentIndex: routes.indexOf(root.route)
                                    onActivated: root.edit("recognition.route", routes[currentIndex])
                                }
                                WorkbenchCombo {
                                    objectName: "recognitionLanguage"
                                    Accessible.name: "识别语言"
                                    Layout.preferredWidth: 63
                                    readonly property var modelId: root.value(root.route === "cloudFile" ? "recognition.fileModelId" : "recognition.realtimeModelId")
                                    readonly property var codes: root.route === "local" ? settingsStore.options["recognition.language"] : (settingsStore.options.cloudLanguages[modelId] || [])
                                    model: codes.map(code => ({"ja":"日语", "en":"英语", "zh":"中文"}[code] || code))
                                    currentIndex: codes.indexOf(root.value("recognition.language"))
                                    onActivated: root.edit("recognition.language", codes[currentIndex])
                                }
                                WorkbenchButton {
                                    id: recognition
                                    objectName: "recognitionPage"
                                    text: "识别设置"
                                    glyph: checked ? "chevron-up" : "chevron-down"
                                    flat: true; checkable: true
                                    palette.buttonText: root.accent
                                    Layout.alignment: Qt.AlignRight
                                }
                            }
                            Rectangle {
                                id: cloudNotice
                                Layout.fillWidth: true
                                visible: root.route !== "local"
                                implicitHeight: cloudNoticeContent.implicitHeight + 20
                                radius: 5
                                color: root.dark ? "#3c3220" : "#fcf2dc"
                                RowLayout {
                                    id: cloudNoticeContent
                                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
                                    spacing: 9
                                    UiIcon {
                                        color: root.dark ? "#f3cb7c" : "#865916"
                                        Layout.alignment: Qt.AlignTop
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        color: root.dark ? "#f3cb7c" : "#865916"
                                        font.pixelSize: 13
                                        wrapMode: Text.WordWrap
                                        text: (root.value("recognition.route") === "cloudRealtime"
                                               ? "云端实时会向 OpenAI 持续发送系统混音，包括静音帧。"
                                               : "云端分段会向 OpenAI 逐段上传系统混音。")
                                              + "可能包含其他应用声音，可能产生费用。语音模式启动后自动恢复。"
                                    }
                                }
                            }
                        }
                        ColumnLayout {
                            id: recognitionPageContent
                            visible: root.page === 0 && recognition.checked
                            enabled: settingsStore.ready && !settingsStore.saving
                            property bool editingKey: false
                            Connections { target: root; function onFormGenerationChanged() { recognitionPageContent.editingKey = false } }
                            Card {
                                ColumnLayout {
                                    id: modelActions
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    readonly property var status: modelStore ? modelStore.state : ({})
                                    readonly property bool local: root.value("recognition.route") === "local"
                                    readonly property string selected: root.value("recognition.localModelId") || ""
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.preferredWidth: parent.width
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: 3
                                            Label { Layout.fillWidth: true; text: "识别模型"; color: root.ink }
                                            Hint {
                                                text: !modelActions.local ? "云端模型" : (modelActions.status.download === modelActions.selected) ? "正在下载" :
                                                      (modelActions.status.installed || []).includes(modelActions.selected) ? "已安装" :
                                                      (modelActions.status.recorded || []).includes(modelActions.selected) ? "需要重新下载" : "尚未安装"
                                            }
                                        }
                                        WorkbenchCombo {
                                            Accessible.name: "识别模型"
                                            Layout.preferredWidth: Math.min(170, root.width / 4)
                                            Layout.minimumWidth: 90
                                            readonly property string field: modelActions.local ? "recognition.localModelId" : root.value("recognition.route") === "cloudFile" ? "recognition.fileModelId" : "recognition.realtimeModelId"
                                            model: settingsStore.options[field] || []
                                            currentIndex: model.indexOf(root.value(field))
                                            onActivated: root.edit(field, model[currentIndex])
                                        }
                                        WorkbenchButton {
                                            objectName: "downloadModel"
                                            visible: modelActions.local && !(modelActions.status.installed || []).includes(modelActions.selected) && !modelActions.status.download
                                            text: "下载模型"
                                            enabled: !!modelActions.status.canInstall
                                            onClicked: modelStore.install(modelActions.selected)
                                        }
                                        WorkbenchButton {
                                            objectName: "cancelModel"
                                            visible: modelActions.local && !!modelActions.status.download
                                            text: "取消下载"
                                            onClicked: modelStore.cancel()
                                        }
                                        WorkbenchButton {
                                            objectName: "deleteModel"
                                            visible: modelActions.local && (modelActions.status.installed || []).includes(modelActions.selected) && !modelActions.status.download
                                            text: "删除模型"
                                            enabled: (modelActions.status.removable || []).includes(modelActions.selected)
                                            onClicked: modelStore.remove(modelActions.selected)
                                        }
                                    }
                                    ProgressBar {
                                        Layout.fillWidth: true
                                        visible: !!modelActions.status.download
                                        from: 0
                                        to: modelActions.status.total || 1
                                        value: modelActions.status.received || 0
                                    }
                                    Hint { Layout.fillWidth: true; visible: text.length > 0; text: modelActions.status.message || "" }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line; visible: !modelActions.local }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    visible: !modelActions.local
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 3
                                        Label { Layout.fillWidth: true; text: "OpenAI 密钥"; color: root.ink }
                                        Hint {
                                            Layout.fillWidth: true
                                            text: root.keyIntent === "clear" ? "保存后清除密钥" : root.keyIntent === "set" ? "已输入新密钥" : settingsStore.hasKey ? "已配置" : "未配置"
                                        }
                                    }
                                    WorkbenchButton {
                                        objectName: "editCloudKey"
                                        visible: !recognitionPageContent.editingKey
                                        text: root.keyIntent === "clear" ? "撤销清除" : settingsStore.hasKey ? "更改密钥" : "配置密钥"
                                        onClicked: {
                                            if (root.keyIntent === "clear") {
                                                root.keyIntent = "keep"
                                            } else {
                                                recognitionPageContent.editingKey = true
                                                secret.forceActiveFocus()
                                            }
                                        }
                                    }
                                }
                                Basic.TextField {
                                    id: secret
                                    objectName: "cloudKey"
                                    visible: !modelActions.local && recognitionPageContent.editingKey
                                    Layout.fillWidth: true
                                    echoMode: TextInput.Password
                                    placeholderText: "输入新密钥，保留原值请留空"
                                    placeholderTextColor: root.muted
                                    color: root.ink
                                    selectionColor: root.accent
                                    selectedTextColor: root.palette.highlightedText
                                    background: Rectangle {
                                        color: root.surface
                                        radius: 5
                                        border.color: secret.activeFocus ? root.accent : root.line
                                    }
                                    onTextEdited: root.keyIntent = text.length ? "set" : "keep"
                                    Connections { target: root; function onFormGenerationChanged() { secret.clear() } }
                                }
                                Flow {
                                    Layout.fillWidth: true
                                    visible: !modelActions.local && recognitionPageContent.editingKey
                                    spacing: 8
                                    WorkbenchButton {
                                        objectName: "cancelCloudKey"
                                        text: "取消"
                                        onClicked: {
                                            secret.clear()
                                            root.keyIntent = "keep"
                                            recognitionPageContent.editingKey = false
                                        }
                                    }
                                    WorkbenchButton {
                                        objectName: "clearCloudKey"
                                        visible: settingsStore.hasKey
                                        text: "清除密钥"
                                        onClicked: {
                                            secret.clear()
                                            root.keyIntent = "clear"
                                            recognitionPageContent.editingKey = false
                                        }
                                    }
                                }
                            }
                            Card {
                                id: segmentationCard
                                readonly property string prefix: "segmentation." + (root.value("recognition.route") || "local") + "."
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 3
                                        Label { Layout.fillWidth: true; text: "按语音停顿断句"; color: root.ink }
                                    }
                                    WorkbenchSwitch {
                                        id: vadSwitch
                                        Accessible.name: "按语音停顿断句"
                                        checked: root.value(segmentationCard.prefix + "vadEnabled") === true
                                        onClicked: root.edit(segmentationCard.prefix + "vadEnabled", checked)
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                NumberField { Layout.fillWidth: true; visible: vadSwitch.checked; title: "句末静音（毫秒）"; field: segmentationCard.prefix + "endSilenceMs"; minimum: 100; maximum: 2000 }
                                NumberField { Layout.fillWidth: true; visible: !vadSwitch.checked; title: "固定时窗（毫秒）"; field: segmentationCard.prefix + "fixedWindowMs"; minimum: 1000; maximum: 10000 }
                                Hint { Layout.fillWidth: true; visible: root.value("recognition.route") === "cloudRealtime"; text: "断句设置只改变语段提交时机，持续上传期间仍包含静音。" }
                            }
                        }
                        PreviewBackdrop {
                            id: stage
                            visible: root.page !== 4
                            Layout.fillWidth: true
                            property bool examples: false
                            readonly property bool hasCaption: (root.page === 0 || root.page === 1) && desktop.view.hasCaption === true
                            readonly property bool live: hasCaption && !examples
                            readonly property bool preview: true
                            readonly property var sample: styleEditor.sample
                            implicitHeight: live ? previewCaption.height + 86 : Math.max(166, examplesColumn.height + 83)
                            radius: 8
                            Rectangle {
                                anchors { top: parent.top; left: parent.left; topMargin: 12; leftMargin: 13 }
                                height: 25; width: previewTag.implicitWidth + 18; radius: 5; color: "#99122139"
                                RowLayout {
                                    id: previewTag
                                    anchors.centerIn: parent
                                    spacing: 7
                                    WorkbenchIcon { name: "eye"; color: "white"; size: 14 }
                                    Label { font.pixelSize: 12; color: "white"; text: root.page === 5 ? "对白预览" : "浮窗预览" }
                                }
                            }
                            WorkbenchButton {
                                visible: stage.hasCaption
                                anchors { right: parent.right; top: parent.top; margins: 7 }
                                text: stage.live ? "查看样例" : "实时字幕"
                                font.pixelSize: 12
                                onClicked: stage.examples = !stage.examples
                            }
                            CaptionSurface {
                                id: previewCaption
                                visible: stage.live
                                x: previewX; y: previewY; width: previewWidth
                                previewMinY: 40
                                previewAnchorTop: 69
                                height: Math.min(Math.max(90, desiredHeight), Math.max(176, root.height * 0.45))
                                preview: true
                                previewEditable: true
                                previewStyle: stage.sample
                            }
                            Rectangle {
                                visible: !stage.live
                                readonly property bool game: root.page === 5
                                anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: game ? 0 : 19 }
                                width: parent.width * (game ? 1 : 0.88)
                                height: examplesColumn.height + (game ? 46 : 32)
                                radius: 9
                                color: game ? "transparent" : stage.sample.background
                                Rectangle {
                                    anchors.fill: parent
                                    visible: parent.game
                                    radius: 9
                                    gradient: Gradient {
                                        GradientStop { position: 0; color: "#0010192a" }
                                        GradientStop { position: 0.33; color: "#aa101626" }
                                        GradientStop { position: 1; color: "#ea0c152a" }
                                    }
                                }
                                Rectangle {
                                    visible: parent.game
                                    width: 8; height: 8; rotation: 45; color: "#fcfaf1"
                                    anchors { bottom: parent.bottom; right: parent.right; bottomMargin: 12; rightMargin: parent.width * 0.04 }
                                }
                                Column {
                                    id: examplesColumn
                                    anchors.centerIn: parent
                                    width: parent.width - 18
                                    spacing: 4
                                    SampleText {
                                        id: mainSample
                                        objectName: "appearanceSample"
                                        text: "夕焼けが、海に溶けていく。"
                                        font: stage.sample.font
                                        TextMetrics { id: word; text: "夕焼け"; font: mainSample.font }
                                        Rectangle {
                                            id: wordMarker
                                            readonly property bool available: dictionaryPage.sample.lemma === "夕焼け"
                                            x: (parent.width - parent.contentWidth) / 2
                                            width: word.advanceWidth; height: word.height; color: "transparent"
                                            Row {
                                                visible: wordMarker.available && (root.value("display.lookupUnderline") ?? true)
                                                anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
                                                spacing: 2
                                                Repeater {
                                                    model: Math.floor(word.advanceWidth / 4)
                                                    Rectangle { width: 2; height: 2; color: mainSample.color; radius: 1 }
                                                }
                                            }
                                            HoverHandler { id: sampleHover }
                                        }
                                        WordTip {
                                            anchorItem: stage
                                            hit: {
                                                if (!sampleHover.hovered || !wordMarker.available || stage.live) return {}
                                                const point = wordMarker.mapToItem(stage, 0, wordMarker.height)
                                                return Object.assign({}, dictionaryPage.sample, {surface: "夕焼け", x: point.x, y: point.y})
                                            }
                                        }
                                    }
                                    SampleText {
                                        objectName: "secondaryAppearanceSample"
                                        text: "もう少し、ここにいよう。"
                                        font: stage.sample.secondaryFont
                                        visible: root.page !== 5
                                        opacity: 0.85
                                    }
                                }
                            }
                        }
                        HistoryPanel { visible: root.page === 1; limit: 50 }
                        StyleEditor {
                            id: styleEditor
                            form: root
                            voice: root.page !== 5
                            visible: root.page === 0 || root.page === 5
                            readonly property bool lowContrast: {
                                const foreground = root.value("display.foreground") || ""
                                const background = root.value("display.background") || ""
                                if (!/^#[0-9a-f]{6}$/i.test(foreground) || !/^#[0-9a-f]{6}$/i.test(background))
                                    return false
                                const rgb = color => [1, 3, 5].map(index => parseInt(color.slice(index, index + 2), 16) / 255)
                                const luminance = channels => channels.map(value =>
                                    value <= 0.04045 ? value / 12.92 : Math.pow((value + 0.055) / 1.055, 2.4))
                                    .reduce((sum, value, index) => sum + value * [0.2126, 0.7152, 0.0722][index], 0)
                                const alpha = root.value("display.backgroundOpacity") ?? 1
                                const textLuminance = luminance(rgb(foreground))
                                const bg = rgb(background)
                                const darkLuminance = luminance(bg.map(value => value * alpha))
                                const lightLuminance = luminance(bg.map(value => value * alpha + 1 - alpha))
                                const contrast = textLuminance >= lightLuminance
                                    ? (textLuminance + 0.05) / (lightLuminance + 0.05)
                                    : textLuminance <= darkLuminance
                                      ? (darkLuminance + 0.05) / (textLuminance + 0.05) : 1
                                return contrast < 4.5
                            }
                        }
                        Rectangle {
                            objectName: "contrastWarning"
                            Layout.fillWidth: true
                            visible: root.page === 0 && styleEditor.lowContrast
                            implicitHeight: contrastNotice.implicitHeight + 20
                            radius: 5
                            color: root.dark ? "#3c3220" : "#fcf2dc"
                            RowLayout {
                                id: contrastNotice
                                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 12; rightMargin: 12 }
                                WorkbenchIcon {
                                    name: "circle-alert"
                                    color: root.dark ? "#f3cb7c" : "#865916"
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    wrapMode: Text.WordWrap
                                    text: "文字对比度低"
                                    color: root.dark ? "#f3cb7c" : "#865916"
                                }
                                WorkbenchButton {
                                    flat: true
                                    text: "使用高对比配色"
                                    enabled: !settingsStore.saving
                                    objectName: "restoreContrast"
                                    onClicked: {
                                        root.edit("display.foreground", "#FFFFFF")
                                        root.edit("display.background", "#14201B")
                                        root.edit("display.backgroundOpacity", 0.96)
                                    }
                                }
                            }
                        }
                        ColumnLayout {
                            id: dictionaryPage
                            visible: root.page === 4; Layout.fillWidth: true; spacing: 16
                            enabled: settingsStore.ready && !settingsStore.saving
                            readonly property var sample: {
                                const revision = root.wordRevision
                                return desktop.dictionarySample()
                            }
                            Card {
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { font.pixelSize: 15; text: "词表"; color: root.ink; font.weight: Font.DemiBold; Layout.fillWidth: true }
                                    WorkbenchButton { visible: !!root.value("dictionary.csvPath"); text: "恢复随包词表"; flat: true; onClicked: root.edit("dictionary.csvPath", null) }
                                    WorkbenchButton { glyph: "folder-open"; text: "选择 CSV…"; onClicked: chooser.open() }
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 9
                                    WorkbenchIcon { name: "book-marked"; color: root.ink }
                                    Label {
                                        Layout.fillWidth: true
                                        text: root.value("dictionary.csvPath") || "随包词表"
                                        elide: Text.ElideMiddle; textFormat: Text.PlainText; color: root.ink
                                    }
                                }
                                Hint { Layout.fillWidth: true; visible: !!text; text: settingsStore.dictionaryMessage }
                                FileDialog { id: chooser; objectName: "vocabularyDialog"; title: "选择日语词表"; nameFilters: ["CSV (*.csv)"]; onAccepted: root.edit("dictionary.csvPath", settingsStore.localPath(selectedFile)) }
                            }
                            Card {
                                Label { font.pixelSize: 15; text: "查词显示"; color: root.ink; font.weight: Font.DemiBold }
                                GridLayout {
                                    Layout.fillWidth: true
                                    columns: root.width < 440 ? 1 : 2
                                    Layout.alignment: Qt.AlignLeft
                                    columnSpacing: 28
                                    WorkbenchSwitch {
                                        objectName: "lookupUnderline"
                                        text: "查词下划线"
                                        checked: root.value("display.lookupUnderline") ?? true
                                        onClicked: root.edit("display.lookupUnderline", checked)
                                    }
                                    NumberField {
                                        Layout.fillWidth: false
                                        title: "词卡字号"; unit: "pt"
                                        field: "display.lookupFontSizePt"; minimum: 8; maximum: 72
                                    }
                                }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: sampleContent.implicitHeight + 46
                                    radius: 8; color: root.palette.window
                                    ColumnLayout {
                                        id: sampleContent
                                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 23 }
                                        spacing: 12
                                        Label {
                                            visible: dictionaryPage.sample.lemma === "夕焼け"
                                            Layout.fillWidth: true
                                            id: dictionarySentence
                                            text: "夕焼けが、海に溶けていく。"
                                            font.family: "Yu Gothic UI"; font.pixelSize: 20; font.weight: Font.DemiBold
                                            color: root.ink; wrapMode: Text.Wrap
                                            TextMetrics { id: term; font: dictionarySentence.font; text: "夕焼け" }
                                            Row {
                                                anchors.bottom: parent.bottom
                                                visible: root.value("display.lookupUnderline") ?? true
                                                spacing: 2
                                                Repeater {
                                                    model: Math.floor(term.advanceWidth / 4)
                                                    Rectangle { width: 2; height: 2; color: root.accent; radius: 1 }
                                                }
                                            }
                                        }
                                        Rectangle {
                                            radius: 8; color: root.surface; border.color: root.line
                                            Layout.preferredWidth: Math.min(sampleContent.width, Math.max(210, sampleInfo.implicitWidth + 34))
                                            implicitHeight: sampleInfo.implicitHeight + 24
                                            ColumnLayout {
                                                id: sampleInfo
                                                anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 16; rightMargin: 16; topMargin: 12 }
                                                spacing: 5
                                                RowLayout {
                                                    spacing: 14
                                                    Layout.fillWidth: true
                                                    Label {
                                                        Layout.fillWidth: true; Layout.minimumWidth: 0
                                                        font: settingsStore.previewFont(["Yu Gothic UI"], root.value("display.lookupFontSizePt") || 12)
                                                        textFormat: Text.PlainText; color: root.ink
                                                        text: dictionaryPage.sample.lemma || "暂无词条"
                                                        wrapMode: Text.Wrap
                                                    }
                                                    Label {
                                                        objectName: "sampleReadingAndPos"
                                                        Layout.minimumWidth: 0
                                                        font.pixelSize: 14
                                                        wrapMode: Text.Wrap; color: root.ink
                                                        text: [dictionaryPage.sample.reading, dictionaryPage.sample.pos1].filter(value => !!value).join("  ·  ")
                                                        textFormat: Text.PlainText
                                                    }
                                                    Label {
                                                        objectName: "sampleLevelBadge"
                                                        visible: !!dictionaryPage.sample.level
                                                        text: dictionaryPage.sample.level || ""; color: root.accent; font.pixelSize: 12
                                                    }
                                                }
                                                Label {
                                                    Layout.fillWidth: true; Layout.minimumWidth: 0
                                                    objectName: "lookupAppearanceSample"
                                                    color: root.muted; wrapMode: Text.Wrap; textFormat: Text.PlainText
                                                    font: settingsStore.previewFont(["Microsoft YaHei UI"], root.value("display.lookupFontSizePt") || 12, 400, 0)
                                                    text: dictionaryPage.sample.definition || ""
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            WorkbenchButton {
                                id: csvDetails
                                visible: !!root.value("dictionary.csvPath") || !!settingsStore.dictionaryMessage
                                flat: true
                                checkable: true
                                text: checked ? "CSV 格式要求 ▴" : "CSV 格式要求 ▾"
                                Accessible.name: "CSV 格式要求"
                            }
                            Hint {
                                Layout.fillWidth: true
                                visible: csvDetails.visible && csvDetails.checked
                                text: "lemma_id,lemma,pronBase,definition,pos1"
                            }
                            Hint { Layout.fillWidth: true; visible: csvDetails.visible && csvDetails.checked; text: "可在末尾依次添加 reading（显示读音）和 level（N1–N5）。UTF-8，最多 16 MiB、20 万条。" }
                        }
                    }
                }
                CheckBox {
                    visible: settingsStore.needsRepair
                    checked: root.repairConfirmed
                    text: "使用当前表单修复并替换设置文件"
                    onClicked: root.repairConfirmed = checked
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: root.showSaveBar
                    Hint {
                        Layout.fillWidth: true
                        visible: !!text
                        text: root.problem
                        color: root.dark ? "#ffc39a" : "#943517"
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.hasChanges || settingsStore.needsRepair || settingsStore.saving
                        Item { Layout.fillWidth: true }
                        WorkbenchButton {
                            objectName: "discardSettings"
                            text: "取消全部更改"
                            enabled: root.hasChanges && !settingsStore.saving
                            onClicked: root.reset()
                        }
                        WorkbenchButton {
                            objectName: "saveSettings"
                            glyph: "check"
                            text: settingsStore.saving ? "正在保存…" : "保存全部更改"
                            highlighted: true
                            enabled: settingsStore.ready && !settingsStore.saving
                                     && (root.hasChanges || settingsStore.needsRepair)
                                     && (!settingsStore.needsRepair || root.repairConfirmed)
                            onClicked: root.saveAll()
                        }
                    }
                }
            }
        }
    }
}
