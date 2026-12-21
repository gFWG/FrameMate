pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MyASR.Workbench

Pane {
    id: root
    objectName: "workbench"
    required property WorkbenchViewModel vm
    readonly property int page: vm.page
    readonly property bool compact: width <= 720
    readonly property int margin: width <= 890 ? 16 : Math.min(28, Math.round(width * .025))
    Binding { target: WorkbenchTheme; property: "dark"; value: root.vm.dark }

    padding: 0
    font.family: "Microsoft YaHei UI"
    font.pixelSize: WorkbenchMetrics.textSize
    background: Rectangle { color: WorkbenchTheme.window }
    palette.window: WorkbenchTheme.window
    palette.windowText: WorkbenchTheme.ink
    palette.text: WorkbenchTheme.ink
    palette.buttonText: WorkbenchTheme.ink
    palette.base: WorkbenchTheme.surface
    palette.mid: WorkbenchTheme.line
    palette.alternateBase: WorkbenchTheme.selected
    palette.button: WorkbenchTheme.surface
    palette.accent: WorkbenchTheme.accent
    palette.highlight: WorkbenchTheme.accent
    palette.highlightedText: WorkbenchTheme.selectedText
    palette.placeholderText: WorkbenchTheme.muted
    palette.toolTipBase: WorkbenchTheme.surface
    palette.toolTipText: WorkbenchTheme.ink
    palette.disabled.text: WorkbenchTheme.disabledInk
    palette.disabled.buttonText: WorkbenchTheme.disabledInk
    palette.disabled.windowText: WorkbenchTheme.disabledInk

    Component { id: voicePage; VoicePage { vm: root.vm } }
    Component { id: ocrPage; OcrPage { vm: root.vm } }
    Component { id: dictionaryPage; DictionaryPage { vm: root.vm } }
    Component { id: logsPage; LogsPage { vm: root.vm } }

    GridLayout {
        anchors.fill: parent
        columns: root.compact ? 1 : 2
        columnSpacing: 0
        rowSpacing: 0

        NavigationPane {
            vm: root.vm
            compact: root.compact
            Layout.fillWidth: root.compact
            Layout.fillHeight: !root.compact
            Layout.margins: root.width <= 890 ? 6 : 10
            Layout.preferredWidth: root.compact ? -1 : (root.width <= 890 ? 132 : 158)
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
            Layout.rightMargin: -8
            Layout.bottomMargin: -8
            radius: WorkbenchMetrics.cardRadius
            color: WorkbenchTheme.panel
            border.color: WorkbenchTheme.line
            ColumnLayout {
                anchors { fill: parent; margins: 1; rightMargin: 9; bottomMargin: 9 }
                spacing: 0
                ScrollView {
                    id: pageScroll
                    objectName: "pageScroll"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 0
                    Layout.minimumWidth: 0
                    contentWidth: availableWidth
                    clip: true
                    Flickable {
                        id: viewport
                        boundsBehavior: Flickable.StopAtBounds
                        contentWidth: width
                        contentHeight: pageLoader.height + 2 * root.margin
                        // A tab stop can be inside a newly expanded section below the fold.
                        function revealFocus() {
                            const focusItem = root.Window.window?.activeFocusItem
                            if (!focusItem || contentHeight <= height)
                                return
                            let ancestor = focusItem
                            while (ancestor && ancestor !== pageLoader)
                                ancestor = ancestor.parent
                            if (!ancestor)
                                return
                            const top = focusItem.mapToItem(contentItem, 0, 0).y
                            const bottom = top + focusItem.height
                            if (top < contentY)
                                contentY = Math.max(0, top - WorkbenchMetrics.gap)
                            else if (bottom > contentY + height)
                                contentY = Math.min(contentHeight - height, bottom - height + WorkbenchMetrics.gap)
                        }
                        Connections {
                            target: root.Window.window
                            function onActiveFocusItemChanged() { Qt.callLater(viewport.revealFocus) }
                        }
                        Loader {
                            id: pageLoader
                            objectName: "pageLoader"
                            x: root.margin
                            y: root.margin
                            width: Math.max(0, viewport.width - 2 * root.margin)
                            active: root.vm.active
                            sourceComponent: root.page === WorkbenchViewModel.Voice ? voicePage
                                : root.page === WorkbenchViewModel.Ocr ? ocrPage
                                : root.page === WorkbenchViewModel.Logs ? logsPage : dictionaryPage
                            onLoaded: viewport.contentY = 0
                        }
                    }
                }
                SaveBar {
                    vm: root.vm
                    Layout.fillWidth: true
                    Layout.margins: root.margin
                    Layout.topMargin: WorkbenchMetrics.gap
                }
            }
        }
    }
}
