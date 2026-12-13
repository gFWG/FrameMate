import QtQuick

// Shared treatment keeps the overlay controls legible over both the selected
// caption background and the changing content behind the OCR overlay.
Rectangle {
    id: button
    required property ThemePalette theme
    property string glyph: ""
    property bool highlighted: false
    radius: 5
    color: highlighted ? theme.selected : theme.surface
    border.color: highlighted ? theme.accent : theme.controlBorder
    border.width: 1
    WorkbenchIcon {
        anchors.centerIn: parent
        name: button.glyph
        size: 16
        color: button.highlighted ? button.theme.accentInk : button.theme.ink
    }
}
