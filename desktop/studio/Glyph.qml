import QtQuick
import QtQuick.Window
import "Glyphs.js" as Glyphs

Item {
    id: icon
    property string name: ""
    property color ink: "#195993"
    property real weight: 1.6
    implicitWidth: 22
    implicitHeight: 22
    Accessible.ignored: true
    Image {
        anchors.fill: parent
        readonly property string stroke: icon.name ? Glyphs.strokeFor(icon.name) : ""
        source: !stroke ? "" : "data:image/svg+xml;base64," + Qt.btoa("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'><path fill='none' stroke='" +
                icon.ink + "' stroke-width='" + icon.weight + "' stroke-linecap='round' stroke-linejoin='round' d='" + stroke + "'/></svg>")
        sourceSize.width: Math.max(1, Math.ceil(width * Screen.devicePixelRatio))
        sourceSize.height: Math.max(1, Math.ceil(height * Screen.devicePixelRatio))
        fillMode: Image.PreserveAspectFit
    }
}
