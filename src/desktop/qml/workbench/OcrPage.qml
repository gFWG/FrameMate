import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: page
    required property WorkbenchViewModel vm
    spacing: 0
    objectName: "ocrContent"

    PageHeading {
        title: "窗口 OCR"
        status: page.vm.ocrStatus
        active: page.vm.bound && !page.vm.paused && page.vm.calibrated
        description: page.vm.bound ? page.vm.targetTitle :
            page.vm.voiceVisible ? "开始后暂停语音识别" : "选择窗口并框选对白"
        glyph: page.vm.bound ? "app-window" : ""
        WorkbenchButton {
            objectName: "stopOcr"
            text: "结束"
            visible: page.vm.bound
            glyph: "square"
            pageAction: true
            onClicked: page.vm.stopCapture()
        }
        WorkbenchButton {
            objectName: "startOcr"
            glyph: "play"
            visible: !page.vm.bound
            text: "开始"
            highlighted: true
            pageAction: true
            enabled: page.vm.canStart && !page.vm.picking
            onClicked: page.pickWindow()
        }
        WorkbenchButton {
            objectName: "resumeOcr"
            text: page.vm.paused ? "继续" : "返回游戏"
            visible: page.vm.bound && page.vm.calibrated
            glyph: "play"
            highlighted: true
            pageAction: true
            onClicked: {
                page.Window.window.showMinimized()
                page.vm.returnToTarget()
            }
        }
    }
    Label {
        Layout.fillWidth: true
        Layout.topMargin: WorkbenchMetrics.gap
        visible: page.vm.ocrMode && !!text
        text: page.vm.ocrMessage
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: WorkbenchTheme.warning
    }
    WorkbenchHeading { title: "捕获设置" }
    SettingsGroup {
        SettingsRow {
            first: true
            glyph: "app-window"
            title: "目标窗口"
            description: page.vm.targetTitle
            descriptionElide: Text.ElideRight
            Label { visible: !page.vm.bound; text: "未选择"; color: WorkbenchTheme.muted }
            WorkbenchButton {
                objectName: "changeOcr"
                glyph: "app-window"
                visible: page.vm.bound
                text: "换窗"
                enabled: page.vm.canStart && !page.vm.picking
                onClicked: page.pickWindow()
            }
        }
        SettingsRow {
            glyph: "scan"
            title: "对白区域"
            Label { visible: !page.vm.bound; text: "选择窗口后框选"; color: WorkbenchTheme.muted }
            WorkbenchButton {
                objectName: "calibrateOcr"
                glyph: "scan"
                visible: page.vm.bound
                text: "重新框选"
                onClicked: {
                    page.Window.window.showMinimized()
                    page.vm.calibrate()
                }
            }
            WorkbenchButton {
                objectName: "pauseOcr"
                glyph: "pause"
                text: "暂停"
                visible: page.vm.bound && page.vm.calibrated && !page.vm.paused
                onClicked: page.vm.togglePause()
            }
        }
    }
    StyleEditor { vm: page.vm; voice: false }
    function pickWindow() {
        page.Window.window.showMinimized()
        page.vm.startPicking()
    }
}
