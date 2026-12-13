pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: page
    required property WorkbenchViewModel vm
    objectName: "dictionaryContent"
    spacing: 0
    enabled: vm.ready && !vm.saving

    PageHeading {
        title: "日语查词"
        description: "语音字幕与窗口 OCR 共用"
    }
    WorkbenchHeading { title: "词表管理" }
    SettingsGroup {
        SettingsRow {
            first: true
            title: "当前词表"
            glyph: "book-open"
            stack: width < 520 && !!page.vm.csvPath
            description: page.vm.csvPath || "随包词表"
            WorkbenchButton {
                visible: !!page.vm.csvPath
                flat: true
                text: "恢复随包词表"
                onClicked: page.vm.csvPath = ""
            }
            WorkbenchButton {
                objectName: "chooseCsv"
                glyph: "folder-open"
                text: "选择 CSV…"
                onClicked: chooser.open()
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.leftMargin: WorkbenchMetrics.inset
            Layout.rightMargin: WorkbenchMetrics.inset
            Layout.bottomMargin: WorkbenchMetrics.gap
            visible: !!text
            text: page.vm.dictionaryMessage
            textFormat: Text.PlainText
            color: WorkbenchTheme.warning
            wrapMode: Text.Wrap
        }
        SettingsExpander {
            name: "csvDetails"
            title: "CSV 格式要求"
            glyph: "info"
            summary: "UTF-8"
            content: ColumnLayout {
                spacing: 0
                SettingsRow { nested: true; title: "必填列"; description: "lemma_id,lemma,pronBase,definition,pos1" }
                SettingsRow { nested: true; title: "可在末尾依次添加"; description: "reading（显示读音）和 level（N1–N5）" }
                SettingsRow { nested: true; title: "文件上限"; description: "16 MiB，20 万条，每条 64 KiB" }
            }
        }
    }

    WorkbenchHeading { title: "查词显示" }
    SettingsGroup {
        SettingsRow {
            first: true
            title: "查词下划线"
            glyph: "book-marked"
            description: "隐藏下划线后仍可悬停查词"
            WorkbenchSwitch {
                objectName: "lookupUnderline"
                Accessible.name: "查词下划线"
                checked: page.vm.lookupUnderline
                onClicked: page.vm.lookupUnderline = checked
            }
        }
        SettingsRow {
            title: "词卡字号"
            glyph: "type"
            WorkbenchNumber {
                objectName: "display.lookupFontSizePt"
                label: "词卡字号"
                currentValue: page.vm.lookupFontSizePt
                onEdited: value => page.vm.lookupFontSizePt = value
            }
        }
    }
    FileDialog {
        id: chooser
        objectName: "vocabularyDialog"
        title: "选择日语词表"
        nameFilters: ["CSV (*.csv)"]
        onAccepted: page.vm.chooseCsv(selectedFile)
    }
}
