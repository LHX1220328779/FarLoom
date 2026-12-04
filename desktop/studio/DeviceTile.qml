import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Button {
    id: tile
    required property var paletteData
    required property int deviceIndex
    required property string deviceName
    property bool chosen: false
    signal picked()
    objectName: "deviceRow" + deviceIndex
    implicitHeight: Math.max(72, contentItem.implicitHeight + 20)
    implicitWidth: 260
    leftPadding: 15; rightPadding: 14; topPadding: 11; bottomPadding: 11
    hoverEnabled: true; focusPolicy: Qt.StrongFocus
    Accessible.name: deviceName + (chosen ? "，已选择" : "，选择设备")
    Accessible.description: "保存在本地的设备，在线状态未检查"
    onClicked: picked()
    background: Rectangle {
        radius: 8
        color: tile.down ? tile.paletteData.press : tile.chosen ? tile.paletteData.tint : tile.hovered ? tile.paletteData.soft : tile.paletteData.panel
        border.width: tile.visualFocus ? 2 : 1
        border.color: tile.visualFocus || tile.chosen ? tile.paletteData.accent : tile.paletteData.line
    }
    contentItem: RowLayout {
        spacing: 12
        Rectangle {
            Layout.preferredHeight: 42; Layout.preferredWidth: 42; radius: 10; color: tile.paletteData.soft
            Glyph { anchors.centerIn: parent; width: 23; height: 23; name: "display"; ink: tile.paletteData.muted }
        }
        ColumnLayout {
            spacing: 3; Layout.fillWidth: true
            StudioText { text: tile.deviceName; typeRole: StudioText.Label; strong: true; ink: tile.paletteData.ink; Layout.fillWidth: true; elide: Text.ElideRight }
            StudioText { text: "已保存"; typeRole: StudioText.Caption; ink: tile.paletteData.muted;
                Layout.fillWidth: true; elide: Text.ElideRight }
        }
        Glyph { name: tile.chosen ? "check" : "chevron"; ink: tile.chosen ? tile.paletteData.accent : tile.paletteData.faint
            Layout.preferredWidth: 17; Layout.preferredHeight: 17 }
    }
}
