import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: bar
    required property WorkbenchViewModel vm
    visible: vm.needsRepair || vm.hasChanges || vm.saving || !!vm.problem || !!vm.themeProblem
    spacing: WorkbenchMetrics.gap
    component ErrorLabel: Label {
        Layout.fillWidth: true
        visible: !!text
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: WorkbenchTheme.error
        font.pixelSize: WorkbenchMetrics.hintSize
    }
    ErrorLabel { text: bar.vm.themeProblem }
    ErrorLabel { text: bar.vm.saving ? "" : bar.vm.problem }
    CheckBox {
        objectName: "repairConfirmed"
        implicitHeight: WorkbenchMetrics.controlHeight
        visible: bar.vm.needsRepair
        enabled: !bar.vm.saving
        checked: bar.vm.repairConfirmed
        text: "确认替换设置文件"
        onClicked: bar.vm.repairConfirmed = checked
    }
    SettingsGroup {
        visible: bar.vm.hasChanges || bar.vm.needsRepair || bar.vm.saving
        SettingsRow {
            first: true
            title: bar.vm.saving ? "正在保存…" : bar.vm.needsRepair ? "需要修复设置" : "更改未保存"
            WorkbenchButton {
                objectName: "discardSettings"
                text: "撤销更改"
                large: true
                enabled: bar.vm.hasChanges && !bar.vm.saving
                onClicked: bar.vm.reset()
            }
            WorkbenchButton {
                objectName: "saveSettings"
                text: "保存更改"
                highlighted: true
                enabled: bar.vm.ready && !bar.vm.saving && (bar.vm.hasChanges || bar.vm.needsRepair)
                    && (!bar.vm.needsRepair || bar.vm.repairConfirmed)
                onClicked: bar.vm.saveAll()
            }
        }
    }
}
