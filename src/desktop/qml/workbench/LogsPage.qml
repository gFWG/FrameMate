pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import MyASR.Workbench

ColumnLayout {
    id: page
    required property WorkbenchViewModel vm
    objectName: "logsContent"
    spacing: WorkbenchMetrics.gap

    GridLayout {
        Layout.fillWidth: true
        columns: page.width >= 680 ? 2 : 1
        columnSpacing: WorkbenchMetrics.gap
        rowSpacing: WorkbenchMetrics.gap

        PageHeading {
            title: "日志"
            status: page.vm.logIssueCount > 0 ? page.vm.logIssueCount + " 条异常" : "共 " + page.vm.logTotalCount + " 条"
            active: page.vm.logTotalCount > 0 && page.vm.logIssueCount === 0
            description: "仅记录识别状态与诊断指标，不保存画面、窗口标题或对白原文"
        }
        RowLayout {
            spacing: WorkbenchMetrics.gap

            WorkbenchButton {
                objectName: "copyLogs"
                text: "复制"
                pageAction: true
                enabled: page.vm.filteredLogCount > 0
                onClicked: page.vm.copyLogs()
            }
            WorkbenchButton {
                objectName: "openLogDir"
                text: "打开目录"
                pageAction: true
                visible: page.vm.hasLogDirectory
                onClicked: page.vm.openLogDirectory()
            }
            WorkbenchButton {
                objectName: "clearLogs"
                text: "清空"
                pageAction: true
                enabled: page.vm.logTotalCount > 0 || page.vm.logProblem.length > 0
                onClicked: page.vm.clearLogs()
            }
        }
    }

    Label {
        objectName: "logProblem"
        Layout.fillWidth: true
        visible: text.length > 0
        text: page.vm.logProblem
        color: WorkbenchTheme.warning
        font.pixelSize: WorkbenchMetrics.hintSize
        wrapMode: Text.Wrap
    }

    component FilterButton: WorkbenchButton {
        required property string filter
        large: false
        highlighted: page.vm.logFilter === filter
        Accessible.selected: highlighted
        onClicked: page.vm.logFilter = filter
    }
    RowLayout {
        Layout.topMargin: WorkbenchMetrics.gap
        spacing: WorkbenchMetrics.gap
        FilterButton { text: "全部"; filter: "all" }
        FilterButton { text: "仅异常"; filter: "issues" }
        FilterButton { text: "OCR 诊断"; filter: "ocr" }
    }

    SettingsGroup {
        Label {
            Layout.fillWidth: true
            visible: page.vm.filteredLogCount === 0
            padding: WorkbenchMetrics.inset
            text: page.vm.logTotalCount === 0 ? "暂无日志记录" : "当前筛选条件下无日志"
            color: WorkbenchTheme.muted
            wrapMode: Text.Wrap
        }

        ListView {
            id: logs
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(Math.max(contentHeight, 120), 420)
            visible: count > 0
            model: page.vm.logModel
            clip: true
            reuseItems: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}

            delegate: ColumnLayout {
                id: entry
                required property int index
                required property string timestamp
                required property string level
                required property string summary
                required property string detail
                required property int repeatCount
                readonly property bool warning: level === "warning"
                readonly property bool error: level === "error"
                width: logs.width
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    visible: entry.index > 0
                    implicitHeight: 1
                    color: WorkbenchTheme.line
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: WorkbenchMetrics.inset
                    spacing: 4

                    RowLayout {
                        spacing: WorkbenchMetrics.gap

                        Label {
                            text: entry.timestamp
                            color: WorkbenchTheme.muted
                            font.pixelSize: WorkbenchMetrics.hintSize
                        }
                        Label {
                            text: entry.error ? "错误" : entry.warning ? "警告" : "信息"
                            color: entry.error ? WorkbenchTheme.error : entry.warning ? WorkbenchTheme.warning : WorkbenchTheme.muted
                            font.pixelSize: WorkbenchMetrics.hintSize
                            font.weight: Font.DemiBold
                            leftPadding: 6
                            rightPadding: 6
                            topPadding: 2
                            bottomPadding: 2
                            background: Rectangle {
                                radius: WorkbenchMetrics.controlRadius
                                color: entry.error ? WorkbenchTheme.selected
                                    : entry.warning ? WorkbenchTheme.warningBackground : WorkbenchTheme.panel
                            }
                        }
                        Label {
                            visible: entry.repeatCount > 1
                            text: "×" + entry.repeatCount
                            color: WorkbenchTheme.muted
                            font.pixelSize: WorkbenchMetrics.hintSize
                            leftPadding: 6
                            rightPadding: 6
                            topPadding: 2
                            bottomPadding: 2
                            background: Rectangle {
                                radius: WorkbenchMetrics.controlRadius
                                color: WorkbenchTheme.panel
                            }
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: entry.summary
                        color: WorkbenchTheme.ink
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        visible: text.length > 0
                        text: entry.detail
                        color: WorkbenchTheme.muted
                        font.pixelSize: WorkbenchMetrics.hintSize
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                }
            }
        }
    }
}
