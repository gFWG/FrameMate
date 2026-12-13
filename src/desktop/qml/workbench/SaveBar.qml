import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: bar
    required property WorkbenchViewModel vm
    visible: vm.needsRepair || vm.hasChanges || vm.saving || !!vm.problem
    spacing: WorkbenchMetrics.gap
    Label {
        Layout.fillWidth: true
        visible: !bar.vm.saving && !!text
        text: bar.vm.problem
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: WorkbenchTheme.error
        font.pixelSize: WorkbenchMetrics.hintSize
    }
    CheckBox {
        objectName: "repairConfirmed"
        visible: bar.vm.needsRepair
        enabled: !bar.vm.saving
        checked: bar.vm.repairConfirmed
        text: "使用当前表单修复并替换设置文件"
        onClicked: bar.vm.repairConfirmed = checked
    }
    SettingsGroup {
        visible: bar.vm.hasChanges || bar.vm.needsRepair || bar.vm.saving
        SettingsRow {
            first: true
            title: bar.vm.saving ? "正在保存…" : bar.vm.needsRepair ? "需要修复设置" : "有未保存的更改"
            WorkbenchButton {
                objectName: "discardSettings"
                text: "取消全部更改"
                enabled: bar.vm.hasChanges && !bar.vm.saving
                onClicked: bar.vm.reset()
            }
            WorkbenchButton {
                objectName: "saveSettings"
                text: "保存全部更改"
                highlighted: true
                enabled: bar.vm.ready && !bar.vm.saving && (bar.vm.hasChanges || bar.vm.needsRepair)
                    && (!bar.vm.needsRepair || bar.vm.repairConfirmed)
                onClicked: bar.vm.saveAll()
            }
        }
    }
}
