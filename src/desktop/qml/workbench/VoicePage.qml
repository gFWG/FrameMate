pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: page
    objectName: "voiceContent"
    required property WorkbenchViewModel vm
    readonly property bool local: vm.route === "local"
    property bool editingKey: false
    spacing: 0

    component Notice: Label {
        Layout.fillWidth: true
        Layout.topMargin: WorkbenchMetrics.gap
        visible: text.length > 0
        textFormat: Text.PlainText
        font.pixelSize: 13
        wrapMode: Text.Wrap
        color: WorkbenchTheme.warning
        padding: 10
        background: Rectangle { color: WorkbenchTheme.warningBackground; radius: WorkbenchMetrics.controlRadius }
    }
    PageHeading {
        title: "语音字幕"
        status: page.vm.voiceStatus
        active: page.vm.voiceVisible && page.vm.tone === "green"
        glyph: "volume-2"
        description: page.vm.device || "默认播放设备"
        WorkbenchButton {
            objectName: "retryRecognition"
            visible: page.vm.canRetryRecognition
            text: "重试"
            enabled: page.vm.ready && !page.vm.saving
            Accessible.description: "使用已保存的识别设置重新连接"
            ToolTip.visible: hovered
            ToolTip.text: Accessible.description
            ToolTip.delay: 600
            onClicked: page.vm.retry()
        }
        WorkbenchButton {
            objectName: "voiceAction"
            glyph: page.vm.voiceVisible ? "square" : "play"
            text: page.vm.voiceVisible ? "停止" : page.vm.ocrMode ? "切换到语音" : "开始"
            highlighted: true
            enabled: page.vm.canStart && (page.vm.voiceVisible || !page.vm.routeEdited)
            onClicked: page.vm.toggleVoice()
        }
    }
    Notice { text: page.vm.voiceVisible ? page.vm.notice : "" }

    WorkbenchHeading { title: "识别设置" }
    SettingsGroup {
        enabled: page.vm.ready && !page.vm.saving
        SettingsRow {
            first: true
            title: "识别方式"
            glyph: "audio-lines"
            WorkbenchCombo {
                objectName: "recognitionRoute"
                Accessible.name: "识别方式"
                Layout.preferredWidth: 178
                model: page.vm.routes.map(code => ({"local":"本地识别", "cloudFile":"云端分段", "cloudRealtime":"云端实时"}[code] || code))
                currentIndex: page.vm.routes.indexOf(page.vm.route)
                onActivated: page.vm.route = page.vm.routes[currentIndex]
            }
        }
        SettingsRow {
            title: "识别语言"
            glyph: "type"
            WorkbenchCombo {
                objectName: "recognitionLanguage"
                Accessible.name: "识别语言"
                Layout.preferredWidth: 178
                model: page.vm.languages.map(code => ({"ja":"日语", "en":"英语", "zh":"中文"}[code] || code))
                currentIndex: page.vm.languages.indexOf(page.vm.language)
                onActivated: page.vm.language = page.vm.languages[currentIndex]
            }
        }
        SettingsRow {
            id: modelRow
            readonly property bool showInstalled: page.local && page.vm.installed &&
                (width >= 500 || !page.vm.removable && !page.vm.download)
            title: page.local ? "本地模型" : "云端模型"
            glyph: "folder-open"
            description: !page.local || showInstalled ? "" : page.vm.download === page.vm.modelId ? "正在下载" :
                page.vm.installed ? "已安装" : page.vm.recorded ? "需要重新下载" : "尚未安装"
            WorkbenchButton {
                objectName: "downloadModel"
                visible: page.local && !page.vm.installed && !page.vm.download
                enabled: page.vm.canInstall
                text: "下载模型"
                flat: true
                onClicked: page.vm.installModel()
            }
            WorkbenchButton {
                objectName: "cancelModel"
                visible: page.local && !!page.vm.download
                text: "取消下载"
                flat: true
                onClicked: page.vm.cancelDownload()
            }
            WorkbenchButton {
                objectName: "deleteModel"
                visible: page.local && page.vm.installed && page.vm.removable && !page.vm.download
                enabled: page.vm.removable
                text: "删除模型"
                flat: true
                onClicked: page.vm.removeModel()
            }
            Label {
                visible: modelRow.showInstalled
                text: "已安装"
                color: WorkbenchTheme.accentInk
                font.pixelSize: WorkbenchMetrics.hintSize
                leftPadding: 19
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14; height: 14; radius: 7
                    border.color: WorkbenchTheme.accentInk
                    color: "transparent"
                    WorkbenchIcon {
                        anchors.centerIn: parent
                        name: "check"
                        size: 10
                        color: WorkbenchTheme.accentInk
                    }
                }
            }
            WorkbenchCombo {
                objectName: "recognitionModel"
                Accessible.name: "识别模型"
                Layout.preferredWidth: 178
                Layout.minimumWidth: page.local ? 110 : 170
                model: page.vm.modelIds
                currentIndex: page.vm.modelIds.indexOf(page.vm.modelId)
                onActivated: page.vm.modelId = currentText
            }
        }
        ProgressBar {
            Layout.fillWidth: true
            Layout.margins: WorkbenchMetrics.gap
            visible: !!page.vm.download
            Accessible.name: "下载进度"
            value: page.vm.downloadProgress
        }
        Label {
            visible: !!text
            Layout.fillWidth: true
            Layout.leftMargin: WorkbenchMetrics.inset
            Layout.rightMargin: WorkbenchMetrics.inset
            Layout.bottomMargin: WorkbenchMetrics.gap
            text: page.vm.modelMessage
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: WorkbenchTheme.muted
            font.pixelSize: WorkbenchMetrics.hintSize
        }
        SettingsRow {
            visible: !page.local
            title: "OpenAI 密钥"
            glyph: "info"
            description: page.vm.keyIntent === "clear" ? "保存后清除密钥" : page.vm.keyIntent === "set" ?
                "已输入新密钥" : page.vm.hasKey ? "已配置" : "未配置"
            WorkbenchButton {
                objectName: "editCloudKey"
                visible: !page.editingKey
                text: page.vm.keyIntent === "clear" ? "撤销清除" : page.vm.hasKey ? "更改密钥" : "配置密钥"
                onClicked: {
                    if (page.vm.keyIntent === "clear") page.vm.keepKey()
                    else {
                        page.editingKey = true
                        secret.forceActiveFocus()
                    }
                }
            }
            WorkbenchButton {
                objectName: "cancelCloudKey"
                visible: page.editingKey
                text: "取消"
                onClicked: page.vm.keepKey()
            }
            WorkbenchButton {
                objectName: "clearCloudKey"
                visible: page.editingKey && page.vm.hasKey
                text: "清除密钥"
                onClicked: page.vm.clearKey()
            }
        }
        Basic.TextField {
            id: secret
            objectName: "cloudKey"
            Layout.fillWidth: true
            Layout.leftMargin: WorkbenchMetrics.inset
            Layout.rightMargin: WorkbenchMetrics.inset
            Layout.bottomMargin: WorkbenchMetrics.gap
            visible: !page.local && page.editingKey
            echoMode: TextInput.Password
            placeholderText: page.vm.keyIntent === "set" ? "已暂存新密钥，输入可替换，取消可撤销" : "输入新密钥，保留原值请留空"
            Accessible.name: "OpenAI 密钥"
            color: WorkbenchTheme.ink
            placeholderTextColor: WorkbenchTheme.muted
            selectByMouse: true
            background: Rectangle {
                radius: WorkbenchMetrics.controlRadius
                color: WorkbenchTheme.surface
                border.color: secret.activeFocus ? WorkbenchTheme.accent : WorkbenchTheme.line
            }
            onTextEdited: page.vm.setKey(text)
            Connections {
                target: page.vm
                function onFormGenerationChanged() { secret.clear(); page.editingKey = false }
            }
        }
        SettingsExpander {
            name: "segmentationSection"
            title: "断句设置"
            glyph: "menu"
            summary: page.vm.vadEnabled ? "按语音停顿 · " + page.vm.endSilenceMs + " ms"
                                        : "固定时窗 · " + page.vm.fixedWindowMs + " ms"
            content: ColumnLayout {
                spacing: 0
                SettingsRow {
                    title: "按语音停顿断句"
                    nested: true
                    description: page.vm.route === "cloudRealtime" ? "只改变提交时机，持续上传期间仍包含静音。" : ""
                    WorkbenchSwitch {
                        objectName: "vadEnabled"
                        Accessible.name: "按语音停顿断句"
                        checked: page.vm.vadEnabled
                        onClicked: page.vm.vadEnabled = checked
                    }
                }
                SettingsRow {
                    title: page.vm.vadEnabled ? "句末静音" : "固定时窗"
                    nested: true
                    WorkbenchNumber {
                        objectName: "segmentation." + page.vm.route + "." + (page.vm.vadEnabled ? "endSilenceMs" : "fixedWindowMs")
                        label: page.vm.vadEnabled ? "句末静音" : "固定时窗"
                        from: page.vm.vadEnabled ? 100 : 1000
                        to: page.vm.vadEnabled ? 2000 : 10000
                        unit: "ms"
                        currentValue: page.vm.vadEnabled ? page.vm.endSilenceMs : page.vm.fixedWindowMs
                        onEdited: value => {
                            if (page.vm.vadEnabled) page.vm.endSilenceMs = value
                            else page.vm.fixedWindowMs = value
                        }
                    }
                }
            }
        }
        SettingsRow {
            title: "保留条数"
            glyph: "history"
            description: "本次运行中可回看的语音字幕，最多 50 条"
            WorkbenchNumber {
                objectName: "display.historyLimit"
                label: "保留条数"
                from: 1; to: 50; unit: "条"
                currentValue: page.vm.historyLimit
                onEdited: value => page.vm.historyLimit = value
            }
        }
    }
    Notice {
        text: page.local ? "" : (page.vm.route === "cloudRealtime"
            ? "云端实时会向 OpenAI 持续发送系统混音，包括静音帧。"
            : "云端分段会向 OpenAI 逐段上传系统混音。")
            + "可能包含其他应用声音，可能产生费用。语音模式启动后自动恢复。"
    }
    StyleEditor { vm: page.vm; voice: true }
}
