import QtQuick

Text {
    enum Role { Caption, Body, Label, Section, Title, Page }
    property int typeRole: StudioText.Body
    readonly property real size: [13, 15, 16, 20, 29, 38][typeRole]
    property color ink: "#191b1e"
    property bool strong: false
    color: ink
    textFormat: Text.PlainText
    font.pointSize: size * 0.75 * Math.max(0.95, Qt.application.font.pointSize / 12)
    font.weight: strong ? Font.DemiBold : Font.Normal
    font.letterSpacing: 0
    verticalAlignment: Text.AlignVCenter
    renderType: Text.NativeRendering
}
