pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Qt.labs.platform as Platform
import HostPowerController 1.0

import ComputerModel 1.0
import ComputerManager 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0

import "../theme"
import ".."

// 主窗口核心工作区：240 dp 左侧栏 + 右侧设备详情 / 全部设备 / 四标签设置页
// 与活动串流会话生命周期解耦：页面切换绝不销毁活动 Session
FocusScope {
    id: root

    property var launchController: null
    property string activeSection: "device" // "device" | "allDevices" | "settings"
    property string selectedDeviceId: ""
    property var devicesList: []
    property var launchDisplayTargetByUuid: ({})
    property string streamStageText: ""
    property bool pollingActive: false
    property bool trayIntegrationAvailable: true

    readonly property var selectedDevice: findDeviceById(selectedDeviceId)
    readonly property bool isSettingsActive: activeSection === "settings"
    readonly property Item settingsViewItem: settingsPage

    // The launcher and tool controllers share a host UUID, never a cached model row.
    readonly property var orderStore: typeof deviceToolOrderStore !== "undefined" ? deviceToolOrderStore : null
    readonly property var power: typeof hostPowerController !== "undefined" ? hostPowerController : null
    readonly property var transfers: typeof fileTransferController !== "undefined" ? fileTransferController : null
    readonly property var tools: {
        const device = selectedDevice
        const result = []
        const order = orderStore ? orderStore.order : []
        for (const id of order) {
            const meta = orderStore.toolMetadata(id)
            result.push({id: id, label: meta.label, icon: meta.icon, enabled: toolEnabled(id, device)})
        }
        return result
    }

    function toolEnabled(id, device) {
        if (!device || !device.hostUuid)
            return false
        switch (id) {
        case "file_transfer": return !!(transfers && device.online && device.paired)
        case "restart_host":
        case "shutdown_host": return !!(power && !power.busy && device.online && device.paired)
        case "diagnostics": return !!device.online
        case "wake_on_lan": return !device.online && !!device.wakeable
        case "select_address":
        case "display_target": return true
        default: return false
        }
    }

    function notice(title, message) {
        infoErrorDialog.title = title
        infoErrorDialog.messageText = message
        infoErrorDialog.open()
    }

    function triggerTool(id) {
        const device = findDeviceById(selectedDeviceId)
        if (!toolEnabled(id, device))
            return
        const uuid = device.hostUuid
        const row = computerModel.indexOfHostUuid(uuid)
        if (row < 0)
            return
        switch (id) {
        case "file_transfer":
            transfers.openForHost(uuid, device.name)
            transferWindow.show()
            transferWindow.raise()
            transferWindow.requestActivate()
            break
        case "restart_host":
        case "shutdown_host":
            powerConfirm.openForHost(uuid, device.name,
                                    id === "restart_host" ? HostPowerController.Restart : HostPowerController.Shutdown)
            break
        case "diagnostics":
            diagnosticsDialog.hostName = device.name
            diagnosticsDialog.loading = true
            diagnosticsDialog.resultSummary = ""
            diagnosticsDialog.open()
            computerModel.testConnectionForComputer(row)
            break
        case "wake_on_lan":
            computerModel.wakeComputer(row)
            ToolTip.show("已向“" + device.name + "”发送网络唤醒 (WOL) 魔术包", 3000)
            break
        case "select_address": openAddressDialogForDevice(device); break
        case "display_target": openDisplayConfigForDevice(device); break
        }
    }

    function setBackgroundSource(source) {
        if (source === StreamingPreferences.BGS_LOCAL) {
            localWallpaper.open()
            return
        }
        if (source === StreamingPreferences.BGS_API && !StreamingPreferences.backgroundImageApi.trim())
            StreamingPreferences.backgroundImageApi = "https://www.bing.com/HPImageArchive.aspx?format=js&idx=0&n=1&mkt=zh-CN"
        StreamingPreferences.backgroundSource = source
        StreamingPreferences.backgroundSetupCompleted = true
        StreamingPreferences.save()
    }

    signal addHostRequested()
    signal launchSessionReady(string hostUuid, var requestToken, var sessionObj, string appName, bool isResume)
    signal requestRefreshPolling()
    signal settingsActivatedChanged(bool active)

    function findDeviceById(uuid) {
        if (!uuid || !devicesList) {
            return null
        }
        for (var i = 0; i < devicesList.length; ++i) {
            if (devicesList[i].id === uuid) {
                return devicesList[i]
            }
        }
        return null
    }

    function openSettings(tabIndex) {
        activeSection = "settings"
        if (tabIndex !== undefined && tabIndex >= 0 && settingsPage.setTabIndex) {
            settingsPage.setTabIndex(tabIndex)
        }
        settingsPage.forceActiveFocus(Qt.TabFocusReason)
    }

    function openAllDevices() {
        activeSection = "allDevices"
    }

    function openSearchInSettings() {
        if (activeSection !== "settings") {
            activeSection = "settings"
        }
        Qt.callLater(function() {
            if (settingsPage.openSearch) {
                settingsPage.openSearch()
            }
        })
    }

    function refreshHosts() {
        root.requestRefreshPolling()
        rebuildDevices()
    }

    function activeSessionUuid() {
        if (!launchController) {
            return ""
        }
        return launchController.activeSessionHostUuid ? String(launchController.activeSessionHostUuid) : ""
    }

    function isHostStreaming(uuid) {
        if (!launchController || !uuid) {
            return false
        }
        return Boolean(launchController.sessionConnected) && activeSessionUuid() === uuid
    }

    function isHostConnecting(uuid) {
        if (!launchController || !uuid) {
            return false
        }
        if (launchController.sessionConnected) {
            return false
        }
        var st = launchController.state
        var targetUuid = launchController.hostUuid ? String(launchController.hostUuid) : ""
        // Discovering(1), Pairing(2), Refreshing(3), Starting(5)
        return targetUuid === uuid && (st === 1 || st === 2 || st === 3 || st === 5)
    }

    function displayTargetForUuid(uuid) {
        if (!uuid || !launchDisplayTargetByUuid) {
            return ""
        }
        return launchDisplayTargetByUuid[uuid] ? String(launchDisplayTargetByUuid[uuid]) : ""
    }

    function displayTargetSummary(uuid) {
        var base = StreamingPreferences.width + "×" + StreamingPreferences.height + " · " + StreamingPreferences.fps + "fps"
        var target = displayTargetForUuid(uuid)
        if (target === "vdd") {
            return base + " · 虚拟显示器 (VDD)"
        }
        if (target !== "") {
            return base + " · " + target
        }
        return base
    }

    function rebuildDevices() {
        var raw = computerModel.getAllComputers()
        var activeUuid = activeSessionUuid()
        var connectedNow = launchController ? Boolean(launchController.sessionConnected) : false
        var list = []
        for (var i = 0; i < raw.length; ++i) {
            var item = raw[i]
            var isConn = connectedNow && activeUuid === item.id
            list.push({
                index: item.index,
                id: item.id,
                hostUuid: item.hostUuid,
                name: item.name,
                online: item.online,
                paired: item.paired,
                busy: item.busy,
                wakeable: item.wakeable,
                statusUnknown: item.statusUnknown,
                serverSupported: item.serverSupported,
                physicalDisplayMode: item.physicalDisplayMode,
                supportsPhysicalDisplayMode: item.supportsPhysicalDisplayMode,
                address: item.address,
                details: item.details,
                connected: isConn,
                badgeText: isConn ? "已连接" : ""
            })
        }
        devicesList = list

        if (list.length === 0) {
            selectedDeviceId = ""
            return
        }

        if (!findDeviceById(selectedDeviceId)) {
            var firstOnline = ""
            for (var j = 0; j < list.length; ++j) {
                if (list[j].online) {
                    firstOnline = list[j].id
                    break
                }
            }
            selectedDeviceId = firstOnline !== "" ? firstOnline : list[0].id
        }
    }

    function launchDesktopForDevice(device) {
        if (!device || !launchController || !findDeviceById(device.id)) {
            return
        }
        var target = displayTargetForUuid(device.id)
        if (target === "vdd") {
            launchController.launchDesktopForHost(device.id, "vdd")
        } else if (target !== "") {
            launchController.launchDesktopForHost(device.id, target)
        } else {
            launchController.launchDesktopForHost(device.id)
        }
    }

    function openAddressDialogForDevice(device) {
        if (!device) {
            return
        }
        var idx = computerModel.indexOfHostUuid(device.id)
        if (idx < 0) {
            return
        }
        var addresses = computerModel.getConnectionAddressesForComputer(idx)
        var realCount = 0
        for (var i = 0; i < addresses.length; ++i) {
            if (!addresses[i].isAuto) {
                realCount++
            }
        }
        if (realCount === 0) {
            infoErrorDialog.title = "地址选择"
            infoErrorDialog.messageText = "当前设备“" + device.name + "”暂无可用的连接地址。"
            infoErrorDialog.open()
            return
        }
        selectAddressDialog.hostUuid = device.id
        selectAddressDialog.pcName = device.name
        selectAddressDialog.addresses = addresses
        selectAddressDialog.promptText = "选择连接“" + device.name + "”时使用的 IP 地址："
        selectAddressDialog.open()
    }

    function openDisplayConfigForDevice(device) {
        if (!device) {
            return
        }
        displayConfigDialog.hostUuid = device.id
        displayConfigDialog.hostName = device.name
        displayConfigDialog.canOverridePhysical = Boolean(device.online && device.paired && device.supportsPhysicalDisplayMode)
        displayConfigDialog.savedPhysicalMode = device.physicalDisplayMode
        displayConfigDialog.selectedPhysicalMode = displayConfigDialog.canOverridePhysical ? device.physicalDisplayMode : 0
        var savedTarget = displayTargetForUuid(device.id)
        if (savedTarget === "vdd") {
            displayConfigDialog.targetMode = 1
            displayConfigDialog.customDisplayName = ""
        } else if (savedTarget !== "") {
            displayConfigDialog.targetMode = 2
            displayConfigDialog.customDisplayName = savedTarget
        } else {
            displayConfigDialog.targetMode = 0
            displayConfigDialog.customDisplayName = ""
        }
        displayConfigDialog.open()
    }

    function openSpecifyDesktopForDevice(device) {
        if (!device || !launchController || !findDeviceById(device.id)) {
            return
        }
        var saved = launchController.getSavedDesktopSelection(device.id)
        manualDesktopDialog.hostUuid = device.id
        manualDesktopDialog.hostName = device.name
        manualDesktopDialog.initialAppId = saved && saved.appId ? Number(saved.appId) : 0
        manualDesktopDialog.initialAppName = saved && saved.appName ? String(saved.appName) : ""
        manualDesktopDialog.open()
    }

    function errorTextForCode(code, detail) {
        if (detail && detail !== "") {
            return detail
        }
        switch (code) {
        case 1: return "所选主机已被移除。"
        case 2: return "目标主机当前离线。"
        case 3: return "该主机的服务端版本不受支持，请升级主机端 Sunshine / GeForce Experience。"
        case 5: return "连接请求超时，请检查主机状态和网络连接。"
        case 6: return "主机证书不匹配，请检查主机配对状态或删除后重新配对。"
        case 7: return "配对失败，请确认输入的 PIN 码是否正确。"
        case 13: return "保存自定义桌面配置失败。"
        case 14: return "主机当前正在运行其他应用或被其他客户端占用。"
        case 15: return "当前客户端正在连接另一台主机，请先断开现有连接。"
        case 16: return "主机连接地址或状态已变化，请重试。"
        case 17: return "无法创建串流会话，请刷新后重试。"
        default: return "连接桌面失败，请重试。"
        }
    }

    onActiveSectionChanged: {
        var inSettings = activeSection === "settings"
        if (inSettings) {
            if (SdlGamepadKeyNavigation.gamepadUiNavigationEnabled()) {
                SdlGamepadKeyNavigation.setUiNavMode(true)
            }
        } else {
            SdlGamepadKeyNavigation.setUiNavMode(false)
            StreamingPreferences.save()
        }
        root.settingsActivatedChanged(inSettings)
    }

    Component.onCompleted: {
        computerModel.initialize(ComputerManager)
        rebuildDevices()
    }

    Component.onDestruction: {
        StreamingPreferences.save()
    }

    ComputerModel {
        id: computerModel

        onComputersSnapshotChanged: root.rebuildDevices()
        onConnectionTestCompleted: function(result, blockedPorts) {
            diagnosticsDialog.loading = false
            if (result === -1) {
                diagnosticsDialog.resultSummary = "无法连接到诊断服务器，请检查当前网络访问或稍后重试。"
            } else if (result === 0) {
                diagnosticsDialog.resultSummary = "未检测到当前网络存在端口阻断。如果仍无法连接，请检查主机防火墙或局域网设置。"
            } else {
                diagnosticsDialog.resultSummary = "检测到以下端口可能被网络阻断：\n" + blockedPorts
            }
        }
    }

    Connections {
        target: ComputerManager

        function onComputerAddCompleted(success, detectedPortBlocking) {
            if (!success) {
                infoErrorDialog.title = "添加主机失败"
                var msg = "无法连接到指定的主机地址，请确认 IP / 域名正确且主机端已开启 Sunshine / GameStream。"
                if (detectedPortBlocking) {
                    msg += "\n\n当前网络环境可能阻断了串流所需端口。"
                }
                infoErrorDialog.messageText = msg
                infoErrorDialog.open()
            } else {
                root.rebuildDevices()
            }
        }
    }

    Connections {
        target: root.launchController

        function onRequestChanged() {
            root.rebuildDevices()
            if (root.launchController && root.launchController.state === 0) {
                if (pinDialog.opened) {
                    pinDialog.close()
                }
                root.streamStageText = ""
            }
        }

        function onPairingPin(hostUuid, requestToken, pin) {
            var dev = root.findDeviceById(hostUuid)
            pinDialog.hostName = dev ? dev.name : hostUuid
            pinDialog.requestToken = requestToken
            pinDialog.pinCode = pin
            pinDialog.open()
        }

        function onHostOffline(hostUuid, requestToken, wakeable) {
            var dev = root.findDeviceById(hostUuid)
            offlineDialog.hostUuid = hostUuid
            offlineDialog.hostName = dev ? dev.name : "目标设备"
            offlineDialog.wakeable = wakeable
            offlineDialog.open()
        }

        function onSelectionRequired(hostUuid, requestToken, reason, apps) {
            if (pinDialog.opened) {
                pinDialog.close()
            }
            var dev = root.findDeviceById(hostUuid)
            selectDesktopDialog.hostUuid = hostUuid
            selectDesktopDialog.hostName = dev ? dev.name : "目标设备"
            selectDesktopDialog.requestToken = requestToken
            selectDesktopDialog.reasonCode = reason
            selectDesktopDialog.candidateApps = apps ? apps : []
            selectDesktopDialog.open()
        }

        function onFailed(hostUuid, requestToken, error, detail) {
            if (pinDialog.opened) {
                pinDialog.close()
            }
            // Cancelled(4), Offline(2), FetchFailed(8), EmptyAppList(9), DesktopNotFound(10), Ambiguous(11), InvalidSelection(12)
            // 已由专属交互或静默取消处理，避免重复弹窗
            if (error === 4 || error === 2 || error === 8 || error === 9 ||
                    error === 10 || error === 11 || error === 12) {
                return
            }
            var dev = root.findDeviceById(hostUuid)
            var prefix = dev ? ("[" + dev.name + "] ") : ""
            infoErrorDialog.title = error === 14 ? "主机正被占用" : "连接提示"
            infoErrorDialog.messageText = prefix + root.errorTextForCode(error, detail)
            infoErrorDialog.open()
        }

        function onSessionReady(hostUuid, requestToken, session, appName, isResume) {
            if (pinDialog.opened) {
                pinDialog.close()
            }
            if (selectDesktopDialog.opened) {
                selectDesktopDialog.close()
            }
            root.streamStageText = isResume ? ("正在恢复 " + appName + "...") : ("正在进入 " + appName + "...")
            root.launchSessionReady(hostUuid, requestToken, session, appName, isResume)
        }
    }

    // 主布局：240 dp 侧栏 + 右侧内容区（内边距 40 dp，内容从 x=280 dp 起）
    RowLayout {
        anchors.fill: parent
        spacing: 0

        UuSidebar {
            id: sidebar
            Layout.preferredWidth: UuTheme.sidebarWidth
            Layout.fillHeight: true
            devices: root.devicesList
            activeSection: root.activeSection
            selectedDeviceId: root.selectedDeviceId

            onDeviceSelected: function(index, device) {
                if (device && root.findDeviceById(device.id)) {
                    root.selectedDeviceId = String(device.id)
                    root.activeSection = "device"
                }
            }
            onAllDevicesClicked: root.activeSection = "allDevices"
            onSettingsClicked: root.activeSection = "settings"
        }

        Item {
            id: contentHost
            Layout.fillWidth: true
            Layout.fillHeight: true

            // 视图 1：设备详情主页（x=280 dp 起）
            UuDeviceDetailPane {
                id: deviceDetailPane
                anchors.fill: parent
                visible: root.activeSection === "device"

                hasDevice: root.selectedDevice !== null
                deviceId: root.selectedDevice ? root.selectedDevice.id : ""
                deviceName: root.selectedDevice ? root.selectedDevice.name : ""
                online: root.selectedDevice ? Boolean(root.selectedDevice.online) : false
                paired: root.selectedDevice ? Boolean(root.selectedDevice.paired) : false
                busy: root.selectedDevice ? Boolean(root.selectedDevice.busy) : false
                supportsWakeOnLan: root.selectedDevice ? Boolean(root.selectedDevice.wakeable) : false
                activeAddress: root.selectedDevice && root.selectedDevice.address ? root.selectedDevice.address : "自动检测"
                displayTargetLabel: root.selectedDevice ? root.displayTargetSummary(root.selectedDevice.id) : ""
                coverSource: backgroundLoader.currentImageUrl
                coverImageGeneration: backgroundLoader.generation
                isNetworkBackground: backgroundLoader.isNetworkSource
                onCoverPresentationError: function(imageUrl, imageGeneration) {
                    Qt.callLater(backgroundLoader.reportPresentationError, imageUrl, imageGeneration)
                }
                toolbarTools: root.tools.slice(0, 4)
                onToolActionClicked: function(toolId) { if (toolbarTools.length) root.triggerTool(toolId) }
                onMoreToolsClicked: moreTools.open()
                onChangeBackgroundClicked: backgroundPicker.open()
                onRefreshBackgroundClicked: backgroundLoader.refreshNow()
                onSaveBackgroundClicked: {
                    if (!backgroundLoader.prepareBackgroundExport())
                        return
                    saveWallpaper.currentFile = backgroundLoader.backgroundExportUrl()
                    saveWallpaper.open()
                }
                connectionState: {
                    if (!root.selectedDevice) {
                        return "disconnected"
                    }
                    if (root.isHostStreaming(root.selectedDevice.id)) {
                        return "connected"
                    }
                    if (root.isHostConnecting(root.selectedDevice.id)) {
                        return "connecting"
                    }
                    return "disconnected"
                }

                onConnectClicked: root.launchDesktopForDevice(root.selectedDevice)
                onPairClicked: root.launchDesktopForDevice(root.selectedDevice)
                onShowStreamWindowClicked: {
                    if (root.launchController) {
                        root.launchController.foregroundActiveSession()
                    }
                }
                onDisconnectClicked: {
                    if (root.launchController) {
                        root.launchController.disconnectActiveSession()
                    }
                }
                onWakeClicked: root.triggerTool("wake_on_lan")
                onDiagnosticsClicked: root.triggerTool("diagnostics")
                onSelectAddressClicked: root.triggerTool("select_address")
                onDisplayConfigClicked: root.triggerTool("display_target")
                onMenuButtonClicked: function(anchorItem) {
                    if (!root.selectedDevice) {
                        return
                    }
                    deviceActionMenu.hostUuid = root.selectedDevice.id
                    deviceActionMenu.canSpecifyDesktop = Boolean(root.selectedDevice.paired)
                    deviceActionMenu.openBelow(anchorItem)
                }
                onAddHostClicked: root.addHostRequested()
                onRefreshClicked: root.refreshHosts()
            }

            // 视图 2：全部设备页
            UuAllDevicesPane {
                id: allDevicesPane
                anchors.fill: parent
                visible: root.activeSection === "allDevices"
                devices: root.devicesList

                onAddHostClicked: root.addHostRequested()
                onRefreshClicked: root.refreshHosts()
                onDeviceClicked: function(index, device) {
                    if (device && root.findDeviceById(device.id)) {
                        root.selectedDeviceId = String(device.id)
                        root.activeSection = "device"
                    }
                }
                onDeviceInfoClicked: function(index, device) {
                    if (!device) {
                        return
                    }
                    hostDetailsDialog.hostName = device.name
                    hostDetailsDialog.detailsText = device.details ? String(device.details) : ""
                    hostDetailsDialog.open()
                }
            }

            // 视图 3：固定四标签设置页（常规 / 安全 / 键盘 / 网络）
            SettingsView {
                id: settingsPage
                onOpenBackgroundSourceDialogRequested: backgroundPicker.open()
                onRefreshBackgroundRequested: backgroundLoader.refreshNow()
                anchors.fill: parent
                visible: root.activeSection === "settings"
                pollingActive: root.pollingActive
                trayIntegrationAvailable: root.trayIntegrationAvailable
            }
        }
    }

    // 设备三点菜单
    UuDeviceActionMenu {
        id: deviceActionMenu
        showRefreshWallpaper: backgroundLoader.isNetworkSource
        onChangeBackgroundTriggered: backgroundPicker.open()
        onRefreshBackgroundTriggered: backgroundLoader.refreshNow()
        property string hostUuid: ""
        parent: root

        onRefreshClicked: root.refreshHosts()
        onRenameClicked: {
            var device = root.findDeviceById(hostUuid)
            if (device) {
                renameDialog.hostUuid = device.id
                renameDialog.originalName = device.name
                renameDialog.open()
            }
        }
        onSpecifyDesktopClicked: root.openSpecifyDesktopForDevice(root.findDeviceById(hostUuid))
        onDeleteClicked: {
            var device = root.findDeviceById(hostUuid)
            if (device) {
                deleteDialog.hostUuid = device.id
                deleteDialog.pcName = device.name
                deleteDialog.open()
            }
        }
    }

    // ==================== 弹窗集合 ====================

    UuBackgroundLoader {
        id: backgroundLoader
        onBackgroundError: function(errorMessage, provider, stage, generation, sourceKey, interactive) {
            if (generation !== backgroundLoader.generation)
                return
            backgroundNotice.message = interactive
                    ? qsTr("壁纸更新失败。%1").arg(errorMessage)
                    : qsTr("壁纸自动更新失败")
            backgroundNotice.canRetry = interactive
            if (interactive)
                backgroundNoticeTimer.stop()
            else
                backgroundNoticeTimer.restart()
        }
        onSelectedKeyChanged: backgroundNotice.message = ""
        onLoadingChanged: {
            if (backgroundLoader.loading)
                backgroundNotice.message = ""
        }
        onSaveCompleted: function(success, message) {
            root.notice(success ? "壁纸已保存" : "保存壁纸失败", message)
        }
        onLocalBackgroundInvalid: function(message) { root.notice("本地壁纸不可用", message) }
    }

    Rectangle {
        id: backgroundNotice
        property string message: ""
        property bool canRetry: false
        visible: message !== ""
        z: 1
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spaceLg
        width: Math.min(root.width - 2 * Theme.spaceLg, 420)
        implicitHeight: backgroundNoticeContent.implicitHeight + 2 * Theme.spaceMd
        radius: 8
        color: Theme.surface
        border.color: Theme.line

        RowLayout {
            id: backgroundNoticeContent
            anchors.fill: parent
            anchors.margins: Theme.spaceMd
            Label {
                Layout.fillWidth: true
                text: backgroundNotice.message
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: backgroundNotice.canRetry ? Theme.text : Theme.textDim
            }
            Button {
                visible: backgroundNotice.canRetry
                text: qsTr("重试")
                onClicked: backgroundLoader.refreshNow()
            }
            Button {
                visible: backgroundNotice.canRetry
                text: qsTr("关闭")
                onClicked: backgroundNotice.message = ""
            }
        }
        Timer {
            id: backgroundNoticeTimer
            interval: 4000
            onTriggered: backgroundNotice.message = ""
        }
    }

    BackgroundSourceDialog {
        id: backgroundPicker
        currentSource: StreamingPreferences.backgroundSource
        onSourceChosen: function(source) { root.setBackgroundSource(source) }
    }

    Platform.FileDialog {
        id: localWallpaper
        fileMode: Platform.FileDialog.OpenFile
        title: "选择本地壁纸"
        nameFilters: ["图片 (*.jpg *.jpeg *.png *.webp *.avif *.bmp *.gif)"]
        onAccepted: {
            const error = backgroundLoader.validateLocalBackgroundImage(file)
            if (error) {
                root.notice("无法使用此壁纸", error)
                return
            }
            StreamingPreferences.backgroundImageLocalPath = file
            StreamingPreferences.backgroundSetupCompleted = true
            StreamingPreferences.save()
        }
    }

    Platform.FileDialog {
        id: saveWallpaper
        title: "保存当前壁纸"
        fileMode: Platform.FileDialog.SaveFile
        onAccepted: backgroundLoader.saveCurrentWallpaper(file)
        onRejected: backgroundLoader.cancelBackgroundExport()
    }

    UuMoreToolsDialog {
        id: moreTools
        toolsModel: root.tools
        onToolTriggered: function(id) { root.triggerTool(id) }
        onOrderSaved: function(order) {
            if (!root.orderStore || !root.orderStore.saveOrder(order))
                root.notice("工具顺序未保存", "请检查本机设置是否可写。")
        }
    }

    UuFileTransferWindow {
        id: transferWindow
        visible: false
        controller: root.transfers
    }

    UuPowerConfirmDialog {
        id: powerConfirm
        busy: root.power ? root.power.busy : false
        onConfirmed: function(uuid, action) {
            if (root.power)
                root.power.executePowerAction(uuid, action)
        }
    }

    UuPowerSetupGuideDialog {
        id: powerGuide
        busy: root.power ? root.power.busy : false
        onBindAppRequested: function(uuid, action, appId, appName) {
            if (root.power)
                root.power.bindPowerAppAndRetry(uuid, action, appId, appName)
        }
        onRetryRequested: function(uuid, action) {
            if (root.power)
                root.power.executePowerAction(uuid, action)
        }
    }

    Connections {
        target: root.power
        function onSetupGuideRequired(uuid, name, action, reason, message, apps, command) {
            powerGuide.openGuide(uuid, name, action, reason, message, apps, command)
        }
        function onExecutionFinished(uuid, name, action, outcome, message) {
            if (outcome === HostPowerController.SetupRequired)
                return
            const title = outcome === HostPowerController.Succeeded ? "电源指令已发送"
                        : outcome === HostPowerController.DispatchedConnectionClosed ? "指令已发送，连接已中断"
                        : "电源操作失败"
            root.notice(title, (name || uuid) + "：" + message)
        }
    }

    // 1. PIN 配对弹窗
    UuDialog {
        id: pinDialog
        property string hostName: ""
        property var requestToken: 0
        property string pinCode: "0000"

        title: "配对设备"
        showPrimaryButton: false
        showSecondaryButton: true
        secondaryText: "取消配对"
        closePolicy: Popup.NoAutoClose

        onSecondaryClicked: {
            if (root.launchController) {
                root.launchController.cancel(pinDialog.requestToken)
            }
        }

        Text {
            Layout.fillWidth: true
            text: "请在主机“" + pinDialog.hostName + "”上输入以下 4 位配对 PIN 码："
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 68
            radius: UuTheme.radiusMd
            color: UuTheme.bgConnectionBanner
            border.width: 1
            border.color: UuTheme.accentPrimary

            Text {
                anchors.centerIn: parent
                text: pinDialog.pinCode
                color: UuTheme.accentPrimary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: 32
                font.weight: Font.Bold
                font.letterSpacing: 8
            }
        }

        Text {
            Layout.fillWidth: true
            text: "若主机运行 Sunshine，请打开 Sunshine Web 管理页的 PIN 页面输入上述数字；配对完成后将自动进入桌面。"
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            wrapMode: Text.WordWrap
        }
    }

    // 2. 离线与 WOL 唤醒弹窗
    UuDialog {
        id: offlineDialog
        property string hostUuid: ""
        property string hostName: ""
        property bool wakeable: false

        title: "主机当前离线"
        showPrimaryButton: wakeable
        primaryText: "远程唤醒 (WOL)"
        secondaryText: "关闭"

        onPrimaryClicked: {
            var idx = computerModel.indexOfHostUuid(offlineDialog.hostUuid)
            if (idx >= 0) {
                computerModel.wakeComputer(idx)
                ToolTip.show("已向“" + offlineDialog.hostName + "”发送网络唤醒 (WOL) 魔术包", 3000)
            }
            offlineDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: offlineDialog.wakeable
                  ? ("“" + offlineDialog.hostName + "”当前处于离线状态。是否发送 Wake-on-LAN 唤醒包尝试开机？")
                  : ("“" + offlineDialog.hostName + "”当前处于离线状态，且未记录 MAC 地址，无法发送网络唤醒包。")
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }
    }

    // 3. 无匹配 / 歧义 / 空目录时的桌面选择与手动指定弹窗（对接 selectionRequired）
    UuDialog {
        id: selectDesktopDialog
        property string hostUuid: ""
        property string hostName: ""
        property var requestToken: 0
        property int reasonCode: 0
        property var candidateApps: []

        dialogWidth: 500
        title: "指定桌面应用"
        primaryText: "确定并进入"
        secondaryText: "取消"
        extraActionText: "刷新列表"
        primaryEnabled: selectAppNameInput.text.trim() !== "" || selectAppIdInput.text.trim() !== ""

        onOpened: {
            selectAppNameInput.text = ""
            selectAppIdInput.text = ""
            selectAppNameInput.forceActiveFocus()
        }

        onExtraActionClicked: {
            if (root.launchController) {
                root.launchController.refresh(selectDesktopDialog.requestToken)
            }
            selectDesktopDialog.close()
        }

        onSecondaryClicked: {
            if (root.launchController) {
                root.launchController.cancel(selectDesktopDialog.requestToken)
            }
        }

        onPrimaryClicked: {
            if (!root.launchController) {
                return
            }
            var parsedId = parseInt(selectAppIdInput.text.trim(), 10)
            if (isNaN(parsedId) || parsedId < 0) {
                parsedId = 0
            }
            var nameVal = selectAppNameInput.text.trim()
            root.launchController.specifyDesktop(selectDesktopDialog.requestToken, parsedId, nameVal)
            selectDesktopDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: {
                switch (selectDesktopDialog.reasonCode) {
                case 8: return "无法获取“" + selectDesktopDialog.hostName + "”的应用列表，请点击“刷新列表”重试或检查主机连接。"
                case 9: return "“" + selectDesktopDialog.hostName + "”返回的应用列表为空，请确认主机端已配置 Desktop 应用后刷新。"
                case 11: return "“" + selectDesktopDialog.hostName + "”存在多个可匹配的桌面条目，请在下方直接选择或手动指定："
                case 12: return "手动指定的桌面名称或 ID 未在主机应用列表中找到，请重新选择或刷新："
                default: return "未在“" + selectDesktopDialog.hostName + "”自动识别到桌面应用，请从列表选择或手动输入名称/ID："
                }
            }
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            wrapMode: Text.WordWrap
        }

        // 候选应用列表
        Rectangle {
            visible: selectDesktopDialog.candidateApps && selectDesktopDialog.candidateApps.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(180, candidateCol.implicitHeight + 12)
            radius: UuTheme.radiusSm
            color: UuTheme.bgContent
            border.width: 1
            border.color: UuTheme.borderCard
            clip: true

            Flickable {
                anchors.fill: parent
                anchors.margins: 6
                contentWidth: width
                contentHeight: candidateCol.implicitHeight
                clip: true

                Column {
                    id: candidateCol
                    width: parent.width
                    spacing: 4

                    Repeater {
                        model: selectDesktopDialog.candidateApps

                        Rectangle {
                            id: appItem
                            required property var modelData
                            width: candidateCol.width
                            height: 36
                            radius: UuTheme.radiusSm
                            color: appItemMouse.pressed ? UuTheme.surfacePressed
                                 : (appItemMouse.containsMouse ? UuTheme.surfaceHover : UuTheme.bgCard)
                            border.width: 1
                            border.color: UuTheme.borderCard

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                spacing: 8

                                Text {
                                    Layout.fillWidth: true
                                    text: appItem.modelData.name ? String(appItem.modelData.name) : ""
                                    color: UuTheme.textPrimary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: UuTheme.fontSizeCaption
                                    elide: Text.ElideRight
                                }

                                Text {
                                    text: "ID: " + String(appItem.modelData.id)
                                    color: UuTheme.textMuted
                                    font.family: UuTheme.fontFamilyMono
                                    font.pixelSize: UuTheme.fontSizeMicro
                                }
                            }

                            MouseArea {
                                id: appItemMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (root.launchController) {
                                        root.launchController.specifyDesktop(
                                            selectDesktopDialog.requestToken,
                                            Number(appItem.modelData.id),
                                            String(appItem.modelData.name)
                                        )
                                    }
                                    selectDesktopDialog.close()
                                }
                            }
                        }
                    }
                }
            }
        }

        // 手动输入名称或 ID
        RowLayout {
            Layout.fillWidth: true
            spacing: UuTheme.spaceSm

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Text {
                    text: "桌面应用名称"
                    color: UuTheme.textSecondary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: UuTheme.radiusSm
                    color: UuTheme.bgCard
                    border.width: selectAppNameInput.activeFocus ? 1.5 : 1
                    border.color: selectAppNameInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

                    TextInput {
                        id: selectAppNameInput
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: TextInput.AlignVCenter
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        selectByMouse: true
                        clip: true
                    }

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        visible: selectAppNameInput.text === ""
                        text: "例如 Desktop"
                        color: UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                    }
                }
            }

            ColumnLayout {
                Layout.preferredWidth: 130
                spacing: 4

                Text {
                    text: "或应用 ID (可选)"
                    color: UuTheme.textSecondary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: UuTheme.radiusSm
                    color: UuTheme.bgCard
                    border.width: selectAppIdInput.activeFocus ? 1.5 : 1
                    border.color: selectAppIdInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

                    TextInput {
                        id: selectAppIdInput
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: TextInput.AlignVCenter
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilyMono
                        font.pixelSize: UuTheme.fontSizeCaption
                        inputMethodHints: Qt.ImhDigitsOnly
                        selectByMouse: true
                        clip: true
                    }

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        visible: selectAppIdInput.text === ""
                        text: "留空按名称"
                        color: UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                    }
                }
            }
        }
    }

    // 4. 三点菜单主动“手动指定桌面”持久化配置弹窗
    UuDialog {
        id: manualDesktopDialog
        property string hostUuid: ""
        property string hostName: ""
        property int initialAppId: 0
        property string initialAppName: ""

        title: "手动指定桌面"
        primaryText: "保存"
        secondaryText: "取消"
        extraActionText: "恢复自动识别"

        onOpened: {
            manualNameInput.text = initialAppName
            manualIdInput.text = initialAppId > 0 ? String(initialAppId) : ""
            manualNameInput.forceActiveFocus()
        }

        onExtraActionClicked: {
            if (root.launchController) {
                root.launchController.saveCustomDesktopSelection(manualDesktopDialog.hostUuid, 0, "")
            }
            manualDesktopDialog.close()
        }

        onPrimaryClicked: {
            if (root.launchController) {
                var idNum = parseInt(manualIdInput.text.trim(), 10)
                if (isNaN(idNum) || idNum < 0) {
                    idNum = 0
                }
                root.launchController.saveCustomDesktopSelection(manualDesktopDialog.hostUuid, idNum, manualNameInput.text.trim())
            }
            manualDesktopDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "为“" + manualDesktopDialog.hostName + "”预设直连桌面名称或应用 ID。下次点击“进入桌面”时将优先匹配此项。"
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            wrapMode: Text.WordWrap
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "桌面应用名称"
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeCaption
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: manualNameInput.activeFocus ? 1.5 : 1
                border.color: manualNameInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

                TextInput {
                    id: manualNameInput
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    selectByMouse: true
                    clip: true
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "应用 ID（可选，填写正整数时按 ID 锁定）"
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeCaption
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: manualIdInput.activeFocus ? 1.5 : 1
                border.color: manualIdInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

                TextInput {
                    id: manualIdInput
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilyMono
                    font.pixelSize: UuTheme.fontSizeCaption
                    inputMethodHints: Qt.ImhDigitsOnly
                    selectByMouse: true
                    clip: true
                }
            }
        }
    }

    // 5. 重命名主机弹窗
    UuDialog {
        id: renameDialog
        property string hostUuid: ""
        property string originalName: ""

        title: "重命名设备"
        primaryText: "保存"
        secondaryText: "取消"
        primaryEnabled: renameInput.text.trim() !== "" && root.findDeviceById(hostUuid) !== null

        onOpened: {
            renameInput.text = originalName
            renameInput.forceActiveFocus()
            renameInput.selectAll()
        }

        onPrimaryClicked: {
            var val = renameInput.text.trim()
            var idx = computerModel.indexOfHostUuid(renameDialog.hostUuid)
            if (val !== "" && idx >= 0) {
                computerModel.renameComputer(idx, val)
            }
            renameDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "输入新的设备显示名称："
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            radius: UuTheme.radiusSm
            color: UuTheme.bgCard
            border.width: renameInput.activeFocus ? 1.5 : 1
            border.color: renameInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

            TextInput {
                id: renameInput
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                verticalAlignment: TextInput.AlignVCenter
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeBody
                selectByMouse: true
                clip: true
                Keys.onReturnPressed: renameDialog.primaryClicked()
                Keys.onEnterPressed: renameDialog.primaryClicked()
            }
        }
    }

    // 6. 删除主机二次确认弹窗
    UuDialog {
        id: deleteDialog
        property string hostUuid: ""
        property string pcName: ""

        title: "删除设备"
        primaryText: "确认删除"
        secondaryText: "取消"
        primaryDanger: true
        primaryEnabled: root.findDeviceById(hostUuid) !== null

        onPrimaryClicked: {
            var idx = computerModel.indexOfHostUuid(deleteDialog.hostUuid)
            if (idx >= 0) {
                computerModel.deleteComputer(idx)
            }
            deleteDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "确定要移除设备“" + deleteDialog.pcName + "”吗？移除后若需连接需要重新发现或手动添加。"
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }
    }

    // 7. 显示目标与主机物理屏策略弹窗
    UuDialog {
        id: displayConfigDialog
        property string hostUuid: ""
        property string hostName: ""
        property bool canOverridePhysical: false
        property int savedPhysicalMode: 0
        property int selectedPhysicalMode: 0
        property int targetMode: 0 // 0=跟随主机, 1=虚拟显示器(VDD), 2=指定显示器名
        property string customDisplayName: ""

        dialogWidth: 480
        title: "显示目标与主机物理屏策略"
        primaryText: "应用"
        secondaryText: "取消"

        onOpened: {
            customDisplayInput.text = displayConfigDialog.customDisplayName
        }

        onPrimaryClicked: {
            var nextMap = Object.assign({}, root.launchDisplayTargetByUuid)
            if (displayConfigDialog.targetMode === 1) {
                nextMap[displayConfigDialog.hostUuid] = "vdd"
            } else if (displayConfigDialog.targetMode === 2 && customDisplayInput.text.trim() !== "") {
                nextMap[displayConfigDialog.hostUuid] = customDisplayInput.text.trim()
            } else {
                delete nextMap[displayConfigDialog.hostUuid]
            }
            root.launchDisplayTargetByUuid = nextMap

            if (displayConfigDialog.canOverridePhysical || displayConfigDialog.savedPhysicalMode !== 0) {
                var modeToSave = displayConfigDialog.canOverridePhysical ? displayConfigDialog.selectedPhysicalMode : 0
                if (modeToSave !== displayConfigDialog.savedPhysicalMode) {
                    if (!computerModel.setPhysicalDisplayMode(displayConfigDialog.hostUuid, modeToSave)) {
                        infoErrorDialog.title = "保存失败"
                        infoErrorDialog.messageText = "无法保存“" + displayConfigDialog.hostName + "”的主机物理屏策略，请检查主机连接状态。"
                        infoErrorDialog.open()
                    }
                }
            }
            displayConfigDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "直连目标显示器（下次进入桌面生效）"
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            font.weight: Font.Medium
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Repeater {
                model: [
                    { label: "自动跟随主机", val: 0 },
                    { label: "虚拟显示器 (VDD)", val: 1 },
                    { label: "指定显示器名", val: 2 }
                ]

                Rectangle {
                    id: targetOpt
                    required property var modelData
                    readonly property bool active: displayConfigDialog.targetMode === modelData.val

                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: UuTheme.radiusSm
                    color: active ? UuTheme.bgConnectionBanner : UuTheme.bgCard
                    border.width: 1
                    border.color: active ? UuTheme.accentPrimary : UuTheme.borderControl

                    Text {
                        anchors.centerIn: parent
                        text: targetOpt.modelData.label
                        color: targetOpt.active ? UuTheme.accentPrimary : UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        font.weight: targetOpt.active ? Font.Medium : Font.Normal
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: displayConfigDialog.targetMode = targetOpt.modelData.val
                    }
                }
            }
        }

        Rectangle {
            visible: displayConfigDialog.targetMode === 2
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            radius: UuTheme.radiusSm
            color: UuTheme.bgCard
            border.width: customDisplayInput.activeFocus ? 1.5 : 1
            border.color: customDisplayInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

            TextInput {
                id: customDisplayInput
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                verticalAlignment: TextInput.AlignVCenter
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
                selectByMouse: true
                clip: true
            }

            Text {
                anchors.fill: parent
                anchors.leftMargin: 10
                verticalAlignment: Text.AlignVCenter
                visible: customDisplayInput.text === ""
                text: "例如 \\\\.\\DISPLAY1 或主机显示器 ID"
                color: UuTheme.textMuted
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeCaption
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: UuTheme.borderDivider
        }

        Text {
            Layout.fillWidth: true
            text: "主机物理显示器防窥策略（Foundation Sunshine）"
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            font.weight: Font.Medium
        }

        Text {
            Layout.fillWidth: true
            text: displayConfigDialog.canOverridePhysical
                  ? "选择串流期间主机物理屏的显示方式（关闭物理屏或展示隐私画面）。"
                  : "当前主机未报告支持物理屏防窥控制（或尚未在线配对），将使用主机默认设置。"
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Repeater {
                model: displayConfigDialog.canOverridePhysical
                       ? [
                           { label: "跟随主机", val: 0 },
                           { label: "关闭物理屏", val: 1 },
                           { label: "隐私画面", val: 2 }
                       ]
                       : [{ label: "跟随主机", val: 0 }]

                Rectangle {
                    id: physOpt
                    required property var modelData
                    readonly property bool active: displayConfigDialog.selectedPhysicalMode === modelData.val

                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: UuTheme.radiusSm
                    color: active ? UuTheme.bgConnectionBanner : UuTheme.bgCard
                    border.width: 1
                    border.color: active ? UuTheme.accentPrimary : UuTheme.borderControl

                    Text {
                        anchors.centerIn: parent
                        text: physOpt.modelData.label
                        color: physOpt.active ? UuTheme.accentPrimary : UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        font.weight: physOpt.active ? Font.Medium : Font.Normal
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: displayConfigDialog.selectedPhysicalMode = physOpt.modelData.val
                    }
                }
            }
        }
    }

    // 8. 连接诊断弹窗
    UuDialog {
        id: diagnosticsDialog
        property string hostName: ""
        property bool loading: true
        property string resultSummary: ""

        title: "网络连接诊断"
        showPrimaryButton: true
        primaryText: "关闭"
        showSecondaryButton: false

        onPrimaryClicked: diagnosticsDialog.close()

        Text {
            Layout.fillWidth: true
            text: diagnosticsDialog.loading
                  ? ("正在测试当前网络到“" + diagnosticsDialog.hostName + "”及远程串流所需端口的可达性，请稍候…")
                  : diagnosticsDialog.resultSummary
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }
    }

    // 9. 主机详细信息弹窗
    UuDialog {
        id: hostDetailsDialog
        property string hostName: ""
        property string detailsText: ""

        dialogWidth: 480
        title: "设备信息 · " + hostName
        showPrimaryButton: true
        primaryText: "关闭"
        showSecondaryButton: false

        onPrimaryClicked: hostDetailsDialog.close()

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(280, detailsLabel.implicitHeight + 24)
            radius: UuTheme.radiusSm
            color: UuTheme.bgContent
            border.width: 1
            border.color: UuTheme.borderCard
            clip: true

            Flickable {
                anchors.fill: parent
                anchors.margins: 12
                contentWidth: width
                contentHeight: detailsLabel.implicitHeight
                clip: true

                Text {
                    id: detailsLabel
                    width: parent.width
                    text: hostDetailsDialog.detailsText
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilyMono
                    font.pixelSize: UuTheme.fontSizeCaption
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    // 10. 通用错误/提示弹窗
    UuDialog {
        id: infoErrorDialog
        property string messageText: ""

        title: "提示"
        showPrimaryButton: true
        primaryText: "确定"
        showSecondaryButton: false

        onPrimaryClicked: infoErrorDialog.close()

        Text {
            Layout.fillWidth: true
            text: infoErrorDialog.messageText
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }
    }

    // 11. 连接 IP 选择弹窗（复用既有 SelectAddressDialog）
    SelectAddressDialog {
        id: selectAddressDialog
        property string hostUuid: ""
        property string pcName: ""

        onAddressSelected: function(address) {
            var idx = computerModel.indexOfHostUuid(selectAddressDialog.hostUuid)
            if (idx < 0) {
                return
            }
            if (address.isAuto) {
                computerModel.resetToAutomaticAddressForComputer(idx)
            } else {
                computerModel.setActiveAddressForComputer(idx, address.address, address.port)
            }
        }
    }
}
