import QtQuick
import QtQuick.Controls

Popup {
    id: sheet
    objectName: "sessionSheet"
    required property var paletteData
    property Item returnFocus: null
    property bool adding: false
    readonly property bool savedResult: adding && studioSession.deviceSaved
    readonly property string savedName: savedResult ? (studio.devices[studio.selectedIndex] || {}).name || "" : ""
    property bool visitAfterClose: false
    signal visitDevice(int index)
    property bool confirmStop: false
    property bool detailsOpen: false
    property int selectedApp: -1
    readonly property var catalog: studioSession.apps
    readonly property bool catalogReady: !adding && !studioSession.busy && catalog.length > 0
    readonly property bool singleApp: catalogReady && catalog.length === 1
    readonly property int launchIndex: singleApp ? 0 : selectedApp
    readonly property bool compact: parent ? parent.width < 620 : false
    parent: Overlay.overlay
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? (compact ? parent.height - height - 8 : Math.round((parent.height - height) / 2)) : 0
    width: parent ? (compact ? parent.width - 16 : Math.min(520, parent.width - 48)) : 0
    height: parent ? Math.min(parent.height - (compact ? 16 : 32), body.implicitHeight + padding * 2 +
                              (closeButton.visible ? closeButton.implicitHeight + 10 : 0)) : 0
    padding: compact ? 18 : 26
    modal: true
    focus: true
    closePolicy: studioSession.busy ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onDetailsOpenChanged: studioSession.setLiveMetrics(detailsOpen)
    onSavedResultChanged: if (savedResult) {
        nameField.clear()
        addressField.clear()
        Qt.callLater(function() {
            if (sheet.visible && sheet.savedResult) visitButton.forceActiveFocus(Qt.TabFocusReason)
        })
    }
    function openForDevice(inspectRequested) {
        if (!studioSession.busy) { adding = false; studioSession.reset() }
        open()
        if (inspectRequested === true && !studioSession.preview && !studioSession.busy) studioSession.inspect()
    }
    function openForPair() {
        if (!studioSession.busy) { adding = true; studioSession.reset() }
        open()
    }
    function reveal(item) {
        if (!visible || scroll.height <= 0) return
        const top = item.mapToItem(body, 0, 0).y
        if (top < scroll.contentY) scroll.contentY = Math.max(0, top - 4)
        else if (top + item.height > scroll.contentY + scroll.height)
            scroll.contentY = Math.min(Math.max(0, scroll.contentHeight - scroll.height), top + item.height - scroll.height + 4)
    }
    onOpened: {
        scroll.contentY = 0
        if (nameField.visible) nameField.forceActiveFocus(Qt.TabFocusReason)
        else if (closeButton.visible) closeButton.forceActiveFocus(Qt.TabFocusReason)
    }
    onClosed: {
        const index = visitAfterClose && savedResult ? studio.selectedIndex : -1
        visitAfterClose = false
        nameField.clear(); addressField.clear(); confirmStop = false; selectedApp = -1; detailsOpen = false
        if (!studioSession.busy) studioSession.reset()
        if (index >= 0) visitDevice(index)
        else if (returnFocus && returnFocus.visible && returnFocus.enabled) returnFocus.forceActiveFocus(Qt.OtherFocusReason)
    }
    Shortcut {
        sequence: "Escape"; enabled: sheet.visible && studioSession.busy
        onActivated: {
            if (studioSession.exitRequested) studioSession.answerExit(false)
            else if (studioSession.confirmResume) studioSession.resume(false)
            else sheet.confirmStop = !sheet.confirmStop
        }
    }
    Connections {
        target: studioSession
        function onChanged() { if (!studioSession.busy) sheet.confirmStop = false }
    }
    Overlay.modal: Rectangle { color: sheet.paletteData.scrim }
    background: StudioMaterial {
        paletteData: sheet.paletteData
        modalSurface: true
    }
    component Action: StudioButton {
        width: body.width
        paletteData: sheet.paletteData
        onActiveFocusChanged: if (activeFocus) sheet.reveal(this)
    }
    component Field: TextField {
        width: body.width
        implicitHeight: Math.max(44, contentHeight + 16)
        color: sheet.paletteData.ink
        placeholderTextColor: sheet.paletteData.muted
        Accessible.name: placeholderText
        enabled: !studioSession.busy
        background: Rectangle {
            radius: 10; color: sheet.paletteData.soft
            border.width: parent.activeFocus ? 2 : 1
            border.color: parent.activeFocus ? sheet.paletteData.accent : sheet.paletteData.line
        }
        onActiveFocusChanged: if (activeFocus) sheet.reveal(this)
    }
    contentItem: Item {
        Flickable {
        id: scroll
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
        anchors.bottom: closeButton.visible ? closeButton.top : parent.bottom
        anchors.bottomMargin: closeButton.visible ? 10 : 0
        clip: true; contentWidth: width; contentHeight: body.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        Column {
            id: body
            width: Math.max(0, scroll.width - 8)
            spacing: 9
            StudioText {
                width: parent.width
                text: studioSession.exitRequested ? "结束操作并退出？" : sheet.confirmStop ? "结束本地操作？" :
                      sheet.savedResult ? sheet.savedName : sheet.adding ? "配对设备" : "连接设备"
                typeRole: StudioText.Title; strong: true; ink: sheet.paletteData.ink; wrapMode: Text.Wrap
                Accessible.role: Accessible.StaticText; Accessible.name: sheet.savedResult ? "已保存设备：" + text : text
            }
            StudioText {
                objectName: "sessionTitle"
                width: parent.width; typeRole: StudioText.Label; strong: true; ink: sheet.paletteData.ink
                visible: !sheet.adding || studioSession.title !== "尚未连接"
                text: studioSession.title === "主机可连接" ? "配对身份已核实" : studioSession.title
                wrapMode: Text.Wrap
                Accessible.role: Accessible.StaticText; Accessible.name: text
            }
            StudioText {
                width: parent.width; ink: sheet.paletteData.muted
                visible: studioSession.detail.length > 0 && studioSession.title !== "主机可连接" &&
                         (!studioSession.rendered || sheet.detailsOpen || studioSession.title !== "正在串流")
                text: studioSession.detail; wrapMode: Text.Wrap
                Accessible.role: Accessible.StaticText; Accessible.name: text; Accessible.ignored: !visible
            }
            Field { id: nameField; objectName: "sessionPairName"; placeholderText: "设备名称"; maximumLength: 64; visible: sheet.adding && !studioSession.busy && !sheet.savedResult }
            Field { id: addressField; objectName: "sessionPairAddress"; placeholderText: "已知私网名称或地址"; maximumLength: 253; visible: nameField.visible; inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText }
            Action {
                objectName: "sessionPairStart"; text: "开始配对"; variant: "primary"; visible: nameField.visible
                enabled: !studioSession.preview && nameField.text.trim().length > 0 && addressField.text.trim().length > 0
                onClicked: studioSession.pair(nameField.text, addressField.text, false)
            }
            Action {
                objectName: "sessionImport"; text: "验证已有配对"; visible: nameField.visible
                enabled: !studioSession.preview && nameField.text.trim().length > 0 && addressField.text.trim().length > 0
                onClicked: studioSession.pair(nameField.text, addressField.text, true)
            }
            Action {
                id: visitButton; objectName: "sessionVisitDevice"; text: "查看设备"; glyph: "display"; variant: "primary"
                visible: sheet.savedResult
                onClicked: { sheet.visitAfterClose = true; sheet.close() }
            }
            StudioText {
                objectName: "sessionPin"; width: parent.width
                visible: studioSession.pin.length > 0; text: studioSession.pin
                typeRole: StudioText.Page; strong: true; ink: sheet.paletteData.accent
                horizontalAlignment: Text.AlignHCenter
                Accessible.role: Accessible.StaticText
                Accessible.name: "请在被控电脑上输入本次配对码 " + text
            }
            Action {
                objectName: "sessionInspect"; text: "核实身份与应用"
                visible: !sheet.adding && !studioSession.busy && !sheet.catalogReady
                enabled: !studioSession.preview && studio.selectedIndex >= 0
                onClicked: { sheet.selectedApp = -1; studioSession.inspect() }
            }
            Row {
                width: body.width; spacing: 12; visible: sheet.singleApp
                Rectangle {
                    width: 40; height: 40; radius: 12; color: sheet.paletteData.tint
                    anchors.verticalCenter: parent.verticalCenter
                    Glyph { anchors.centerIn: parent; width: 22; height: 22; name: "display"; ink: sheet.paletteData.accent }
                }
                StudioText {
                    width: Math.max(1, parent.width - 52); anchors.verticalCenter: parent.verticalCenter
                    text: sheet.singleApp ? sheet.catalog[0] : ""
                    typeRole: StudioText.Section; strong: true; ink: sheet.paletteData.ink; wrapMode: Text.Wrap
                    Accessible.role: Accessible.StaticText; Accessible.name: text
                }
            }
            ListView {
                id: apps; objectName: "sessionApps"
                visible: count > 1
                width: body.width; height: Math.min(contentHeight, 172)
                clip: true; boundsBehavior: Flickable.StopAtBounds
                model: sheet.catalogReady && !sheet.singleApp ? sheet.catalog : []
                currentIndex: -1; spacing: 4
                onCountChanged: sheet.selectedApp = -1
                delegate: RadioButton {
                    id: choice
                    required property int index
                    required property string modelData
                    objectName: "sessionApp" + index
                    width: apps.width - 8; text: modelData
                    checked: sheet.selectedApp === index
                    focusPolicy: Qt.StrongFocus; hoverEnabled: true
                    leftPadding: 14; rightPadding: 14; topPadding: 6; bottomPadding: 6
                    implicitHeight: Math.max(44, contentItem.implicitHeight + topPadding + bottomPadding)
                    Accessible.name: modelData
                    background: Rectangle {
                        radius: 13
                        color: choice.down ? sheet.paletteData.press : choice.checked ? sheet.paletteData.tint :
                               choice.hovered ? sheet.paletteData.soft : sheet.paletteData.panel
                        border.width: choice.visualFocus ? 2 : 1
                        border.color: choice.checked || choice.visualFocus ? sheet.paletteData.accent : sheet.paletteData.line
                    }
                    indicator: Rectangle {
                        width: 20; height: 20; radius: 10; anchors.verticalCenter: parent.verticalCenter
                        x: choice.mirrored ? choice.leftPadding : choice.width - choice.rightPadding - width
                        color: choice.checked ? sheet.paletteData.accent : sheet.paletteData.panel
                        border.color: choice.checked ? sheet.paletteData.accent : sheet.paletteData.muted
                        Glyph { anchors.centerIn: parent; width: 14; height: 14; visible: choice.checked; name: "check"; ink: sheet.paletteData.buttonInk }
                    }
                    contentItem: StudioText {
                        text: choice.text; strong: choice.checked; ink: sheet.paletteData.ink
                        leftPadding: choice.mirrored ? 30 : 0; rightPadding: choice.mirrored ? 0 : 30
                        elide: Text.ElideRight
                    }
                    onClicked: sheet.selectedApp = index
                    onActiveFocusChanged: if (activeFocus) { apps.positionViewAtIndex(index, ListView.Contain); sheet.reveal(this) }
                }
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            }
            Action {
                objectName: "sessionLaunch"; variant: "primary"
                visible: sheet.catalogReady && !(sheet.singleApp && studioSession.retryable)
                glyph: "link"
                text: sheet.singleApp ? (sheet.catalog[0] === "Desktop" ? "进入桌面" : "打开应用") : "连接所选应用"
                enabled: sheet.launchIndex >= 0 && sheet.launchIndex < sheet.catalog.length
                Accessible.ignored: !visible || !enabled
                onClicked: studioSession.launch(sheet.launchIndex)
            }
            StudioText {
                objectName: "sessionShortcut"; width: parent.width
                visible: sheet.catalogReady && !studioSession.confirmResume
                text: "全屏断开：Ctrl + Alt + Shift + Q"; ink: sheet.paletteData.muted
                wrapMode: Text.Wrap; Accessible.role: Accessible.StaticText; Accessible.name: text
            }
            Action {
                objectName: "sessionDetails"; text: "连接详情"; glyph: "sliders"; variant: "ghost"
                visible: (sheet.catalogReady || studioSession.rendered) && !sheet.confirmStop && !studioSession.exitRequested
                chosen: sheet.detailsOpen; Accessible.checkable: true; Accessible.checked: chosen
                onClicked: sheet.detailsOpen = !sheet.detailsOpen
            }
            Action {
                objectName: "sessionRefreshCatalog"; visible: sheet.catalogReady && sheet.detailsOpen
                text: "重新核实应用目录"; glyph: "refresh"
                onClicked: { sheet.selectedApp = -1; studioSession.inspect() }
            }
            Action {
                objectName: "sessionSoftwareDecoder"; visible: sheet.catalogReady && sheet.detailsOpen && studioSession.canChooseSoftware
                chosen: studioSession.softwareDecoder
                text: chosen ? "✓ 本次使用软件解码" : "本次使用软件解码"
                Accessible.checkable: true; Accessible.checked: chosen
                Accessible.name: "本次使用软件解码"
                onClicked: studioSession.setSoftwareDecoder(!studioSession.softwareDecoder)
            }
            StudioText {
                width: parent.width; ink: sheet.paletteData.muted; wrapMode: Text.Wrap
                visible: studioSession.rendered && sheet.detailsOpen
                text: !visible ? "" : (studioSession.firstRenderSample.state === "resumed" ? "恢复" : "连接")
                    + "首个统计窗口：" + studioSession.firstRenderSample.rendered_frames + " 帧 / "
                    + studioSession.firstRenderSample.sample_duration_us + " 微秒"
                Accessible.role: Accessible.StaticText; Accessible.name: text
            }
            Action {
                objectName: "sessionRetrySoftware"; text: "本次用软件解码重试"
                variant: "primary"
                visible: !sheet.adding && studioSession.softwareRetryAvailable
                onClicked: studioSession.retryWithSoftware()
            }
            Action {
                objectName: "sessionRetry"; text: "重新核实并重试"; visible: !sheet.adding && studioSession.retryable
                variant: sheet.singleApp && !studioSession.softwareRetryAvailable ? "primary" : "secondary"
                onClicked: studioSession.retry()
            }
            Action {
                objectName: "sessionResume"; text: "继续同一会话"; variant: "primary"
                visible: studioSession.confirmResume && !studioSession.exitRequested
                onClicked: studioSession.resume(true)
            }
            Action {
                objectName: "sessionDecline"; text: "保留远端原状"; visible: studioSession.confirmResume && !studioSession.exitRequested
                onClicked: studioSession.resume(false)
            }
            Action {
                objectName: "sessionDisconnect"; text: studioSession.exitRequested ? "结束本地操作并退出" :
                        sheet.confirmStop ? "确认结束本地操作" : studioSession.rendered ? "断开本地连接" : "取消操作"
                visible: studioSession.busy && (studioSession.exitRequested || !studioSession.confirmResume)
                enabled: !studioSession.stopping
                onClicked: {
                    if (studioSession.exitRequested) studioSession.answerExit(true)
                    else if (sheet.confirmStop) studioSession.cancel()
                    else sheet.confirmStop = true
                }
            }
        }
        }
        StudioButton {
            id: closeButton; objectName: "sessionClose"; paletteData: sheet.paletteData
            anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
            text: studioSession.busy ? "继续使用" : "关闭"
            visible: !studioSession.busy || studioSession.exitRequested || sheet.confirmStop
            onClicked: {
                if (studioSession.exitRequested) studioSession.answerExit(false)
                else if (sheet.confirmStop) sheet.confirmStop = false
                else sheet.close()
            }
        }
    }
}
