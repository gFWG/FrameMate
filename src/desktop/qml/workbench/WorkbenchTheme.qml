pragma Singleton
import QtQuick

QtObject {
    property bool dark: false
    readonly property color ink: dark ? "#f1f6f4" : "#182523"
    readonly property color muted: dark ? "#afbfba" : "#586762"
    readonly property color disabledInk: dark ? "#a1b2ac" : "#596a63"
    readonly property color window: dark ? "#141b1c" : "#eaf0ee"
    readonly property color panel: dark ? "#1b2224" : "#f6f8f8"
    readonly property color surface: dark ? "#242e2f" : "#ffffff"
    readonly property color line: dark ? "#3b4949" : "#d7dfdc"
    readonly property color accent: dark ? "#82dcb9" : "#116e57"
    readonly property color selected: dark ? "#2f4340" : "#e2eeeb"
    readonly property color selectedText: dark ? "#0a3729" : "#ffffff"
    readonly property color hover: dark ? "#303e35" : "#e2ebe5"
    readonly property color warning: dark ? "#f3cb7c" : "#865916"
    readonly property color warningBackground: dark ? "#3c3220" : "#fcf2dc"
    readonly property color error: dark ? "#ffc39a" : "#943517"
}
