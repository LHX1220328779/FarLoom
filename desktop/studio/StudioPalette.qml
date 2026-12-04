import QtQuick

QtObject {
    readonly property bool dark: studioPrefs.darkMode
    readonly property bool solid: studioPrefs.solidSurfaces || highContrast
    readonly property bool highContrast: studioPrefs.highContrast
    readonly property bool reducedMotion: studioPrefs.reducedMotion
    readonly property color bg: dark ? "#15171b" : "#f4f6fa"
    readonly property color ambient: dark ? "#21252c" : "#e8eef8"
    readonly property color rail: dark ? "#242831" : "#f5f8ff"
    readonly property color panel: dark ? "#22252b" : "#fcfdff"
    readonly property color soft: dark ? "#2b3039" : "#eaf0f8"
    readonly property color ink: dark ? "#f3f5f9" : "#181d27"
    readonly property color muted: highContrast ? ink : (dark ? "#b5becc" : "#4d596d")
    readonly property color faint: highContrast ? ink : (dark ? "#aab4c4" : "#5c687b")
    readonly property color accent: dark ? "#abcaff" : "#254da1"
    readonly property color action: dark ? "#b3ceff" : "#254da1"
    readonly property color buttonInk: dark ? "#13223b" : "#ffffff"
    readonly property color tint: dark ? "#2d3c54" : "#e0eafd"
    readonly property color press: dark ? "#37455b" : "#d8e3f5"
    readonly property color line: highContrast ? (dark ? "#a5adbb" : "#687589") : (dark ? "#3c4555" : "#d6dfec")
    readonly property color glassTop: dark ? "#e62d3440" : "#f5ffffff"
    readonly property color glassBottom: dark ? "#e623262c" : "#e8f5f8ff"
    readonly property color glassEdge: dark ? "#687d93b2" : "#ffffff"
    readonly property color danger: dark ? "#ffb8ba" : "#922c3a"
    readonly property color scrim: solid ? (dark ? "#dd121315" : "#a6e4e6e9") : (dark ? "#990e1014" : "#55182235")
}
