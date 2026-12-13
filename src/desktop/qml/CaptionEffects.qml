import QtQuick

// Draw only the effect behind a matching TextEdit. This uses ordinary Qt Quick
// text nodes and works in both the software and D3D11 scene graph backends.
Item {
    id: root
    property string text: ""
    property font font
    property color foreground: "white"
    property real outlineWidth: 0
    property string outlineColor
    property bool shadow: false
    property int wrapMode: TextEdit.Wrap
    property int horizontalAlignment: TextEdit.AlignLeft
    readonly property color shadowColor: foreground.hslLightness > 0.6 ? "#b4000000" : "#b4ffffff"

    TextEdit {
        id: shadowText
        x: 1
        y: 1
        width: root.width
        text: root.text
        font: root.font
        color: root.shadowColor
        wrapMode: root.wrapMode
        horizontalAlignment: root.horizontalAlignment
        textFormat: TextEdit.PlainText
        readOnly: true
        enabled: false
        visible: root.shadow
        Accessible.ignored: true
    }
    Repeater {
        // Eight samples follow a circle around the glyphs. The foreground
        // text is painted separately above them, preserving lookup geometry.
        model: root.outlineWidth > 0 ? [
            Qt.point(-1, 0), Qt.point(1, 0), Qt.point(0, -1), Qt.point(0, 1),
            Qt.point(-0.7071, -0.7071), Qt.point(0.7071, -0.7071),
            Qt.point(-0.7071, 0.7071), Qt.point(0.7071, 0.7071)
        ] : []
        delegate: TextEdit {
            required property point modelData
            x: modelData.x * root.outlineWidth
            y: modelData.y * root.outlineWidth
            width: root.width
            text: root.text
            font: root.font
            color: root.outlineColor.length > 0 ? root.outlineColor :
                (root.foreground.hslLightness > 0.6 ? "#161226" : "#f4f4f4")
            wrapMode: root.wrapMode
            horizontalAlignment: root.horizontalAlignment
            textFormat: TextEdit.PlainText
            readOnly: true
            enabled: false
            Accessible.ignored: true
        }
    }
}
