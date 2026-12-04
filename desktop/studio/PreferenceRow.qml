import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

SwitchDelegate {
    id: rowControl
    required property var paletteData
    property string glyph: ""
    property string heading: ""
    property string caption: ""
    property bool value: false
    signal requested(bool nextValue)
    checked: value
    onClicked: requested(!value)
    focusPolicy: Qt.StrongFocus; hoverEnabled: true
    implicitHeight: Math.max(62, contentItem.implicitHeight + 22)
    leftPadding: 16; rightPadding: 71; topPadding: 11; bottomPadding: 11
    Accessible.name: heading
    Accessible.description: caption
    background: Rectangle {
        radius: 6; color: rowControl.down ? rowControl.paletteData.press : rowControl.hovered ? rowControl.paletteData.soft : "transparent"
        border.width: rowControl.visualFocus ? 2 : 0; border.color: rowControl.paletteData.accent
    }
    contentItem: RowLayout {
        spacing: 13
        Rectangle {
            Layout.preferredWidth: 32; Layout.preferredHeight: 32; radius: 6; color: rowControl.paletteData.soft
            Glyph { anchors.centerIn: parent; width: 19; height: 19; name: rowControl.glyph; ink: rowControl.paletteData.muted }
        }
        StudioText { Layout.fillWidth: true; text: rowControl.heading; typeRole: StudioText.Label; ink: rowControl.paletteData.ink; wrapMode: Text.Wrap }
    }
    indicator: Rectangle {
        width: 43; height: 25; x: rowControl.width - width - 16; y: (rowControl.height - height) / 2
        radius: 13; color: rowControl.value ? rowControl.paletteData.accent : rowControl.paletteData.press
        border.width: !rowControl.value || rowControl.paletteData.highContrast ? 1 : 0; border.color: rowControl.paletteData.faint
        Rectangle {
            width: 19; height: 19; y: 3; x: rowControl.value ? 21 : 3; radius: 10
            color: rowControl.value ? rowControl.paletteData.buttonInk : rowControl.paletteData.panel
            Behavior on x { enabled: !rowControl.paletteData.reducedMotion; NumberAnimation { duration: 125; easing.type: Easing.OutCubic } }
        }
    }
}
