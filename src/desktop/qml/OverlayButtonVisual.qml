import QtQuick

// Shared treatment keeps the overlay controls legible over both the selected
// caption background and the changing content behind the OCR overlay.
Rectangle {
    property string glyph: ""
    property bool highlighted: false
    radius: 5
    color: highlighted ? "#e5513338" : "#db2d282d"
    border.color: "#50ffffff"
    border.width: 1
    WorkbenchIcon {
        anchors.centerIn: parent
        name: parent.glyph
        size: 16
        color: "white"
    }
}
