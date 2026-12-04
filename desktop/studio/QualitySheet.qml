import QtQuick
import QtQuick.Controls

Popup {
    id: sheet
    objectName: "qualitySheet"
    required property var paletteData
    property Item returnFocus: null
    readonly property bool narrow: parent ? parent.width < 620 : false
    parent: Overlay.overlay
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? (narrow ? parent.height - height - 8 : Math.round((parent.height - height) / 2)) : 0
    width: parent ? (narrow ? parent.width - 16 : Math.min(540, parent.width - 48)) : 0
    height: parent ? Math.min(parent.height - (narrow ? 16 : 32),
                              topPadding + bottomPadding + body.implicitHeight + footer.implicitHeight + 16) : 0
    leftPadding: narrow ? 18 : 28
    rightPadding: leftPadding
    topPadding: narrow ? 16 : 22
    bottomPadding: narrow ? 14 : 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    function focusFirst() {
        resolutionGroup.focusFirst()
    }
    function reveal(item) {
        if (!visible || viewport.height <= 0) return
        const top = item.mapToItem(body, 0, 0).y
        const bottom = top + item.height
        if (top < viewport.contentY) viewport.contentY = Math.max(0, top - 6)
        else if (bottom > viewport.contentY + viewport.height)
            viewport.contentY = Math.min(Math.max(0, viewport.contentHeight - viewport.height),
                                         bottom - viewport.height + 6)
    }
    onOpened: {
        viewport.contentY = 0
        cancelButton.forceActiveFocus(Qt.TabFocusReason)
    }
    onAboutToHide: if (studio.editing) studio.cancelEdit()
    onClosed: if (returnFocus && returnFocus.visible && returnFocus.enabled)
                  returnFocus.forceActiveFocus(Qt.OtherFocusReason)
    Overlay.modal: Rectangle {
        color: sheet.paletteData.scrim
    }
    background: StudioMaterial {
        paletteData: sheet.paletteData
        modalSurface: true
    }

    contentItem: Item {
        Flickable {
            id: viewport
            objectName: "qualityScroll"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: footer.top
            anchors.bottomMargin: 16
            contentWidth: width
            contentHeight: body.implicitHeight
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Column {
                id: body
                width: Math.max(0, viewport.width - 10)
                spacing: 15
                Column {
                    width: parent.width
                    spacing: 5
                    StudioText {
                        width: parent.width
                        text: "画质"
                        typeRole: StudioText.Title
                        strong: true
                        ink: sheet.paletteData.ink
                        wrapMode: Text.Wrap
                    }
                    StudioText {
                        width: parent.width
                        text: studio.selectedIndex >= 0 && studio.selectedIndex < studio.devices.length
                              ? studio.devices[studio.selectedIndex].name : ""
                        textFormat: Text.PlainText
                        typeRole: StudioText.Body
                        ink: sheet.paletteData.muted
                        elide: Text.ElideRight
                    }
                }
                OptionGroup {
                    id: resolutionGroup
                    width: parent.width
                    paletteData: sheet.paletteData
                    heading: "分辨率"
                    kind: "Resolution"
                    choices: sheet.visible ? studio.resolutions : []
                    previousBoundary: saveButton.enabled ? saveButton : cancelButton
                    onFocusEntered: function(item) { sheet.reveal(item) }
                }
                OptionGroup {
                    width: parent.width
                    paletteData: sheet.paletteData
                    heading: "帧率"
                    kind: "Fps"
                    choices: sheet.visible ? studio.frameRates : []
                    onFocusEntered: function(item) { sheet.reveal(item) }
                }
                OptionGroup {
                    width: parent.width
                    paletteData: sheet.paletteData
                    heading: "码率"
                    kind: "Bitrate"
                    choices: sheet.visible ? studio.bitrates : []
                    onFocusEntered: function(item) { sheet.reveal(item) }
                }
            }
        }

        Column {
            id: footer
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            spacing: 10
            Rectangle {
                width: parent.width
                height: 1
                color: sheet.paletteData.line
            }
            StudioText {
                objectName: "qualityError"
                width: parent.width
                visible: text.length > 0
                text: studio.errorText
                textFormat: Text.PlainText
                strong: true
                ink: sheet.paletteData.danger
                wrapMode: Text.Wrap
            }
            Row {
                anchors.right: parent.right
                spacing: 8
                StudioButton {
                    id: cancelButton
                    objectName: "cancelQuality"
                    paletteData: sheet.paletteData
                    variant: "secondary"
                    text: "取消"
                    onClicked: sheet.close()
                    Keys.onTabPressed: function(event) {
                        if (saveButton.enabled) saveButton.forceActiveFocus(Qt.TabFocusReason)
                        else sheet.focusFirst()
                        event.accepted = true
                    }
                }
                StudioButton {
                    id: saveButton
                    objectName: "saveQuality"
                    paletteData: sheet.paletteData
                    variant: "primary"
                    text: "保存"
                    enabled: studio.editing && studio.dirty
                    onClicked: if (studio.saveEdit()) sheet.close()
                    Keys.onTabPressed: function(event) {
                        sheet.focusFirst()
                        event.accepted = true
                    }
                }
            }
        }
    }
}
