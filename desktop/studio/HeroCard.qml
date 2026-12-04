import QtQuick
import QtQuick.Layouts

Item {
    id: current
    required property var paletteData
    required property bool hasDevice
    required property string deviceName
    required property string preset
    signal activated(var sourceItem)
    signal editRequested(var sourceItem)
    readonly property bool pairedColumns: hasDevice && width >= 640 * Math.max(1, Qt.application.font.pointSize / 12)
    readonly property int gap: pairedColumns ? 32 : 22
    implicitWidth: 360
    implicitHeight: 12 + Math.max(device.implicitHeight, profile.visible ? profile.y - device.y + profile.implicitHeight : 0)

    Column {
        id: device
        y: 6; width: current.pairedColumns ? Math.floor((current.width - current.gap) * .57) : current.width
        spacing: 13
        StudioText {
            visible: current.hasDevice; text: "当前设备"; typeRole: StudioText.Caption
            strong: true; ink: current.paletteData.muted
        }
        RowLayout {
            width: parent.width; spacing: 14
            Rectangle {
                Layout.preferredWidth: 54; Layout.preferredHeight: 54
                radius: 13; color: current.paletteData.soft
                Glyph { anchors.centerIn: parent; width: 28; height: 28; name: "display"; ink: current.paletteData.accent }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 2
                StudioText {
                    Layout.fillWidth: true; text: current.hasDevice ? current.deviceName : "尚无设备"
                    typeRole: StudioText.Page; strong: true; ink: current.paletteData.ink
                    wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight
                }
                StudioText { visible: current.hasDevice; text: "已保存"; ink: current.paletteData.muted; typeRole: StudioText.Caption }
            }
        }
        StudioButton {
            id: action; objectName: "heroAction"
            paletteData: current.paletteData; variant: "primary"
            glyph: current.hasDevice ? "arrow" : "plus"
            text: current.hasDevice ? "打开设备" : "配对设备"
            enabled: current.hasDevice || !studio.errorText
            onClicked: current.activated(action)
        }
    }
    Rectangle {
        visible: current.pairedColumns
        x: device.width; y: device.y; width: 1; height: Math.max(device.implicitHeight, profile.implicitHeight)
        color: current.paletteData.line
    }
    Column {
        id: profile
        visible: current.hasDevice
        x: current.pairedColumns ? device.width + current.gap : 0
        y: current.pairedColumns ? device.y : device.y + device.implicitHeight + current.gap
        width: current.width - x
        spacing: 13
        StudioText { text: "画质预设"; typeRole: StudioText.Caption; strong: true; ink: current.paletteData.muted }
        StudioText { width: parent.width; text: current.preset; typeRole: StudioText.Section
            strong: true; ink: current.paletteData.ink; wrapMode: Text.Wrap }
        StudioButton { id: edit; objectName: "overviewPresetAction"
            text: "调整画质"; glyph: "sliders"; paletteData: current.paletteData
            onClicked: current.editRequested(edit) }
    }
}
