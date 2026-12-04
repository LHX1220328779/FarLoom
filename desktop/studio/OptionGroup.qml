import QtQuick

Column {
    id: group
    required property var paletteData
    required property string heading
    required property string kind
    required property var choices
    property Item previousBoundary: null
    signal focusEntered(Item item)
    spacing: 8
    function focusFirst() {
        const first = chips.itemAt(0)
        if (first) first.forceActiveFocus(Qt.TabFocusReason)
    }

    StudioText {
        width: parent.width
        text: group.heading
        typeRole: StudioText.Label
        strong: true
        ink: group.paletteData.ink
        wrapMode: Text.Wrap
    }

    Flow {
        width: parent.width
        spacing: 6
        Repeater {
            id: chips
            model: group.choices
            StudioButton {
                id: chip
                required property var modelData
                required property int index
                readonly property bool resolution: group.kind === "Resolution"
                objectName: "choose" + group.kind + (resolution ? modelData.width + "x" + modelData.height : modelData.value)
                paletteData: group.paletteData
                variant: "option"
                compact: true
                width: Math.min(implicitWidth, group.width)
                chosen: resolution ? studio.quality.width === modelData.width && studio.quality.height === modelData.height
                                    : (group.kind === "Fps" ? studio.quality.fps : studio.quality.bitrateKbps) === modelData.value
                text: (chosen ? "✓ " : "") + modelData.label
                Accessible.name: group.heading + " " + modelData.label + (chosen ? "，已选中" : "")
                onClicked: {
                    if (resolution) studio.setResolution(modelData.width, modelData.height)
                    else if (group.kind === "Fps") studio.setFps(modelData.value)
                    else studio.setBitrate(modelData.value)
                }
                onActiveFocusChanged: if (activeFocus) group.focusEntered(chip)
                Keys.onBacktabPressed: function(event) {
                    if (index === 0 && group.previousBoundary) {
                        group.previousBoundary.forceActiveFocus(Qt.BacktabFocusReason)
                        event.accepted = true
                    } else {
                        event.accepted = false
                    }
                }
            }
        }
    }
}
