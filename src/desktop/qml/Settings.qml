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
    readonly property bool ocrMode: ocrController ? ocrController.ocrMode : false
    property var submittedEdits: ({})
    property bool submittedKey: false
    onOcrModeChanged: page = ocrMode ? 5 : 0
    readonly property bool compactNavigation: width <= 635
    readonly property int navigationWidth: compactNavigation ? 49 : width <= 780 ? 132 : 158
    readonly property int navigationPadding: compactNavigation ? 4 : width <= 780 ? 6 : 9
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
    function fieldPage(name) {
        if (name.indexOf("ocr.") === 0) return 5
        if (name.indexOf("dictionary.") === 0) return 4
        if (name.indexOf("display.") === 0) return 3
        return 2
    }
    function pageEdits() {
        const selected = ({})
        for (const name of Object.keys(edits))
            if ((!ocrMode && name.indexOf("ocr.") !== 0) ||
                (ocrMode && (fieldPage(name) === page || name === "display.theme"))) selected[name] = edits[name]
        return selected
    }
    function savePage() {
        submittedEdits = pageEdits()
        submittedKey = !ocrMode && keyIntent !== "keep"
        settingsStore.save(submittedEdits, submittedKey ? keyIntent : "keep", submittedKey ? secret.text : "", repairConfirmed)
    }
    function cancelPage() {
        const remaining = Object.assign({}, edits)
        for (const name of Object.keys(pageEdits())) delete remaining[name]
        edits = remaining
        if (!ocrMode) { keyIntent = "keep"; formGeneration++ }
    }
    Component.onCompleted: reset()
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
    readonly property bool hasChanges: hasPageChanges
    readonly property bool hasPageChanges: Object.keys(pageEdits()).length > 0 || (!ocrMode && keyIntent !== "keep")
    readonly property bool showSaveBar: page >= 2 || hasChanges
                                        || (settingsStore.message || "").indexOf("当前模式未记住") >= 0
                                        || settingsStore.needsRepair || settingsStore.saving
    onStoreReadyChanged: if (storeReady) reset()

    component RetryButton: Button {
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
        font.pixelSize: 28
        font.weight: Font.DemiBold
    }
    component Hint: Label {
        color: root.muted
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        font.pixelSize: 12
    }
    component UiIcon: Label {
        font.family: "Segoe Fluent Icons"
        font.pixelSize: 14
        color: root.muted
        Accessible.ignored: true
    }
    component PageButton: Button {
        id: pageButton
        required property int pageIndex
        required property string glyph
        Layout.fillWidth: true
        Layout.minimumHeight: 0
        Layout.preferredHeight: root.height < 370 ? 24 : 38
        flat: true
        leftPadding: root.compactNavigation ? 8 : 12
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
            Label {
                text: pageButton.glyph
                font.family: "Segoe MDL2 Assets"
                font.pixelSize: 16
                color: root.ink
                Layout.fillWidth: root.compactNavigation
                horizontalAlignment: root.compactNavigation ? Text.AlignHCenter : Text.AlignLeft
            }
            Label { visible: !root.compactNavigation; text: pageButton.text; font.pixelSize: 13; font.weight: root.page === pageButton.pageIndex ? Font.DemiBold : Font.Normal; color: root.ink; elide: Text.ElideRight; Layout.fillWidth: true }
        }
        Accessible.name: text
        onClicked: root.page = pageIndex
    }
    component Card: Rectangle {
        id: card
        readonly property int verticalPadding: root.page === 2 || root.page === 3 ? 12 : 15
        default property alias contents: body.data
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight + 2 * verticalPadding
        radius: 7
        color: root.surface
        border.color: root.line
        ColumnLayout { id: body; anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 15; rightMargin: 15; topMargin: card.verticalPadding }
            spacing: root.page === 2 || root.page === 3 ? 10 : 14 }
    }
    component Choice: RowLayout {
        required property string field
        required property string title
        property string description: ""
        property var names: []
        property var codes: settingsStore.options[field] || []
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 3
            Label { text: title; color: root.ink; Layout.fillWidth: true }
            Hint { text: description; visible: !!description; Layout.fillWidth: true }
        }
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
                implicitHeight: 44
                leftPadding: 15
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
                    spacing: 12
                    Label { text: historyButton.modelData.time || ""; color: root.muted; font.family: "Consolas"; font.pixelSize: 12; Layout.preferredWidth: 58 }
                    Label { text: historyButton.modelData.text; color: root.ink; font.family: "Yu Gothic UI"; font.pixelSize: 14; font.weight: Font.Medium; elide: Text.ElideRight; Layout.fillWidth: true }
                    Label { text: "最新"; visible: historyButton.index === 0; color: root.muted; font.pixelSize: 12 }
                    Label { text: "›"; color: root.muted; font.pixelSize: 18 }
                }
                onClicked: root.selectEntry(modelData)
            }
        }
    }
    component HistoryPanel: Rectangle {
        required property int limit
        Layout.fillWidth: true
        implicitHeight: historyRows.implicitHeight
        radius: 7
        color: root.surface
        border.color: root.line
        HistoryList { id: historyRows; width: parent.width; limit: parent.limit }
    }
    RowLayout {
        anchors.fill: parent
        spacing: 0
        ColumnLayout {
            Layout.minimumWidth: root.navigationWidth - 2 * root.navigationPadding
            Layout.preferredWidth: root.navigationWidth - 2 * root.navigationPadding
            Layout.maximumWidth: root.navigationWidth - 2 * root.navigationPadding
            Layout.fillHeight: true
            Layout.leftMargin: root.navigationPadding
            Layout.rightMargin: root.navigationPadding
            Layout.topMargin: root.height < 370 ? 4 : 16
            Layout.bottomMargin: root.height < 370 ? 4 : 10
            spacing: root.height < 370 ? 2 : 3
            RowLayout {
                Layout.fillWidth: true
                visible: !!ocrController
                spacing: 2
                Button { objectName: "voiceMode"; Layout.fillWidth: true; Layout.minimumWidth: 0; leftPadding: 2; rightPadding: 2; text: root.compactNavigation ? "语" : "语音"; Accessible.name: "语音模式"; highlighted: !root.ocrMode; onClicked: ocrController.setOcrMode(false) }
                Button { objectName: "ocrMode"; Layout.fillWidth: true; Layout.minimumWidth: 0; leftPadding: 2; rightPadding: 2; text: root.compactNavigation ? "图" : "OCR"; Accessible.name: "OCR 模式"; highlighted: root.ocrMode; onClicked: ocrController.setOcrMode(true) }
            }
            Label { visible: !root.compactNavigation && !root.ocrMode; text: "工作区"; color: root.muted; font.pixelSize: 12; font.weight: Font.DemiBold; Layout.leftMargin: 12; Layout.bottomMargin: 6 }
            PageButton { visible: !root.ocrMode; objectName: "livePage"; pageIndex: 0; glyph: "\ue7f0"; text: "实时字幕" }
            PageButton { visible: !root.ocrMode; objectName: "historyPage"; pageIndex: 1; glyph: "\ue81c"; text: "字幕历史" }
            Label { visible: !root.compactNavigation; text: "设置"; color: root.muted; font.pixelSize: 12; font.weight: Font.DemiBold; Layout.topMargin: 21; Layout.leftMargin: 12; Layout.bottomMargin: 6 }
            PageButton { visible: !root.ocrMode; objectName: "recognitionPage"; pageIndex: 2; glyph: "\ue9d9"; text: "语音识别" }
            PageButton { visible: !root.ocrMode; objectName: "appearancePage"; pageIndex: 3; glyph: "\ue8d2"; text: "字幕外观" }
            PageButton { visible: root.ocrMode; objectName: "ocrPage"; pageIndex: 5; glyph: "\ue722"; text: "窗口识别" }
            PageButton { objectName: "dictionaryPage"; pageIndex: 4; glyph: "\ue736"; text: "日语查词" }
            Item { Layout.fillHeight: true }
            Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
            Button {
                id: themeButton
                Layout.fillWidth: true
                Layout.preferredHeight: 38
                objectName: "themeChoice"
                Accessible.name: "界面主题"
                flat: true
                leftPadding: root.compactNavigation ? 8 : 12
                rightPadding: 8
                contentItem: RowLayout {
                    spacing: 9
                    Label {
                        text: "\ue793"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 16; color: root.ink
                        Layout.fillWidth: root.compactNavigation
                        horizontalAlignment: root.compactNavigation ? Text.AlignHCenter : Text.AlignLeft
                    }
                    Label { visible: !root.compactNavigation; text: "界面主题"; color: root.ink; font.pixelSize: 13; Layout.fillWidth: true }
                    UiIcon { visible: !root.compactNavigation; text: "\ue8cb"; font.pixelSize: 13 }
                }
                onClicked: themeMenu.open()
                Menu {
                    id: themeMenu
                    y: -height
                    MenuItem { text: "跟随系统"; checkable: true; checked: root.theme === "system"; onTriggered: root.edit("display.theme", "system") }
                    MenuItem { text: "浅色"; checkable: true; checked: root.theme === "light"; onTriggered: root.edit("display.theme", "light") }
                    MenuItem { text: "深色"; checkable: true; checked: root.theme === "dark"; onTriggered: root.edit("display.theme", "dark") }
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
            color: root.dark ? "#202623" : "#f8faf9"
            border.color: root.line
            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: root.compactNavigation ? 12 : root.width <= 780 ? 18 : Math.max(17, Math.min(32, root.width * 0.03))
                anchors.rightMargin: anchors.leftMargin + 8
                anchors.topMargin: root.compactNavigation ? 16 : root.width <= 780 ? 21 : 26
                anchors.bottomMargin: 32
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
                            Layout.bottomMargin: root.page === 0 ? -10 : -5
                            Heading {
                                text: ["实时字幕", "字幕历史", "语音识别", "字幕外观", "日语查词", "窗口识别"][root.page]
                            }
                            Rectangle {
                                visible: root.page === 0
                                readonly property string tone: desktop.view.tone || "gray"
                                color: tone === "green" ? (root.dark ? "#344a3c" : "#dcece1")
                                     : tone === "red" ? (root.dark ? "#503231" : "#fbe8e6")
                                     : tone === "amber" ? (root.dark ? "#51432c" : "#fff0d5")
                                     : (root.dark ? "#37413b" : "#e8eeea")
                                implicitWidth: statusContents.implicitWidth + 18
                                implicitHeight: 26
                                radius: height / 2
                                Row {
                                    id: statusContents
                                    anchors.centerIn: parent
                                    spacing: 6
                                    UiIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: parent.parent.tone === "green" ? "\ue9d9" : parent.parent.tone === "red" ? "\ue7ba" : parent.parent.tone === "amber" ? "\ue777" : "\ue769"
                                        color: statusText.color
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        id: statusText
                                        text: desktop.view.tone === "green" ? "识别中" : (desktop.view.indicator || "准备识别")
                                        color: parent.parent.tone === "red" ? (root.dark ? "#ffb4ad" : "#9d332b")
                                             : parent.parent.tone === "amber" ? (root.dark ? "#f2d19a" : "#865814")
                                             : parent.parent.tone === "green" ? root.accent : root.muted
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                    }
                                }
                            }
                            Item { Layout.fillWidth: true }
                            Button {
                                visible: root.page === 0
                                objectName: "desktopView"
                                highlighted: true
                                text: "桌面视图"
                                Layout.topMargin: 16
                                contentItem: RowLayout {
                                    spacing: 7
                                    UiIcon { text: "\ue8a7"; color: desktopButtonText.color }
                                    Label { id: desktopButtonText; text: "桌面视图"; color: root.dark ? "#132c20" : "#ffffff"; font.pixelSize: 13 }
                                }
                                onClicked: root.Window.window.showMinimized()
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 7
                            UiIcon { visible: root.page === 0; text: "\ue767"; font.pixelSize: 15 }
                            Hint {
                                Layout.fillWidth: true
                                text: [desktop.view.device || "默认播放设备", "本次运行 · 已保留 " + root.history.length + " 条定稿 · 上限 " + (root.value("display.historyLimit") || 10) + " 条", "设置识别方式、语言与断句。", "调整浮窗中的文字与背景。", root.ocrMode ? "设置日语查词。" : "在已定稿的日语字幕上悬停、聚焦或点选词语。", "本地识别横排日文对白。每次选窗后需重新框选。"][root.page]
                            }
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
                                        id: previewStage
                                        Layout.fillWidth: true
                                        readonly property int baseHeight: root.width <= 780 ? 246 : 264
                                        implicitHeight: Math.max(baseHeight, previewCaption.previewAnchorTop + previewCaption.height + 22)
                                        radius: 7
                                        Rectangle {
                                            anchors { top: parent.top; left: parent.left; margins: 14 }
                                            width: stageLabel.implicitWidth + 18; height: 26; radius: 5
                                            color: "#eaf2e9"; opacity: 0.94
                                            Row {
                                                id: stageLabel
                                                anchors.centerIn: parent
                                                spacing: 6
                                                UiIcon { text: "\ue8a7"; color: "#253930"; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
                                                Label { text: "浮窗预览"; color: "#253930"; font.pixelSize: 12 }
                                            }
                                        }
                                        CaptionSurface {
                                            id: previewCaption
                                            visible: desktop.view.visible
                                            x: previewX
                                            y: previewY
                                            width: previewWidth
                                            previewAnchorTop: previewStage.baseHeight - 122
                                            height: Math.min(Math.max(90, desiredHeight), Math.max(180, root.height * 0.55))
                                            preview: true
                                            previewEditable: true
                                        }
                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: Math.min(260, parent.width - 32)
                                            height: 112
                                            radius: 7
                                            visible: !desktop.view.visible
                                            color: root.dark ? "#e62d3832" : "#ebffffff"
                                            ColumnLayout {
                                                anchors.centerIn: parent
                                                spacing: 10
                                                Label { text: "浮窗已隐藏"; color: root.ink; font.weight: Font.DemiBold; Layout.alignment: Qt.AlignHCenter }
                                                Button {
                                                    text: "显示浮窗"
                                                    highlighted: true
                                                    Layout.alignment: Qt.AlignHCenter
                                                    onClicked: desktop.command(Commands.ToggleVisible)
                                                }
                                            }
                                        }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 14; Layout.rightMargin: 14
                                        Layout.topMargin: 8; Layout.bottomMargin: 8
                                        UiIcon {
                                            text: desktop.view.route === "本地" ? "\ue950" : desktop.view.route === "云端分段" ? "\ue898" : "\ue968"
                                            font.pixelSize: 14
                                        }
                                        Hint { text: [desktop.view.route, desktop.view.model].filter(s => s).join("  │  ") }
                                        Item { Layout.fillWidth: true }
                                        UiIcon { text: "\uf2b7"; font.pixelSize: 14 }
                                        Hint { text: desktop.view.language || "" }
                                    }
                                }
                            }
                            Rectangle {
                                id: stateNotice
                                readonly property var details: desktop.view.notice || ({})
                                readonly property bool error: details.error === true
                                visible: !!details.text
                                Layout.fillWidth: true
                                implicitHeight: noticeRow.implicitHeight + 20
                                radius: 5
                                color: error ? (root.dark ? "#503231" : "#fbe8e6")
                                             : (root.dark ? "#51432c" : "#fff0d5")
                                RowLayout {
                                    id: noticeRow
                                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
                                    spacing: 9
                                    UiIcon {
                                        text: stateNotice.error ? "\ue7ba" : "\ue946"
                                        color: stateNotice.error ? (root.dark ? "#ffb4ad" : "#9d332b")
                                                                 : (root.dark ? "#f2d19a" : "#865814")
                                        Layout.alignment: Qt.AlignTop
                                    }
                                    Label {
                                        text: stateNotice.details.text || ""
                                        color: stateNotice.error ? (root.dark ? "#ffb4ad" : "#9d332b")
                                                                 : (root.dark ? "#f2d19a" : "#865814")
                                        wrapMode: Text.WordWrap
                                        font.pixelSize: 13
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                    }
                                    Button {
                                        visible: !!stateNotice.details.action
                                        flat: true
                                        text: stateNotice.details.action || ""
                                        onClicked: root.page = stateNotice.details.page
                                    }
                                    RetryButton { objectName: "noticeRetry" }
                                }
                            }
                            RowLayout { Layout.fillWidth: true; Label { text: "最近定稿"; color: root.ink; font.pixelSize: 17; font.bold: true; Layout.fillWidth: true }
                                Button { flat: true; text: "查看全部 →"; onClicked: root.page = 1 } }
                            HistoryPanel { limit: 3 }
                        }
                        HistoryPanel { visible: root.page === 1; limit: 50 }
                        ColumnLayout {
                            id: recognitionPageContent
                            visible: root.page === 2; Layout.fillWidth: true; spacing: 14
                            enabled: settingsStore.ready && !settingsStore.saving
                            property bool editingKey: false
                            Connections { target: root; function onFormGenerationChanged() { recognitionPageContent.editingKey = false } }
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
                                            contentItem: Item {
                                                GridLayout {
                                                    anchors.centerIn: parent
                                                    columns: root.compactNavigation ? 1 : 2
                                                    columnSpacing: 8
                                                    rowSpacing: 1
                                                    Label {
                                                        text: ["\ue7f8", "\ue753", "\ue720"][routeButton.index]
                                                        font.family: "Segoe MDL2 Assets"
                                                        font.pixelSize: 16
                                                        color: routeButton.selected ? root.accent : root.ink
                                                        Layout.alignment: Qt.AlignHCenter
                                                    }
                                                    Label {
                                                        text: routeButton.text
                                                        color: routeButton.selected ? root.accent : root.ink
                                                        font.weight: routeButton.selected ? Font.DemiBold : Font.Normal
                                                    }
                                                }
                                            }
                                            onClicked: root.edit("recognition.route", route)
                                        }
                                    }
                                }
                            Rectangle {
                                id: cloudNotice
                                Layout.fillWidth: true
                                visible: root.value("recognition.route") !== "local"
                                implicitHeight: cloudNoticeContent.implicitHeight + 20
                                radius: 5
                                color: root.dark ? "#3c3220" : "#fcf2dc"
                                RowLayout {
                                    id: cloudNoticeContent
                                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
                                    spacing: 9
                                    UiIcon {
                                        text: "\ue946"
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
                                              + "可能包含其他应用的声音，可能产生费用。保存后，下次启动就绪时自动恢复发送。"
                                    }
                                }
                            }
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
                                        ComboBox {
                                            Accessible.name: "识别模型"
                                            Layout.preferredWidth: Math.min(170, root.width / 4)
                                            Layout.minimumWidth: 90
                                            readonly property string field: modelActions.local ? "recognition.localModelId" : root.value("recognition.route") === "cloudFile" ? "recognition.fileModelId" : "recognition.realtimeModelId"
                                            model: settingsStore.options[field] || []
                                            currentIndex: model.indexOf(root.value(field))
                                            onActivated: root.edit(field, model[currentIndex])
                                        }
                                        Button {
                                            objectName: "downloadModel"
                                            visible: modelActions.local && !(modelActions.status.installed || []).includes(modelActions.selected) && !modelActions.status.download
                                            text: "下载模型"
                                            enabled: !!modelActions.status.canInstall
                                            onClicked: modelStore.install(modelActions.selected)
                                        }
                                        Button {
                                            objectName: "cancelModel"
                                            visible: modelActions.local && !!modelActions.status.download
                                            text: "取消下载"
                                            onClicked: modelStore.cancel()
                                        }
                                        Button {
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
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                Choice {
                                    Layout.fillWidth: true; title: "识别语言"; description: "仅影响之后识别的字幕。"; field: "recognition.language"
                                    readonly property string route: root.value("recognition.route") || "local"
                                    readonly property var modelId: root.value(route === "cloudFile" ? "recognition.fileModelId" : "recognition.realtimeModelId")
                                    codes: route === "local" ? settingsStore.options[field] : (settingsStore.options.cloudLanguages[modelId] || [])
                                    names: codes.map(code => ({"ja":"日语", "en":"英语", "zh":"中文"}[code] || code))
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
                                    Button {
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
                                TextField {
                                    id: secret
                                    objectName: "cloudKey"
                                    visible: !modelActions.local && recognitionPageContent.editingKey
                                    Layout.fillWidth: true
                                    echoMode: TextInput.Password
                                    placeholderText: "输入新密钥，保留原值请留空"
                                    placeholderTextColor: root.muted
                                    onTextEdited: root.keyIntent = text.length ? "set" : "keep"
                                    Connections { target: root; function onFormGenerationChanged() { secret.clear() } }
                                }
                                Flow {
                                    Layout.fillWidth: true
                                    visible: !modelActions.local && recognitionPageContent.editingKey
                                    spacing: 8
                                    Button {
                                        objectName: "cancelCloudKey"
                                        text: "取消"
                                        onClicked: {
                                            secret.clear()
                                            root.keyIntent = "keep"
                                            recognitionPageContent.editingKey = false
                                        }
                                    }
                                    Button {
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
                                        Hint { Layout.fillWidth: true; text: vadSwitch.checked ? "使用本机语音活动检测" : "按固定时长提交语段" }
                                    }
                                    Switch {
                                        id: vadSwitch
                                        Accessible.name: "按语音停顿断句"
                                        checked: root.value(segmentationCard.prefix + "vadEnabled") === true
                                        onClicked: root.edit(segmentationCard.prefix + "vadEnabled", checked)
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                Button {
                                    id: advancedSegmentation
                                    flat: true
                                    checkable: true
                                    text: checked ? "断句参数 ▴" : "断句参数 ▾"
                                    Accessible.name: "断句参数"
                                }
                                NumberField { Layout.fillWidth: true; visible: advancedSegmentation.checked && vadSwitch.checked; title: "句末静音（毫秒）"; field: segmentationCard.prefix + "endSilenceMs"; minimum: 100; maximum: 2000 }
                                NumberField { Layout.fillWidth: true; visible: advancedSegmentation.checked && !vadSwitch.checked; title: "固定时窗（毫秒）"; field: segmentationCard.prefix + "fixedWindowMs"; minimum: 1000; maximum: 10000 }
                                Hint { Layout.fillWidth: true; visible: advancedSegmentation.checked && root.value("recognition.route") === "cloudRealtime"; text: "断句设置只改变语段提交时机，持续上传期间仍包含静音。" }
                            }
                        }
                        ColumnLayout {
                            id: appearancePage
                            visible: root.page === 3; Layout.fillWidth: true; spacing: 14
                            enabled: settingsStore.ready && !settingsStore.saving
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
                            PreviewBackdrop {
                                Layout.fillWidth: true
                                implicitHeight: Math.max(116, sampleContent.implicitHeight + 56)
                                radius: 7
                                Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: 17
                                    radius: 6
                                    color: /^#[0-9a-f]{6}$/i.test(root.value("display.background")) ? root.value("display.background") : desktop.view.background
                                    opacity: root.value("display.backgroundOpacity") ?? 1
                                }
                                Column {
                                    id: sampleContent
                                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 31; rightMargin: 31 }
                                    spacing: 4
                                    Label {
                                        text: "字幕预览"
                                        font.pixelSize: 11
                                        color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : desktop.view.foreground
                                        opacity: 0.85
                                    }
                                    Label {
                                        id: displaySample
                                        objectName: "appearanceSample"
                                        width: parent.width
                                        wrapMode: Text.WrapAnywhere
                                        text: "山の向こうに、朝の光が見える。"
                                        font: {
                                            const sampleFont = settingsStore.previewFont(root.value("display.fontFamilies") || [], root.value("display.fontSizePt") || desktop.view.fontSize)
                                            sampleFont.weight = Font.DemiBold
                                            return sampleFont
                                        }
                                        color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : desktop.view.foreground
                                    }
                                    Label {
                                        objectName: "secondaryAppearanceSample"
                                        width: parent.width
                                        wrapMode: Text.WrapAnywhere
                                        text: "次の字幕をここに表示します。"
                                        font: settingsStore.previewFont(root.value("display.fontFamilies") || [], root.value("display.secondaryFontSizePt") || 14)
                                        color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : desktop.view.foreground
                                    }
                                    Label {
                                        objectName: "lookupAppearanceSample"
                                        width: parent.width
                                        wrapMode: Text.WrapAnywhere
                                        text: "単語の説明をここに表示します。"
                                        font: settingsStore.previewFont(root.value("display.fontFamilies") || [], root.value("display.lookupFontSizePt") || 12)
                                        color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : desktop.view.foreground
                                    }
                                }
                            }
                            Rectangle {
                                objectName: "contrastWarning"
                                Layout.fillWidth: true
                                visible: appearancePage.lowContrast
                                implicitHeight: contrastNotice.implicitHeight + 20
                                radius: 5
                                color: root.dark ? "#3c3220" : "#fcf2dc"
                                RowLayout {
                                    id: contrastNotice
                                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 12; rightMargin: 12 }
                                    Label {
                                        text: "\ue946"
                                        font.family: "Segoe MDL2 Assets"
                                        color: root.dark ? "#f3cb7c" : "#865916"
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        wrapMode: Text.WordWrap
                                        text: "当前配色在部分桌面背景上难以辨认。"
                                        color: root.dark ? "#f3cb7c" : "#865916"
                                    }
                                    Button {
                                        flat: true
                                        text: "使用高对比配色"
                                        objectName: "restoreContrast"
                                        onClicked: {
                                            root.edit("display.foreground", "#FFFFFF")
                                            root.edit("display.background", "#14201B")
                                            root.edit("display.backgroundOpacity", 0.96)
                                        }
                                    }
                                }
                            }
                            Card {
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 3
                                        Label { Layout.fillWidth: true; text: "字体与回退顺序"; color: root.ink }
                                        Hint { Layout.fillWidth: true; text: "用逗号分隔，优先使用排在前面的字体。" }
                                    }
                                    TextField {
                                        id: fontNames
                                        Accessible.name: "字体与回退顺序"
                                        Layout.preferredWidth: Math.min(260, root.width / 3)
                                        text: (root.value("display.fontFamilies") || []).join(", ")
                                        onTextEdited: root.edit("display.fontFamilies", text.split(",").map(f => f.trim()).filter(f => f.length))
                                        Connections { target: root; function onFormGenerationChanged() { fontNames.text = (root.value("display.fontFamilies") || []).join(", ") } }
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "主字幕字号"; color: root.ink; Layout.fillWidth: true }
                                    Label { text: Math.round(root.value("display.fontSizePt")) + " pt"; color: root.ink }
                                    Slider {
                                        Accessible.name: "主字幕字号"
                                        Layout.preferredWidth: 126
                                        from: 8; to: 72
                                        value: root.value("display.fontSizePt") || 20
                                        onMoved: root.edit("display.fontSizePt", Math.round(value))
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "次字幕字号"; color: root.ink; Layout.fillWidth: true }
                                    Label { text: Math.round(root.value("display.secondaryFontSizePt")) + " pt"; color: root.ink }
                                    Slider {
                                        Accessible.name: "次字幕字号"
                                        Layout.preferredWidth: 126
                                        from: 8; to: 72
                                        value: root.value("display.secondaryFontSizePt") || 14
                                        onMoved: root.edit("display.secondaryFontSizePt", Math.round(value))
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "词典内容字号"; color: root.ink; Layout.fillWidth: true }
                                    Label { text: Math.round(root.value("display.lookupFontSizePt")) + " pt"; color: root.ink }
                                    Slider {
                                        Accessible.name: "词典内容字号"
                                        Layout.preferredWidth: 126
                                        from: 8; to: 72
                                        value: root.value("display.lookupFontSizePt") || 12
                                        onMoved: root.edit("display.lookupFontSizePt", Math.round(value))
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "文字颜色"; color: root.ink; Layout.fillWidth: true }
                                    TextField {
                                        Accessible.name: "文字颜色"
                                        Layout.preferredWidth: 105
                                        maximumLength: 7
                                        text: root.value("display.foreground") || ""
                                        onTextEdited: root.edit("display.foreground", text)
                                    }
                                    Button {
                                        Accessible.name: "选择文字颜色"
                                        Layout.preferredWidth: 44
                                        Layout.preferredHeight: 30
                                        onClicked: foregroundDialog.open()
                                        background: Rectangle { radius: 4; color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : root.surface; border.color: root.line }
                                    }
                                    ColorDialog {
                                        id: foregroundDialog
                                        objectName: "foregroundDialog"
                                        title: "文字颜色"
                                        selectedColor: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : "#ffffff"
                                        onAccepted: root.edit("display.foreground", selectedColor.toString())
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "背景颜色"; color: root.ink; Layout.fillWidth: true }
                                    TextField {
                                        Accessible.name: "背景颜色"
                                        Layout.preferredWidth: 105
                                        maximumLength: 7
                                        text: root.value("display.background") || ""
                                        onTextEdited: root.edit("display.background", text)
                                    }
                                    Button {
                                        Accessible.name: "选择背景颜色"
                                        Layout.preferredWidth: 44
                                        Layout.preferredHeight: 30
                                        onClicked: backgroundDialog.open()
                                        background: Rectangle { radius: 4; color: /^#[0-9a-f]{6}$/i.test(root.value("display.background")) ? root.value("display.background") : root.surface; border.color: root.line }
                                    }
                                    ColorDialog {
                                        id: backgroundDialog
                                        title: "背景颜色"
                                        selectedColor: /^#[0-9a-f]{6}$/i.test(root.value("display.background")) ? root.value("display.background") : "#000000"
                                        onAccepted: root.edit("display.background", selectedColor.toString())
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; height: 1; color: root.line }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "背景不透明度"; color: root.ink; Layout.fillWidth: true }
                                    Label { text: Math.round((root.value("display.backgroundOpacity") ?? 1) * 100) + " %"; color: root.ink }
                                    Slider {
                                        Accessible.name: "背景不透明度"
                                        Layout.preferredWidth: 126
                                        from: 0; to: 100
                                        value: (root.value("display.backgroundOpacity") ?? 1) * 100
                                        onMoved: root.edit("display.backgroundOpacity", Math.round(value) / 100)
                                    }
                                }
                            }
                            Card {
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 3
                                        Label { Layout.fillWidth: true; text: "保留定稿条数"; color: root.ink }
                                        Hint { Layout.fillWidth: true; text: "1–50 条。缩小上限将在下一条定稿时生效。" }
                                    }
                                    SpinBox {
                                        Accessible.name: "保留定稿条数"
                                        editable: true; from: 1; to: 50
                                        value: root.value("display.historyLimit") || 10
                                        onValueModified: root.edit("display.historyLimit", value)
                                    }
                                    Label { text: "条"; color: root.ink }
                                }
                            }
                        }
                        ColumnLayout {
                            id: dictionaryPage
                            visible: root.page === 4; Layout.fillWidth: true; spacing: 14
                            enabled: settingsStore.ready && !settingsStore.saving
                            readonly property var sample: {
                                const revision = root.wordRevision
                                return desktop.dictionarySample()
                            }
                            Label { text: "当前词表"; color: root.ink; font.bold: true }
                            Card {
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 3
                                        Label { Layout.fillWidth: true; text: root.value("dictionary.csvPath") || "随包词表"; color: root.ink; elide: Text.ElideMiddle }
                                        Hint { Layout.fillWidth: true; text: settingsStore.dictionaryMessage || (root.value("dictionary.csvPath") ? "本地 CSV · 自定义词表" : "随应用提供的日语词表") }
                                    }
                                    Button {
                                        visible: root.width >= 700
                                        text: "选择 CSV…"
                                        contentItem: Row {
                                            spacing: 6
                                            Label { text: "\ue8b7"; font.family: "Segoe MDL2 Assets"; color: root.ink }
                                            Label { text: "选择 CSV…"; color: root.ink }
                                        }
                                        onClicked: chooser.open()
                                    }
                                    Button { visible: root.width >= 700; text: "恢复随包词表"; opacity: enabled ? 1 : 0.45; enabled: !!root.value("dictionary.csvPath"); onClicked: root.edit("dictionary.csvPath", null) }
                                }
                                Flow {
                                    Layout.fillWidth: true
                                    visible: root.width < 700
                                    spacing: 8
                                    Button {
                                        text: "选择 CSV…"
                                        contentItem: Row {
                                            spacing: 6
                                            Label { text: "\ue8b7"; font.family: "Segoe MDL2 Assets"; color: root.ink }
                                            Label { text: "选择 CSV…"; color: root.ink }
                                        }
                                        onClicked: chooser.open()
                                    }
                                    Button { text: "恢复随包词表"; opacity: enabled ? 1 : 0.45; enabled: !!root.value("dictionary.csvPath"); onClicked: root.edit("dictionary.csvPath", null) }
                                }
                                FileDialog { id: chooser; objectName: "vocabularyDialog"; title: "选择日语词表"; nameFilters: ["CSV (*.csv)"]; onAccepted: root.edit("dictionary.csvPath", settingsStore.localPath(selectedFile)) }
                            }
                            Label { text: "词条预览"; color: root.ink; font.bold: true }
                            Card {
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: parent.width
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 3
                                        Row {
                                            spacing: 12
                                            Label {
                                                id: sampleLemma
                                                color: root.ink
                                                font.pixelSize: 20
                                                font.weight: Font.DemiBold
                                                text: dictionaryPage.sample.lemma || "暂无词条"
                                            }
                                            Label {
                                                objectName: "sampleReadingAndPos"
                                                anchors.baseline: sampleLemma.baseline
                                                color: root.ink
                                                text: [dictionaryPage.sample.reading, dictionaryPage.sample.pos1]
                                                    .filter(value => !!value).join("  ·  ")
                                                textFormat: Text.PlainText
                                            }
                                        }
                                        Hint {
                                            Layout.fillWidth: true
                                            text: dictionaryPage.sample.definition || ""
                                        }
                                    }
                                    Rectangle {
                                        objectName: "sampleLevelBadge"
                                        visible: !!dictionaryPage.sample.level
                                        implicitWidth: levelText.implicitWidth + 14
                                        implicitHeight: 24
                                        radius: 12
                                        color: root.dark ? "#344a3c" : "#dcece1"
                                        Label { id: levelText; anchors.centerIn: parent; text: dictionaryPage.sample.level || ""; color: root.accent; font.pixelSize: 12 }
                                    }
                                }
                                Hint {
                                    visible: root.edits["dictionary.csvPath"] !== undefined
                                    text: "保存后更新词条预览。"
                                }
                            }
                            Card {
                                Button {
                                    id: csvDetails
                                    flat: true
                                    checkable: true
                                    text: checked ? "CSV 格式要求 ▴" : "CSV 格式要求 ▾"
                                    Accessible.name: "CSV 格式要求"
                                }
                                Hint {
                                    Layout.fillWidth: true
                                    visible: csvDetails.checked
                                    text: "lemma_id,lemma,pronBase,definition,pos1\n旧格式也支持 id,pronBase,lemma,definition。"
                                }
                                Hint { Layout.fillWidth: true; visible: csvDetails.checked; text: "两种格式都可添加 level 尾列，填 N1–N5 或留空。读音统一显示为平假名。使用 UTF-8 编码，文件上限 16 MiB，最多 20 万条。重新选择文件并保存即可重载。" }
                            }
                        }
                        ColumnLayout {
                            visible: root.page === 5 && root.ocrMode
                            Layout.fillWidth: true
                            spacing: 14
                            Card {
                                Label { text: "游戏窗口"; color: root.ink; font.weight: Font.DemiBold }
                                RowLayout {
                                    Layout.fillWidth: true
                                    ComboBox {
                                        objectName: "ocrWindows"
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        displayText: currentIndex < 0 ? "选择游戏窗口" : currentText
                                        model: ocrController ? ocrController.windows : []
                                        currentIndex: ocrController ? ocrController.selected : -1
                                        onActivated: if (ocrController) ocrController.selectWindow(currentIndex)
                                        Accessible.name: "选择游戏窗口"
                                    }
                                    Button { objectName: "refreshOcrWindows"; text: "刷新"; onClicked: if (ocrController) ocrController.refreshWindows() }
                                }
                                RowLayout {
                                    Button { objectName: "calibrateOcr"; text: "框选对白"; enabled: !!ocrController && ocrController.selected >= 0; onClicked: ocrController.calibrate() }
                                    Button { objectName: "pauseOcr"; text: ocrController && ocrController.paused ? "继续识别" : "暂停识别"; enabled: !!ocrController && ocrController.calibrated; onClicked: ocrController.togglePause() }
                                }
                                Hint { Layout.fillWidth: true; text: ocrController ? ocrController.status : "请选择窗口" }
                                Hint {
                                    Layout.fillWidth: true
                                    text: ocrController && ocrController.calibrated
                                          ? "点浮窗空白处切换原画，再点恢复。右键打开菜单。请用键盘或在框外点击推进游戏。"
                                          : "点击「框选对白」，在游戏中拖出一个矩形，只框正文。右键取消。"
                                }
                            }
                            Card {
                                Label { text: "文字样式"; color: root.ink; font.weight: Font.DemiBold }
                                Hint { Layout.fillWidth: true; text: "字体按顺序回退，字号为磅值。颜色格式为 #RRGGBB。" }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "字体"; color: root.ink }
                                    TextField {
                                        objectName: "ocrFontFamilies"
                                        Layout.fillWidth: true
                                        text: (root.value("ocr.fontFamilies") || []).join(", ")
                                        onTextEdited: root.edit("ocr.fontFamilies", text.split(",").map(f => f.trim()).filter(f => f.length))
                                    }
                                }
                                NumberField { Layout.fillWidth: true; title: "字号"; field: "ocr.fontSizePt"; minimum: 8; maximum: 72 }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: "文字颜色"; color: root.ink }
                                    TextField { objectName: "ocrForeground"; Accessible.name: "OCR 文字颜色"; Layout.fillWidth: true; maximumLength: 7; text: root.value("ocr.foreground") || ""; onTextEdited: root.edit("ocr.foreground", text) }
                                    Button {
                                        Accessible.name: "选择 OCR 文字颜色"
                                        Layout.preferredWidth: 44
                                        Layout.preferredHeight: 30
                                        onClicked: ocrForegroundDialog.open()
                                        background: Rectangle { radius: 4; color: /^#[0-9a-f]{6}$/i.test(root.value("ocr.foreground")) ? root.value("ocr.foreground") : root.surface; border.color: root.line }
                                    }
                                    ColorDialog {
                                        id: ocrForegroundDialog
                                        objectName: "ocrForegroundDialog"
                                        title: "OCR 文字颜色"
                                        selectedColor: /^#[0-9a-f]{6}$/i.test(root.value("ocr.foreground")) ? root.value("ocr.foreground") : "#ffffff"
                                        onAccepted: root.edit("ocr.foreground", selectedColor.toString())
                                    }
                                }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: ocrPreview.implicitHeight + 24
                                    radius: 6
                                    color: "#28313b"
                                    Text {
                                        id: ocrPreview
                                        anchors.centerIn: parent
                                        width: parent.width - 28
                                        text: "山の向こうに、朝の光が見える。"
                                        elide: Text.ElideRight
                                        color: /^#[0-9a-f]{6}$/i.test(root.value("ocr.foreground")) ? root.value("ocr.foreground") : "#ffffff"
                                        style: Text.Outline
                                        styleColor: color.hslLightness > 0.61 ? "#161226" : "#ffffff"
                                        font: {
                                            const sample = settingsStore.previewFont(root.value("ocr.fontFamilies") || [], root.value("ocr.fontSizePt") || 20)
                                            sample.weight = Font.Bold
                                            return sample
                                        }
                                    }
                                }
                            }
                        }
                        CheckBox {
                            visible: settingsStore.needsRepair
                            checked: root.repairConfirmed
                            text: "使用当前表单修复并替换设置文件"
                            onClicked: root.repairConfirmed = checked
                        }
                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; visible: root.showSaveBar; color: root.line }
                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.showSaveBar
                            Hint {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: root.hasChanges && (!settingsStore.message || settingsStore.message === "已保存") && !settingsStore.saving
                                      ? "有未保存的更改"
                                      : settingsStore.message || (settingsStore.saving ? "正在保存…" : settingsStore.needsRepair ? "设置需要修复" : "设置已保存")
                            }
                            Button { text: "取消更改"; opacity: enabled ? 1 : 0.45; enabled: root.hasPageChanges && !settingsStore.saving; onClicked: root.cancelPage() }
                            RetryButton {
                                objectName: "retryRecognition"
                                visible: root.page === 2 && desktop.view.canRetryRecognition === true
                            }
                            Button {
                                objectName: "saveSettings"
                                text: "保存设置"
                                opacity: enabled ? 1 : 0.45
                                highlighted: true
                                enabled: settingsStore.ready && !settingsStore.saving
                                         && (root.hasPageChanges || settingsStore.needsRepair)
                                         && (!settingsStore.needsRepair || root.repairConfirmed)
                                onClicked: root.savePage()
                            }
                        }
                    }
                }
            }
        }
    }
}
