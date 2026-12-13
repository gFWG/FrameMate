pragma Singleton
import QtQuick

QtObject {
    property bool dark: false
    readonly property color ink: dark ? "#fff4ec" : "#39292e"
    readonly property color muted: dark ? "#c9b9bb" : "#756267"
    readonly property color disabledInk: dark ? "#bfaeb3" : "#796569"
    readonly property color window: dark ? "#201c20" : "#fff8f0"
    readonly property color panel: dark ? "#272227" : "#fffaf5"
    readonly property color surface: dark ? "#2d282d" : "#fffefd"
    readonly property color line: dark ? "#483e44" : "#efdfd7"
    readonly property color accent: dark ? "#ff979b" : "#ff7f83"
    readonly property color accentInk: dark ? "#ffb2b4" : "#9b333f"
    readonly property color selected: dark ? "#513338" : "#ffe3de"
    readonly property color selectedText: "#381e27"
    readonly property color hover: dark ? "#423239" : "#ffede7"
    readonly property color warning: dark ? "#ffbf70" : "#804610"
    readonly property color warningBackground: dark ? "#483122" : "#fff0d8"
    readonly property color error: dark ? "#ffb3ae" : "#a52735"
}
