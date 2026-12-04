import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

Rectangle {
    id: root
    objectName: "studioRoot"
    implicitWidth: 1180; implicitHeight: 800; color: theme.bg
    property int page: 0
    property bool deviceOpened: false
    property int devicePage: 0
    property string panelError: ""
    readonly property bool compact: width < 870
    readonly property real gutter: compact ? (width < 470 ? 16 : 25) : 32
    readonly property var sections: [
        {title: "工作台", glyph: "grid", wide: "overviewNav", small: "compactOverview"},
        {title: "设备库", glyph: "devices", wide: "devicesNav", small: "compactDevices"},
        {title: "设置", glyph: "sliders", wide: "appearanceNav", small: "compactAppearance"}
    ]
    readonly property var entries: studio.devices
    readonly property int deviceCount: entries.length
    readonly property bool hasDevice: studio.selectedIndex >= 0 && studio.selectedIndex < deviceCount
    readonly property string deviceName: hasDevice ? entries[studio.selectedIndex].name : ""
    readonly property int pageSize: 12
    readonly property int pageCount: Math.ceil(deviceCount / pageSize)
    readonly property int firstDevice: Math.max(0, Math.min(devicePage, pageCount - 1)) * pageSize
    readonly property bool split: stages.width >= 700 * Math.max(1, Qt.application.font.pointSize / 12)
    readonly property bool detailOnly: page === 1 && !split && deviceOpened && hasDevice
    readonly property bool sheetVisible: (sheetHost.item && sheetHost.item.visible) || (sessionHost.item && sessionHost.item.visible) || false
    onPageCountChanged: devicePage = Math.max(0, Math.min(devicePage, pageCount - 1))
    StudioPalette { id: theme }
    Rectangle {
        anchors.fill: parent; visible: !theme.solid
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: theme.ambient }
            GradientStop { position: .64; color: theme.bg }
        }
    }

    function navigate(nextPage) {
        if (sheetVisible || studioSession.busy || nextPage < 0 || nextPage >= sections.length) return
        panelError = ""
        deviceOpened = false
        page = nextPage
        scroll.contentY = 0
    }
    function inspectDevice(index) {
        if (sheetVisible || studioSession.busy || !studio.selectDevice(index)) return
        navigate(1)
        devicePage = Math.floor(index / pageSize)
        deviceOpened = true
        Qt.callLater(function() {
            if (root.page !== 1 || !root.deviceOpened || !detail.item) return
            detail.item.focusPrimary()
        })
    }
    function returnToList() {
        deviceOpened = false
        Qt.callLater(function() {
            const row = devices.itemAt(studio.selectedIndex - root.firstDevice)
            if (row) { row.forceActiveFocus(Qt.BacktabFocusReason); root.revealFocus(row) }
        })
    }
    function revealFocus(item) {
        if (!item || !item.visualFocus || sheetVisible) return
        let ancestor = item.parent
        while (ancestor && ancestor !== stages) ancestor = ancestor.parent
        if (!ancestor) return
        const top = item.mapToItem(scroll.contentItem, 0, 0).y
        if (top < scroll.contentY) scroll.contentY = Math.max(0, top - 8)
        else if (top + item.height > scroll.contentY + scroll.height)
            scroll.contentY = Math.max(0, Math.min(scroll.contentHeight - scroll.height, top + item.height - scroll.height + 8))
    }
    Connections {
        target: root.Window.window
        function onActiveFocusItemChanged() { if (target) root.revealFocus(target.activeFocusItem) }
    }
    Connections {
        target: studioSession
        function onShowCloseConfirmation() { root.showSessionForClose() }
    }
    function showSessionForClose() {
        sessionHost.prepare()
        if (sessionHost.item && !sessionHost.item.visible) sessionHost.item.openForDevice()
    }
    function openSession(pair, sourceItem) {
        if (sheetVisible || studio.editing || studioSession.busy || (!pair && !hasDevice)) return
        sessionHost.prepare()
        if (!sessionHost.item) { panelError = "无法打开连接面板"; return }
        panelError = ""
        sessionHost.item.returnFocus = sourceItem
        if (pair) sessionHost.item.openForPair()
        else sessionHost.item.openForDevice(true)
    }
    function editQuality(sourceItem) {
        if (sheetVisible || studioSession.busy || !hasDevice || studio.editing) return
        sheetHost.prepare()
        if (!sheetHost.item || !studio.beginEdit()) {
            sheetHost.active = false
            panelError = "无法打开画质设置"
            return
        }
        panelError = ""
        sheetHost.item.returnFocus = sourceItem
        sheetHost.item.open()
    }
    Keys.onEscapePressed: function(event) {
        if (sheetVisible || studioSession.busy || page === 0) { event.accepted = false; return }
        if (detailOnly) returnToList()
        else {
            navigate(0)
            const first = compact ? compactTabs.itemAt(0) : wideTabs.itemAt(0)
            if (first) first.forceActiveFocus(Qt.BacktabFocusReason)
        }
        event.accepted = true
    }

    component Brand: Row {
        spacing: 11
        Image { anchors.verticalCenter: parent.verticalCenter; width: 36; height: 36
            source: "StudioMark.svg"; sourceSize: Qt.size(72, 72); Accessible.ignored: true }
        StudioText { anchors.verticalCenter: parent.verticalCenter; text: "远岚"; typeRole: StudioText.Section
            strong: true; ink: theme.ink }
    }
    Item {
        id: sidebar
        visible: !root.compact
        anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
        width: visible ? Math.min(216, Math.round(root.width * .22)) : 0
        StudioMaterial {
            anchors.fill: parent; anchors.margins: 14; anchors.rightMargin: 0
            paletteData: theme; radius: 23
        }
        Brand { x: 33; y: 34 }
        Item {
            id: tabs
            x: 24; y: 106; width: parent.width - x - 10
            readonly property int rowHeight: Math.max(46, Math.ceil(Qt.application.font.pointSize * 2) + 12)
            readonly property int gap: 6
            height: root.sections.length * (rowHeight + gap) - gap
            Column {
                width: parent.width; spacing: tabs.gap
                Repeater {
                    id: wideTabs; model: sidebar.visible ? root.sections : []
                    StudioButton {
                        required property var modelData
                        required property int index
                        width: tabs.width; height: tabs.rowHeight
                        objectName: modelData.wide; text: modelData.title; glyph: modelData.glyph
                        paletteData: theme; variant: "nav"; chosen: root.page === index
                        Accessible.description: chosen ? "当前页面" : "切换页面"
                        onClicked: root.navigate(index)
                    }
                }
            }
        }
    }
    ColumnLayout {
        anchors.left: sidebar.right; anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
        spacing: 0
        RowLayout {
            visible: root.compact; Layout.fillWidth: true; Layout.leftMargin: root.gutter; Layout.rightMargin: root.gutter
            Layout.topMargin: 14; Layout.bottomMargin: 4; spacing: 8
            Brand {}
            Item { Layout.fillWidth: true }
            StudioText { visible: studio.demo; text: "演示"; ink: theme.muted; typeRole: StudioText.Caption }
        }
        Flickable {
            id: scroll; objectName: "workspaceScroll"
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; contentWidth: width; contentHeight: stages.height + 2 * stages.y
            boundsBehavior: Flickable.StopAtBounds; flickableDirection: Flickable.VerticalFlick
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            Column {
                id: stages
                x: Math.round((scroll.width - width) / 2); y: root.compact ? 12 : 34
                width: Math.min(1060, scroll.width - 2 * root.gutter); spacing: root.compact ? 20 : 27
                RowLayout {
                    visible: !root.detailOnly; width: parent.width; spacing: 6
                    StudioText { Layout.fillWidth: true; text: root.sections[root.page].title
                        typeRole: root.page === 0 ? StudioText.Section : StudioText.Page; strong: true
                        ink: root.page === 0 ? theme.muted : theme.ink; wrapMode: Text.Wrap }
                    StudioText { visible: !root.compact && studio.demo; text: "演示"; ink: theme.muted; typeRole: StudioText.Caption }
                    StudioButton {
                        id: refresh; objectName: "refreshAction"; visible: root.page === 1
                        glyph: "refresh"; text: ""; Accessible.name: "刷新设备库"; paletteData: theme; compact: true
                        onClicked: if (!studioSession.busy) studio.refresh()
                    }
                    StudioButton {
                        id: add; objectName: "addDeviceAction"
                        visible: root.page === 1 || (root.page === 0 && root.hasDevice)
                        glyph: "plus"; text: root.compact && root.page === 1 && root.width < 460 ? "" : "配对设备"
                        Accessible.name: "配对设备"; compact: true; paletteData: theme
                        enabled: !studioSession.busy && (root.hasDevice || !studio.errorText)
                        onClicked: root.openSession(true, add)
                    }
                }
                StudioButton {
                    objectName: "backToDevices"; visible: root.detailOnly
                    glyph: "back"; text: "设备库"; paletteData: theme; variant: "ghost"; compact: true
                    onClicked: root.returnToList()
                }
                StudioText {
                    width: parent.width; visible: text.length > 0 && !root.sheetVisible
                    text: studio.errorText || root.panelError; wrapMode: Text.Wrap; ink: theme.danger
                    Accessible.role: Accessible.StaticText; Accessible.name: text; Accessible.ignored: !visible
                }
                Loader {
                    id: overview; width: parent.width; active: root.page === 0; visible: active
                    sourceComponent: HeroCard {
                        paletteData: theme; hasDevice: root.hasDevice; deviceName: root.deviceName
                        preset: root.hasDevice ? studio.quality.height + "p · " + studio.quality.fps + " fps · " + studio.quality.bitrateKbps / 1000 + " Mbps" : ""
                        onEditRequested: function(sourceItem) { root.editQuality(sourceItem) }
                        onActivated: function(sourceItem) {
                            if (root.hasDevice) root.inspectDevice(studio.selectedIndex)
                            else root.openSession(true, sourceItem)
                        }
                    }
                }
                Item {
                    id: library
                    visible: root.page === 1 || (root.page === 0 && root.deviceCount > 1)
                    width: parent.width; height: Math.max(list.visible ? list.height : 0, detail.visible ? detail.height : 0)
                    Column {
                        id: list
                        visible: !root.detailOnly; spacing: 12
                        width: root.page === 1 && root.split && root.hasDevice ? Math.round(parent.width * .40) : parent.width
                        StudioText {
                            visible: root.page === 0; width: parent.width
                            text: "其他设备"; typeRole: StudioText.Section; strong: true; ink: theme.ink
                        }
                        RowLayout {
                            visible: root.page === 1 && root.pageCount > 1; width: parent.width; spacing: 3
                            StudioText { Layout.fillWidth: true; text: (root.devicePage + 1) + " / " + root.pageCount
                                typeRole: StudioText.Caption; ink: theme.muted; wrapMode: Text.Wrap }
                            StudioButton { objectName: "previousDevicePage"; text: "上一页"; compact: true
                                paletteData: theme; enabled: root.firstDevice > 0; onClicked: root.devicePage-- }
                            StudioButton { objectName: "nextDevicePage"; text: "下一页"; compact: true
                                paletteData: theme; enabled: root.firstDevice + root.pageSize < root.deviceCount; onClicked: root.devicePage++ }
                        }
                        GridLayout {
                            width: parent.width
                            columns: root.page === 0 && width >= 640 ? 2 : 1
                            rowSpacing: 8; columnSpacing: 12
                            Repeater {
                                id: devices
                                model: !library.visible || !list.visible ? 0 : root.page === 0 ? Math.min(2, root.deviceCount - 1)
                                       : Math.min(root.pageSize, root.deviceCount - root.firstDevice)
                                DeviceTile {
                                    required property int index
                                    Layout.fillWidth: true; Layout.preferredWidth: 1
                                    paletteData: theme; deviceIndex: root.page === 0 ? index + (index >= studio.selectedIndex ? 1 : 0) : root.firstDevice + index
                                    deviceName: (root.entries[deviceIndex] || {}).name || ""
                                    chosen: deviceIndex === studio.selectedIndex
                                    onPicked: root.inspectDevice(deviceIndex)
                                }
                            }
                        }
                        StudioText { visible: root.page === 1 && !root.deviceCount && !studio.errorText
                            text: "尚无设备"; width: parent.width; ink: theme.muted; typeRole: StudioText.Label }
                    }
                    Loader {
                        id: detail; active: root.page === 1 && root.hasDevice && (root.split || root.deviceOpened); visible: active
                        x: root.split ? list.width + 28 : 0; width: parent.width - x
                        sourceComponent: LibraryDetail {
                            paletteData: theme; deviceName: root.deviceName
                            onEditRequested: function(sourceItem) { root.editQuality(sourceItem) }
                            onConnectRequested: function(sourceItem) { root.openSession(false, sourceItem) }
                        }
                    }
                }
                Loader {
                    width: Math.min(parent.width, 660); active: root.page === 2; visible: active
                    sourceComponent: Column {
                        spacing: 12
                        StudioText { text: "外观"; typeRole: StudioText.Section; strong: true; ink: theme.ink }
                        Rectangle {
                            width: parent.width; height: preferenceList.height + 12
                            radius: 8; color: theme.panel; border.color: theme.line
                            Column {
                                id: preferenceList; x: 6; y: 6; width: parent.width - 12
                                PreferenceRow { objectName: "darkMode"; width: parent.width; paletteData: theme; glyph: "moon"
                                    heading: "深色外观"; caption: "切换工作台配色"; value: studioPrefs.darkMode; onRequested: function(value) { studioPrefs.darkMode = value } }
                                PreferenceRow { objectName: "reduceMotion"; width: parent.width; paletteData: theme; glyph: "motion"
                                    heading: "减少动态效果"; caption: "保留按下反馈，关闭过渡动画"; value: studioPrefs.reducedMotion; onRequested: function(value) { studioPrefs.reducedMotion = value } }
                                PreferenceRow { objectName: "solidSurface"; width: parent.width; paletteData: theme; glyph: "layers"
                                    heading: "减少透明度"; caption: "使用实色表面"; value: studioPrefs.solidSurfaces; onRequested: function(value) { studioPrefs.solidSurfaces = value } }
                                PreferenceRow { objectName: "highContrast"; width: parent.width; paletteData: theme; glyph: "contrast"
                                    heading: "增强对比度"; caption: "增强文字与边界对比，使用实色表面"; value: studioPrefs.highContrast; onRequested: function(value) { studioPrefs.highContrast = value } }
                            }
                        }
                        StudioButton {
                            objectName: "openConsoleAction"; visible: !studio.demo && studioLauncher.available
                            glyph: "northeast"; text: "原生控制台"; paletteData: theme
                            Accessible.description: "切换到原生控制台并关闭工作台，不会发起连接"
                            onClicked: if (!studioLauncher.openConsole()) root.panelError = studioLauncher.errorText
                        }
                    }
                }
            }
        }
        StudioMaterial {
            id: compactNav
            visible: root.compact; paletteData: theme
            Layout.fillWidth: true; Layout.maximumWidth: 520; Layout.alignment: Qt.AlignHCenter
            Layout.leftMargin: root.gutter; Layout.rightMargin: root.gutter
            Layout.topMargin: 4; Layout.bottomMargin: 12
            implicitHeight: dock.implicitHeight + 10
            readonly property real step: (dock.width + dock.spacing) / root.sections.length
            property real selection: root.page
            Behavior on selection {
                enabled: compactNav.visible && !theme.reducedMotion
                SmoothedAnimation { velocity: 8; maximumEasingTime: 120 }
            }
            Rectangle {
                x: dock.x + compactNav.selection * compactNav.step; y: dock.y
                width: compactNav.step - dock.spacing; height: dock.height
                radius: height / 2; color: theme.tint
            }
            RowLayout {
                id: dock
                x: 5; y: 5; width: parent.width - 10; spacing: 3
                Repeater {
                    id: compactTabs; model: root.compact ? root.sections : []
                    StudioButton {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredWidth: 1
                        resting: "transparent"
                        paletteData: theme; variant: "segment"; compact: true; chosen: root.page === index
                        objectName: modelData.small; text: modelData.title; glyph: modelData.glyph
                        Accessible.description: chosen ? "当前页面" : "切换页面"
                        onClicked: root.navigate(index)
                    }
                }
            }
        }
    }
    Loader {
        id: sheetHost; active: false
        function prepare() {
            if (!active) { setSource("QualitySheet.qml", {paletteData: theme}); active = true }
        }
        function releaseClosed() { if (item && !item.visible && !studio.editing) { active = false; source = "" } }
        Connections { target: sheetHost.item; function onClosed() { Qt.callLater(sheetHost.releaseClosed) } }
    }
    Loader {
        id: sessionHost; active: false
        function prepare() {
            if (!active) { setSource("SessionSheet.qml", {paletteData: theme}); active = true }
        }
        function releaseClosed() { if (item && !item.visible && !studioSession.busy) { active = false; source = "" } }
        Connections {
            target: sessionHost.item
            function onVisitDevice(index) { root.inspectDevice(index) }
            function onClosed() { Qt.callLater(sessionHost.releaseClosed) }
        }
    }
}
