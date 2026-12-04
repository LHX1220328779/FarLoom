import QtQuick
import QtQuick.Controls

Button {
    id: button
    required property var paletteData
    property string variant: "secondary"
    property string glyph: ""
    property bool chosen: false
    property bool compact: false
    property bool textOnly: glyph === ""
    readonly property bool nav: variant === "nav"
    readonly property bool segment: variant === "segment"
    readonly property bool primary: variant === "primary"
    readonly property color foreground: primary ? paletteData.buttonInk :
            chosen ? paletteData.accent : (nav || segment || variant === "ghost" ? paletteData.muted : paletteData.ink)
    property color resting: primary ? paletteData.action : chosen ? paletteData.tint :
            nav || segment || variant === "ghost" ? "transparent" : paletteData.panel
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    padding: 0
    leftPadding: segment ? 4 : compact ? 11 : 16
    rightPadding: leftPadding
    topPadding: 5; bottomPadding: 5
    implicitHeight: Math.max(segment ? 51 : 44, contentItem.implicitHeight + topPadding + bottomPadding)
    implicitWidth: Math.max(44, contentItem.implicitWidth + leftPadding + rightPadding)
    opacity: enabled ? 1 : .55
    Accessible.name: text
    ToolTip.visible: hovered && !text && Accessible.name.length > 0
    ToolTip.text: Accessible.name
    ToolTip.delay: 500
    background: Rectangle {
        radius: button.nav || button.segment || button.primary || !button.text ? height / 2 : 8
        color: button.down ? (button.primary ? Qt.darker(button.resting, 1.12) : button.paletteData.press) :
               button.hovered && button.primary ? Qt.lighter(button.resting, 1.08) :
               button.hovered && !button.chosen ? button.paletteData.soft : button.resting
        border.width: button.visualFocus ? 2 : (button.variant === "secondary" || button.variant === "option" || button.paletteData.highContrast ? 1 : 0)
        border.color: button.visualFocus ? (button.primary ? button.paletteData.buttonInk : button.paletteData.accent) :
                      button.chosen ? button.paletteData.accent : button.paletteData.line
    }
    contentItem: Item {
        id: content
        readonly property int iconSize: button.textOnly ? 0 : 18
        readonly property int leading: !button.textOnly && button.text ? 26 : iconSize
        readonly property int naturalTextWidth: Math.ceil(textMetrics.advanceWidth) + (button.text ? 2 : 0)
        implicitWidth: button.segment ? Math.max(iconSize, naturalTextWidth) : leading + naturalTextWidth
        implicitHeight: button.segment ? iconSize + 3 + label.implicitHeight : Math.max(iconSize, label.implicitHeight)
        TextMetrics { id: textMetrics; text: label.text; font: label.font }
        Item {
            x: button.nav ? 0 : Math.max(0, (parent.width - width) / 2)
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(content.implicitWidth, content.width)
            height: content.implicitHeight
            Glyph {
                x: button.segment ? (parent.width - width) / 2 : 0
                y: button.segment ? 0 : (parent.height - height) / 2
                width: content.iconSize; height: width
                visible: !button.textOnly; name: button.glyph; ink: button.foreground
            }
            StudioText {
                id: label
                x: button.segment ? 0 : content.leading
                y: button.segment ? content.iconSize + 3 : (parent.height - height) / 2
                width: Math.max(0, parent.width - x)
                horizontalAlignment: button.segment ? Text.AlignHCenter : Text.AlignLeft
                text: button.text; strong: button.chosen || button.primary
                typeRole: button.segment ? StudioText.Caption : StudioText.Body
                ink: button.foreground
                elide: width < content.naturalTextWidth ? Text.ElideRight : Text.ElideNone
            }
        }
    }
}
