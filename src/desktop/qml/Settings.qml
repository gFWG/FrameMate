import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

Pane {
    id: root
    property var base: ({})
    property var edits: ({})
    property string keyIntent: "keep"
    property bool repairConfirmed: false
    property int formGeneration: 0

    function reset() {
        base = settingsStore.values
        edits = ({})
        keyIntent = "keep"
        repairConfirmed = false
        formGeneration++
    }
    function value(name) {
        return edits[name] !== undefined ? edits[name] : base[name]
    }
    function edit(name, v) {
        const delta = Object.assign({}, edits)
        if (name !== "dictionary.csvPath" && JSON.stringify(v) === JSON.stringify(base[name]))
            delete delta[name]
        else
            delta[name] = v
        edits = delta
    }
    Component.onCompleted: reset()
    Connections {
        target: root.Window.window
        function onVisibleChanged() { root.reset() }
    }
    Connections {
        target: settingsStore
        function onSaved() { root.reset() }
    }
    property bool storeReady: settingsStore.ready
    onStoreReadyChanged: if (storeReady) reset()

    component Choice : RowLayout {
        required property string field
        required property string title
        property var names: []
        property var codes: settingsStore.options[field] || []
        Label { text: title; Layout.preferredWidth: 110 }
        ComboBox {
            Accessible.name: title
            Layout.fillWidth: true
            model: names.length ? names : codes
            currentIndex: codes.indexOf(root.value(field))
            onActivated: root.edit(field,codes[currentIndex])
        }
    }
    component NumberField : RowLayout {
        required property string field
        required property string title
        required property int minimum
        required property int maximum
        property int scale: 1
        Label { text: title; Layout.preferredWidth: 200 }
        SpinBox {
            Accessible.name: title
            editable: true
            from: minimum
            to: maximum
            value: Math.round((root.value(field) || 0)*scale)
            onValueModified: root.edit(field,value/scale)
        }
    }
    component ColorField : RowLayout {
        required property string field
        required property string title
        Label { text: title; Layout.preferredWidth: 110 }
        TextField {
            Accessible.name: title
            Layout.fillWidth: true
            text: root.value(field) || ""
            maximumLength: 7
            onTextEdited: root.edit(field,text)
        }
    }
    ColumnLayout {
        anchors.fill: parent
        TabBar {
            id: tabs
            Layout.fillWidth: true
            TabButton { text: "转录" }
            TabButton { text: "查词" }
            TabButton { text: "显示" }
        }
        ScrollView {
            id: scroll
            Layout.fillHeight: true
            Layout.fillWidth: true
            contentWidth: availableWidth
            ColumnLayout {
                width: scroll.availableWidth
                enabled: settingsStore.ready && !settingsStore.saving
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: tabs.currentIndex === 0
                    Choice { Layout.fillWidth: true; title: "识别方式"; field: "recognition.route"; names: ["本地","云端分段","云端实时"] }
                    Choice { Layout.fillWidth: true; visible: root.value("recognition.route")==="local"; title: "本地模型"; field: "recognition.localModelId" }
                    ColumnLayout {
                        id: modelActions
                        visible: !!modelStore && root.value("recognition.route")==="local"
                        readonly property var status: modelStore ? modelStore.state : ({})
                        readonly property string selected: root.value("recognition.localModelId") || ""
                        Label {
                            text: (modelActions.status.installed || []).includes(modelActions.selected) ? "已安装" :
                                  (modelActions.status.recorded || []).includes(modelActions.selected) ? "需要重新下载" : "待下载"
                        }
                        RowLayout {
                            Button {
                                objectName: "downloadModel"
                                text: "下载模型"
                                enabled: !!modelActions.status.canInstall
                                onClicked: modelStore.install(modelActions.selected)
                            }
                            Button {
                                objectName: "cancelModel"
                                text: "取消下载"
                                enabled: !!modelActions.status.download
                                onClicked: modelStore.cancel()
                            }
                            Button {
                                objectName: "deleteModel"
                                text: "删除模型"
                                enabled: (modelActions.status.removable || []).includes(modelActions.selected)
                                onClicked: modelStore.remove(modelActions.selected)
                            }
                        }
                        Label {
                            text: modelActions.status.download ? modelActions.status.download + " · " +
                                  modelActions.status.received + " / " + modelActions.status.total + " 字节" :
                                  (modelActions.status.message || "")
                        }
                    }
                    Choice { Layout.fillWidth: true; visible: root.value("recognition.route")==="cloudFile"; title: "分段模型"; field: "recognition.fileModelId" }
                    Choice { Layout.fillWidth: true; visible: root.value("recognition.route")==="cloudRealtime"; title: "实时模型"; field: "recognition.realtimeModelId" }
                    Choice {
                        Layout.fillWidth: true; title: "识别语言"; field: "recognition.language"
                        readonly property string route: root.value("recognition.route") || "local"
                        readonly property var modelId: root.value(route === "cloudFile" ? "recognition.fileModelId" : "recognition.realtimeModelId")
                        codes: route === "local" ? settingsStore.options[field] : (settingsStore.options.cloudLanguages[modelId] || [])
                        names: codes.map(code => ({"ja":"日语", "en":"英语", "zh":"中文"}[code] || code))
                    }
                    CheckBox {
                        text: "按语音停顿断句（本机 VAD）"
                        checked: root.value("segmentation.vadEnabled") === true
                        onClicked: root.edit("segmentation.vadEnabled",checked)
                    }
                    NumberField { visible: root.value("segmentation.vadEnabled") === true; title: "句末静音（毫秒）"; field: "segmentation.endSilenceMs"; minimum: 100; maximum: 2000 }
                    NumberField { visible: root.value("segmentation.vadEnabled") === false; title: "固定时窗（毫秒）"; field: "segmentation.fixedWindowMs"; minimum: 1000; maximum: 10000 }
                    Label { text: "OpenAI 密钥 · " + (settingsStore.hasKey ? "已配置" : "未配置") }
                    TextField {
                        id: secret
                        Layout.fillWidth: true
                        echoMode: TextInput.Password
                        placeholderText: "输入新密钥，保留原值请留空"
                        onTextEdited: root.keyIntent = text.length ? "set" : "keep"
                        Connections { target: root; function onFormGenerationChanged() { secret.clear() } }
                    }
                    Button {
                        text: root.keyIntent === "clear" ? "撤销本次清除" : "清除密钥"
                        onClicked: {
                            secret.clear()
                            root.keyIntent = root.keyIntent === "clear" ? "keep" : "clear"
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: tabs.currentIndex === 1
                    Label { text: "日语词表" }
                    Label {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        wrapMode: Text.WrapAnywhere
                        textFormat: Text.PlainText
                        text: settingsStore.dictionaryMessage
                    }
                    Label { Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; text: root.value("dictionary.csvPath") || "随包词表" }
                    RowLayout {
                        Button { text: "选择 CSV…"; onClicked: chooser.open() }
                        Button { text: "恢复随包词表"; onClicked: root.edit("dictionary.csvPath",null) }
                    }
                    FileDialog {
                        id: chooser
                        title: "选择日语词表"
                        nameFilters: ["CSV (*.csv)"]
                        onAccepted: root.edit("dictionary.csvPath",settingsStore.localPath(selectedFile))
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: tabs.currentIndex === 2
                    Label { text: "字体与回退顺序（逗号分隔）" }
                    TextField {
                        Layout.fillWidth: true
                        id: fontNames
                        text: (root.base["display.fontFamilies"] || []).join(", ")
                        onTextEdited: root.edit("display.fontFamilies",text.split(",").map(f => f.trim()).filter(f => f.length))
                        Connections { target: root; function onFormGenerationChanged() { fontNames.text=(root.base["display.fontFamilies"] || []).join(", ") } }
                    }
                    NumberField { title: "字号（pt）"; field: "display.fontSizePt"; minimum: 8; maximum: 72 }
                    ColorField { Layout.fillWidth: true; title: "文字色"; field: "display.foreground" }
                    ColorField { Layout.fillWidth: true; title: "背景色"; field: "display.background" }
                    NumberField { title: "背景不透明度（%）"; field: "display.backgroundOpacity"; minimum: 0; maximum: 100; scale: 100 }
                    NumberField { title: "保留定稿条数"; field: "display.historyLimit"; minimum: 1; maximum: 50 }
                    Item {
                        Layout.fillWidth: true
                        implicitHeight: sample.implicitHeight + 24
                        Rectangle { anchors.fill: parent; color: /^#[0-9a-f]{6}$/i.test(root.value("display.background")) ? root.value("display.background") : "#000000"; opacity: root.value("display.backgroundOpacity") || 0 }
                        Label {
                            id: sample
                            anchors.centerIn: parent
                            text: "字幕の表示サンプル"
                            font: settingsStore.previewFont(root.value("display.fontFamilies") || [],root.value("display.fontSizePt") || 16)
                            color: /^#[0-9a-f]{6}$/i.test(root.value("display.foreground")) ? root.value("display.foreground") : "#ffffff"
                        }
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            visible: root.value("recognition.route") === "cloudFile" || root.value("recognition.route") === "cloudRealtime"
            text: {
                const live = root.value("recognition.route")==="cloudRealtime"
                const model = root.value(live ? "recognition.realtimeModelId" : "recognition.fileModelId")
                return (live ? "云端实时" : "云端分段") + " · " + model + " · " + root.value("recognition.language")
                    + "。将向 OpenAI 发送默认播放设备的混音，可能产生费用。"
                    + (live ? "两种断句方式都会持续上传，包括停顿和静音帧。本机 VAD 只决定提交时机。" : "")
            }
        }
        Label { Layout.fillWidth: true; wrapMode: Text.WordWrap; text: settingsStore.message }
        CheckBox {
            visible: settingsStore.needsRepair
            checked: root.repairConfirmed
            text: "使用当前表单修复并替换设置文件"
            onClicked: root.repairConfirmed=checked
        }
        RowLayout {
            Item { Layout.fillWidth: true }
            Button { text: "取消"; onClicked: { root.reset(); root.Window.window.hide() } }
            Button {
                objectName: "saveSettings"
                text: "保存"
                enabled: settingsStore.ready && !settingsStore.saving && (!settingsStore.needsRepair || root.repairConfirmed)
                onClicked: settingsStore.save(root.edits,root.keyIntent,secret.text,root.repairConfirmed)
            }
        }
    }
}
