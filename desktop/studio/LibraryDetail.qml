import QtQuick
import QtQuick.Layouts

Item {
    id: detail
    required property var paletteData
    required property string deviceName
    signal editRequested(var sourceItem)
    signal connectRequested(var sourceItem)
    function focusPrimary() { connectAction.forceActiveFocus(Qt.OtherFocusReason) }
    readonly property var quality: studio.quality
    implicitWidth: 320
    implicitHeight: contents.height

    component Readout: Item {
        id: metric
        required property string label
        required property string value
        required property var paletteData
        height: Math.max(metricLabel.implicitHeight, metricValue.implicitHeight)
        StudioText {
            id: metricLabel; width: parent.width * .33
            text: metric.label; ink: metric.paletteData.muted; wrapMode: Text.Wrap
        }
        StudioText {
            id: metricValue; x: metricLabel.width + 5; width: Math.max(1, metric.width - x)
            text: metric.value; strong: true; ink: metric.paletteData.ink
            horizontalAlignment: Text.AlignRight; wrapMode: Text.Wrap
        }
    }
    Column {
        id: contents
        width: parent.width; spacing: 14
        RowLayout {
            width: parent.width; spacing: 14
            Rectangle {
                Layout.preferredWidth: 54; Layout.preferredHeight: 54; radius: 13; color: detail.paletteData.soft
                Glyph { anchors.centerIn: parent; width: 28; height: 28; name: "display"; ink: detail.paletteData.accent }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 2
                StudioText {
                    Layout.fillWidth: true; text: detail.deviceName
                    typeRole: StudioText.Title; strong: true; ink: detail.paletteData.ink; wrapMode: Text.Wrap
                }
                StudioText { text: "已保存"; typeRole: StudioText.Caption; ink: detail.paletteData.muted }
            }
        }
        StudioButton {
            id: connectAction; objectName: "connectAction"
            paletteData: detail.paletteData; variant: "primary"; glyph: "link"
            text: "连接设备"; onClicked: detail.connectRequested(connectAction)
        }
        Item { width: 1; height: 3 }
        Rectangle { width: parent.width; height: 1; color: detail.paletteData.line }
        Item {
            width: parent.width; height: Math.max(profileTitle.implicitHeight, editAction.implicitHeight)
            StudioText {
                id: profileTitle; anchors.verticalCenter: parent.verticalCenter
                width: parent.width - editAction.width - 6; text: "画质预设"; typeRole: StudioText.Label; strong: true
                ink: detail.paletteData.ink; wrapMode: Text.Wrap
            }
            StudioButton {
                id: editAction; objectName: "qualityAction"; anchors.right: parent.right
                paletteData: detail.paletteData; variant: "ghost"; compact: true; glyph: "sliders"
                text: "编辑"; Accessible.name: "编辑画质"
                onClicked: detail.editRequested(editAction)
            }
        }
        Readout { width: parent.width; paletteData: detail.paletteData; label: "分辨率"
            value: detail.quality.width + " × " + detail.quality.height }
        Readout { width: parent.width; paletteData: detail.paletteData; label: "帧率"; value: detail.quality.fps + " fps" }
        Readout { width: parent.width; paletteData: detail.paletteData; label: "码率"; value: detail.quality.bitrateKbps / 1000 + " Mbps" }
    }
}
