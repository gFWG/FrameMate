pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import MyASR.Workbench

GridLayout {
    id: root
    required property WorkbenchViewModel vm
    required property bool compact
    columns: compact ? 8 : 1
    rowSpacing: 4
    columnSpacing: 4

    component Tab: Basic.Button {
        id: tab
        required property int pageIndex
        required property string glyph
        property bool running: false
        readonly property bool current: root.vm.page === pageIndex
        readonly property color tint: current ? WorkbenchTheme.accentInk : WorkbenchTheme.ink
        Layout.fillWidth: !root.compact
        Layout.preferredHeight: root.compact ? WorkbenchMetrics.controlHeight : WorkbenchMetrics.navigationHeight
        flat: true
        leftPadding: root.compact ? 8 : 12
        rightPadding: 10
        background: Rectangle {
            radius: WorkbenchMetrics.controlRadius
            color: tab.current ? WorkbenchTheme.selected : tab.hovered || tab.down ? WorkbenchTheme.hover : "transparent"
            border.width: tab.visualFocus ? 1 : 0
            border.color: WorkbenchTheme.accent
            Rectangle {
                width: 3; height: 17; radius: 2
                anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                color: WorkbenchTheme.accent
                visible: tab.current
            }
        }
        contentItem: RowLayout {
            spacing: 10
            WorkbenchIcon {
                visible: !root.compact || root.width > 600
                name: tab.glyph
                color: tab.tint
            }
            Basic.Label {
                text: tab.text
                color: tab.tint
                font.pixelSize: root.compact ? WorkbenchMetrics.controlTextSize : WorkbenchMetrics.textSize
                font.weight: tab.current ? Font.DemiBold : Font.Normal
                Layout.fillWidth: !root.compact
            }
            Rectangle {
                visible: !root.compact && tab.running
                implicitWidth: 7; implicitHeight: 7; radius: 4
                color: WorkbenchTheme.secondary
                border.color: WorkbenchTheme.secondaryInk
            }
        }
        Accessible.name: text
        Accessible.selected: current
        onClicked: root.vm.page = pageIndex
    }
    Basic.Label {
        visible: !root.compact
        text: "识别"
        color: WorkbenchTheme.muted
        font.pixelSize: WorkbenchMetrics.hintSize
        Layout.leftMargin: 12
        Layout.topMargin: 6
        Layout.bottomMargin: 5
    }
    Tab {
        objectName: "livePage"
        pageIndex: WorkbenchViewModel.Voice
        glyph: "audio-lines"
        text: "语音字幕"
        running: root.vm.voiceVisible && root.vm.tone === "green"
    }
    Tab {
        objectName: "ocrPage"
        pageIndex: WorkbenchViewModel.Ocr
        glyph: "scan-text"
        text: "窗口 OCR"
        running: root.vm.bound && root.vm.calibrated && !root.vm.paused
    }
    Rectangle {
        visible: !root.compact
        Layout.fillWidth: true
        Layout.margins: 10
        implicitHeight: 1
        color: WorkbenchTheme.line
    }
    Tab {
        objectName: "dictionaryPage"
        pageIndex: WorkbenchViewModel.Dictionary
        glyph: "book-open"
        text: "日语查词"
    }
    Tab {
        objectName: "logsPage"
        pageIndex: WorkbenchViewModel.Logs
        glyph: "history"
        text: "日志"
    }
    Item { Layout.fillHeight: !root.compact; Layout.fillWidth: root.compact }
    Basic.Button {
        id: themeButton
        Layout.fillWidth: !root.compact
        Layout.preferredWidth: root.compact ? WorkbenchMetrics.controlHeight : -1
        Layout.preferredHeight: root.compact ? WorkbenchMetrics.controlHeight : WorkbenchMetrics.navigationHeight
        objectName: "themeChoice"
        Accessible.name: "界面主题"
        flat: true
        enabled: root.vm.ready && !root.vm.needsRepair
        background: Rectangle {
            radius: WorkbenchMetrics.controlRadius
            color: themeButton.hovered || themeButton.down ? themeButton.palette.alternateBase : "transparent"
            border.width: themeButton.visualFocus ? 1 : 0
            border.color: WorkbenchTheme.accent
        }
        horizontalPadding: root.compact ? 6 : 12
        contentItem: RowLayout {
            spacing: 11
            WorkbenchIcon {
                name: root.vm.theme === "light" ? "sun" : root.vm.theme === "dark" ? "moon" : "monitor"
                color: WorkbenchTheme.ink
            }
            Basic.Label { visible: !root.compact; text: root.vm.theme === "light" ? "浅色" : root.vm.theme === "dark" ? "深色" : "跟随系统"; color: WorkbenchTheme.ink; font.pixelSize: WorkbenchMetrics.controlTextSize; Layout.fillWidth: true }
        }
        onClicked: themeMenu.open()
        Basic.Menu {
            id: themeMenu
            objectName: "themeMenu"
            palette: themeButton.palette
            padding: 4
            width: 134
            y: root.compact ? themeButton.height : -height
            background: Rectangle { radius: 7; color: WorkbenchTheme.surface; border.color: WorkbenchTheme.line }
            component ThemeItem: Basic.MenuItem {
                id: option
                required property string mode
                checkable: true
                autoExclusive: true
                checked: root.vm.theme === mode
                onTriggered: root.vm.theme = option.mode
                implicitHeight: WorkbenchMetrics.menuRowHeight
                indicator: null
                leftPadding: 10
                rightPadding: 10
                background: Rectangle {
                    radius: 4
                    color: option.highlighted || option.hovered ? WorkbenchTheme.accent : "transparent"
                }
                contentItem: RowLayout {
                    Basic.Label {
                        Layout.fillWidth: true
                        color: option.highlighted || option.hovered ? themeButton.palette.highlightedText : WorkbenchTheme.ink
                        text: option.text
                        font.pixelSize: WorkbenchMetrics.controlTextSize
                    }
                    WorkbenchIcon {
                        visible: option.checked
                        name: "check"
                        color: option.highlighted || option.hovered ? themeButton.palette.highlightedText : WorkbenchTheme.accentInk
                    }
                }
            }
            ThemeItem { text: "跟随系统"; mode: "system" }
            ThemeItem { text: "浅色"; mode: "light" }
            ThemeItem { text: "深色"; mode: "dark" }
        }
    }
}
