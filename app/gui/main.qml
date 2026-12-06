pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

import ComputerManager 1.0
import AutoUpdateChecker 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import WindowPlacement 1.0
import WindowsWindowChrome 1.0

import "theme"
import "uu"
import "Brand.js" as Brand

ApplicationWindow {
    id: window

    property bool pollingActive: false
    property bool revealAfterFirstFrame: false
    property bool configurationChecksStarted: false
    property bool exiting: false
    property Component trayIconComponent: null
    property bool clearOnBack: false
    property string backgroundImageUrl: ""

    // 根级直连桌面会话托管（与主页视图生命周期彻底解耦）
    property var activeDirectSession: null
    property string activeDirectHostUuid: ""
    property var activeDirectRequestToken: undefined
    property string activeDirectReconnectGeneration: ""
    property string activeDirectError: ""
    property bool pendingExitAfterStreamStop: false
    property string pendingReconnectHostUuid: ""
    property string pendingReconnectDisplayName: ""
    property var pendingReconnectUseVdd: undefined
    property string pendingReconnectGeneration: ""
    property int reconnectRequestSerial: 0

    readonly property var directLaunchController: typeof desktopLaunchController !== "undefined"
                                                  ? desktopLaunchController : null
    readonly property bool isNormalGuiMode: runConfigChecks
    readonly property bool trayCloseAllowed: runConfigChecks && SystemProperties.hasDesktopEnvironment && !window.exiting
    readonly property bool trayIntegrationAvailable: trayState.available
    readonly property var settingsItem: isNormalGuiMode && mainWorkspace.isSettingsActive
                                        ? mainWorkspace.settingsViewItem : null

    // 屏幕键盘单例（供 HardTextField 统一访问）
    readonly property alias gamepadOsk: gamepadKeyboard

    // 首次默认尺寸 920×680 dp（保留 WindowPlacement 记忆与恢复逻辑）
    title: SystemProperties.isDarwin ? "" : "Moonlight V+"
    width: UuTheme.windowWidth
    height: UuTheme.windowHeight
    minimumWidth: 780
    minimumHeight: 540
    color: UuTheme.bgContent

    flags: Qt.platform.os === "windows"
           ? Qt.Window
           : Qt.Window | Qt.ExpandedClientAreaHint | Qt.NoTitleBarBackgroundHint

    readonly property real chromeInset: contentItem.y

    // ==================== 全局快捷键 ====================

    Shortcut {
        id: settingsSearchShortcut
        sequence: Qt.platform.os === "osx" ? "Meta+K" : "Ctrl+K"
        enabled: window.isNormalGuiMode && mainWorkspace.isSettingsActive
        onActivated: mainWorkspace.openSearchInSettings()
    }

    Shortcut {
        id: newPcShortcut
        sequence: StandardKey.New
        enabled: window.isNormalGuiMode
        onActivated: addPcDialog.open()
    }

    Shortcut {
        id: settingsShortcut
        sequence: StandardKey.Preferences
        enabled: window.isNormalGuiMode
        onActivated: mainWorkspace.openSettings(-1)
    }

    Shortcut {
        id: helpShortcut
        sequence: StandardKey.HelpContents
        enabled: SystemProperties.hasBrowser
        onActivated: Qt.openUrlExternally("https://github.com/moonlight-stream/moonlight-docs/wiki/Setup-Guide")
    }

    Timer {
        id: revealFallbackTimer
        interval: 1000
        repeat: false
        onTriggered: {
            window.revealAfterFirstFrame = false
            window.opacity = 1
        }
    }

    WindowPlacement {
        id: windowPlacement
        window: window
        enabled: StreamingPreferences.rememberWindowPosition &&
                 SystemProperties.hasDesktopEnvironment &&
                 (!SystemProperties.isRunningWayland || SystemProperties.isRunningXWayland)
    }

    WindowsWindowChrome {
        id: windowsWindowChrome
        window: window
        titleBar: uuTitleBar.dragRegion
    }

    onFrameSwapped: {
        if (revealAfterFirstFrame) {
            revealAfterFirstFrame = false
            revealFallbackTimer.stop()
            opacity = 1
        }
    }

    function doEarlyInit() {
        SdlGamepadKeyNavigation.enable()
    }

    function startConfigurationChecks() {
        if (configurationChecksStarted) {
            return
        }
        configurationChecksStarted = true

        if (!runConfigChecks) {
            return
        }

        if (SystemProperties.isWow64) {
            wow64Dialog.open()
        }

        SystemProperties.hasHardwareAccelerationChanged.connect(hasHardwareAccelerationChanged)
        SystemProperties.unmappedGamepadsChanged.connect(hasUnmappedGamepadsChanged)
        SystemProperties.startAsyncLoad()
    }

    function refreshComputerPolling() {
        if (pollingActive) {
            ComputerManager.stopPollingAsync()
            ComputerManager.startPolling()
        } else {
            ComputerManager.startPolling()
            pollingActive = true
        }
    }

    function goBack() {
        if (!isNormalGuiMode) {
            if (clearOnBack) {
                stackView.pop(null)
                clearOnBack = false
            } else {
                stackView.pop()
            }
            return
        }
        if (mainWorkspace.activeSection !== "device") {
            mainWorkspace.activeSection = "device"
        }
    }

    // ==================== 根级直连桌面会话生命周期 ====================

    function startDirectDesktopSession(hostUuid, requestToken, sessionObj, appName, isResume) {
        SystemProperties.waitForAsyncLoad()
        if (!sessionObj || !directLaunchController ||
                !directLaunchController.canStartPreparedSession(hostUuid, requestToken)) {
            return
        }
        ++reconnectRequestSerial
        activeDirectSession = sessionObj
        activeDirectHostUuid = hostUuid
        activeDirectRequestToken = requestToken
        activeDirectReconnectGeneration = directLaunchController.automaticReconnectGeneration(hostUuid)
        activeDirectError = ""
        sessionObj.keepMainWindowVisible = true

        sessionObj.stageStarting.connect(onDirectStageStarting)
        sessionObj.stageFailed.connect(onDirectStageFailed)
        sessionObj.connectionStarted.connect(onDirectConnectionStarted)
        sessionObj.displayLaunchError.connect(onDirectDisplayLaunchError)
        sessionObj.quitStarting.connect(onDirectQuitStarting)
        sessionObj.sessionFinished.connect(onDirectSessionFinished)
        sessionObj.readyForDeletion.connect(onDirectSessionReadyForDeletion)
        sessionObj.reconnectRequested.connect(onDirectReconnectRequested)

        SdlGamepadKeyNavigation.disable()

        if (!sessionObj.initialize(window)) {
            onDirectSessionFinished(0)
            onDirectSessionReadyForDeletion()
            return
        }

        startDirectSessionTimer.interval = 0
        var warnings = sessionObj.launchWarnings
        if (warnings && warnings.length > 0) {
            const joined = warnings.join("\n")
            console.warn(joined)
            ToolTip.show(joined, 3000)
            startDirectSessionTimer.interval = 200
        }
        startDirectSessionTimer.start()
    }

    function onDirectStageStarting(stage) {
        mainWorkspace.streamStageText = "正在启动 " + stage + "..."
    }

    function onDirectStageFailed(stage, errorCode, failingPorts) {
        var msg = "启动 " + stage + " 失败（错误码 " + errorCode + "）"
        if (failingPorts) {
            msg += "\n\n请检查防火墙或端口转发规则：" + failingPorts
        }
        activeDirectError = msg
    }

    function onDirectConnectionStarted() {
        mainWorkspace.streamStageText = ""
    }

    function onDirectDisplayLaunchError(text) {
        activeDirectError = text
        console.error(text)
    }

    function onDirectQuitStarting() {
        mainWorkspace.streamStageText = "正在退出远程应用..."
    }

    function onDirectSessionFinished(portTestResult) {
        if (portTestResult !== 0 && portTestResult !== -1 && activeDirectError !== "") {
            activeDirectError += "\n\n" + Brand.text(qsTr("This PC's Internet connection is blocking Moonlight. Streaming over the Internet may not work while connected to this network."))
        }

        SdlGamepadKeyNavigation.enable()
        mainWorkspace.streamStageText = ""

        if (pendingExitAfterStreamStop) {
            pendingExitAfterStreamStop = false
            Qt.callLater(window.exitApplication)
            return
        }

        if (!window.visible) {
            window.visible = true
        }

        if (activeDirectError !== "") {
            streamSegueErrorDialog.quitAfter = false
            streamSegueErrorDialog.text = activeDirectError
            activeDirectError = ""
            streamSegueErrorDialog.open()
        }
    }

    function onDirectReconnectRequested(hostUuid, displayName, useVdd) {
        if (hostUuid !== activeDirectHostUuid || !directLaunchController ||
                !directLaunchController.canReconnectAutomatically(hostUuid, activeDirectReconnectGeneration)) {
            return
        }
        ++reconnectRequestSerial
        pendingReconnectHostUuid = hostUuid
        pendingReconnectDisplayName = displayName || ""
        pendingReconnectUseVdd = useVdd
        pendingReconnectGeneration = activeDirectReconnectGeneration
    }

    function clearPendingReconnect() {
        pendingReconnectHostUuid = ""
        pendingReconnectDisplayName = ""
        pendingReconnectUseVdd = undefined
        pendingReconnectGeneration = ""
    }

    Connections {
        target: window.directLaunchController
        function onPowerIntentPublished(hostUuid) {
            if (window.pendingReconnectHostUuid === hostUuid) {
                ++window.reconnectRequestSerial
                window.clearPendingReconnect()
            }
        }
    }

    function onDirectSessionReadyForDeletion() {
        startDirectSessionTimer.stop()
        if (activeDirectSession) {
            try {
                activeDirectSession.stageStarting.disconnect(onDirectStageStarting)
                activeDirectSession.stageFailed.disconnect(onDirectStageFailed)
                activeDirectSession.connectionStarted.disconnect(onDirectConnectionStarted)
                activeDirectSession.displayLaunchError.disconnect(onDirectDisplayLaunchError)
                activeDirectSession.quitStarting.disconnect(onDirectQuitStarting)
                activeDirectSession.sessionFinished.disconnect(onDirectSessionFinished)
                activeDirectSession.readyForDeletion.disconnect(onDirectSessionReadyForDeletion)
                activeDirectSession.reconnectRequested.disconnect(onDirectReconnectRequested)
            } catch (e) {
                // Ignore if already disconnected
            }
        }
        activeDirectSession = null
        activeDirectHostUuid = ""
        activeDirectRequestToken = undefined
        activeDirectReconnectGeneration = ""
        gc()

        if (pendingReconnectHostUuid !== "" && directLaunchController) {
            const uuid = pendingReconnectHostUuid
            const disp = pendingReconnectDisplayName
            const vdd = pendingReconnectUseVdd
            const generation = pendingReconnectGeneration
            const serial = reconnectRequestSerial
            const controller = directLaunchController
            const requestToken = controller.requestToken
            clearPendingReconnect()
            Qt.callLater(function() {
                if (controller && controller === window.directLaunchController &&
                        serial === window.reconnectRequestSerial &&
                        requestToken === controller.requestToken &&
                        controller.canReconnectAutomatically(uuid, generation)) {
                    controller.launchAutomaticReconnect(uuid, generation, disp, vdd)
                }
            })
        }
    }

    Timer {
        id: startDirectSessionTimer
        repeat: false
        onTriggered: {
            gc()
            if (window.activeDirectSession && window.directLaunchController &&
                    window.directLaunchController.canStartPreparedSession(window.activeDirectHostUuid,
                                                                         window.activeDirectRequestToken)) {
                window.activeDirectSession.start()
            }
        }
    }

    // ==================== 窗口与托盘生命周期 ====================

    Component.onCompleted: {
        // 自定义便携构建不主动调用官方 AutoUpdateChecker.start()
        if (!AutoUpdateChecker.customPortableUpdatesDisabled && StreamingPreferences.autoUpdateCheck) {
            AutoUpdateChecker.start()
        }

        windowsWindowChrome.activate()
        var startMaximized = windowPlacement.restore(
                    StreamingPreferences.uiDisplayMode === StreamingPreferences.UI_MAXIMIZED)

        if (SystemProperties.hasDesktopEnvironment) {
            if (StreamingPreferences.uiDisplayMode === StreamingPreferences.UI_FULLSCREEN) {
                window.showFullScreen()
            } else if (startMaximized) {
                if (Qt.platform.os === "windows") {
                    window.opacity = 0
                    window.revealAfterFirstFrame = true
                    revealFallbackTimer.start()
                }
                window.showMaximized()
            } else {
                window.show()
            }
        } else {
            window.showFullScreen()
        }

        if (isNormalGuiMode) {
            doEarlyInit()
            startConfigurationChecks()
            if (!StreamingPreferences.backgroundSetupCompleted) {
                StreamingPreferences.backgroundSetupCompleted = true
                StreamingPreferences.save()
            }
        }
    }

    function exitApplication() {
        if (activeDirectSession && directLaunchController) {
            pendingExitAfterStreamStop = true
            directLaunchController.disconnectActiveSession()
            return
        }
        exiting = true
        StreamingPreferences.save()
        windowPlacement.flush()
        trayState.releaseTray()
        Qt.quit()
    }

    function minimizeToTray(previousFocus) {
        if (!trayCloseAllowed || trayState.minimizedToTray || SystemProperties.isApplicationQuitRequested()) {
            return
        }

        windowPlacement.flush()
        trayState.rememberFocus(previousFocus, window.Overlay.overlay)
        if (!trayState.beginMinimize()) {
            trayState.restoreFocus(window.activeFocusItem, window.Overlay.overlay,
                                   isNormalGuiMode ? mainWorkspace : stackView)
            return
        }
        window.hide()
    }

    function restoreFromTray() {
        if (!trayCloseAllowed || !trayState.minimizedToTray || SystemProperties.isApplicationQuitRequested()) {
            return
        }

        trayState.restoreWindow(window)
        window.raise()
        window.requestActivate()
        trayState.restoreFocus(window.activeFocusItem, window.Overlay.overlay,
                               isNormalGuiMode ? mainWorkspace : stackView)
    }

    function chooseCloseAction(action, remember, previousFocus) {
        if (remember) {
            StreamingPreferences.closeAction = action
            StreamingPreferences.save()
        }
        if (action === StreamingPreferences.CA_MINIMIZE_TO_TRAY) {
            Qt.callLater(window.minimizeToTray, previousFocus)
        } else if (action === StreamingPreferences.CA_EXIT) {
            Qt.callLater(window.exitApplication)
        }
    }

    onClosing: function(close) {
        if (SystemProperties.isApplicationQuitRequested() || !trayCloseAllowed ||
                StreamingPreferences.closeAction === StreamingPreferences.CA_EXIT ||
                !trayState.refreshAvailability()) {
            if (activeDirectSession && directLaunchController && !exiting) {
                close.accepted = false
                pendingExitAfterStreamStop = true
                directLaunchController.disconnectActiveSession()
                return
            }
            StreamingPreferences.save()
            windowPlacement.flush()
            return
        }

        close.accepted = false
        if (StreamingPreferences.closeAction === StreamingPreferences.CA_MINIMIZE_TO_TRAY) {
            Qt.callLater(window.minimizeToTray, window.activeFocusItem)
        } else if (!closeActionDialog.visible) {
            closeActionDialog.openWithFocus(window.activeFocusItem)
        }
    }

    TrayCloseState {
        id: trayState
        enabled: window.trayCloseAllowed
        windowVisible: window.visible
        windowVisibility: window.visibility
        queryBackend: function() { return SystemProperties.systemTrayBackend() }
        createTrayIcon: function(parent) {
            if (!window.trayIconComponent) {
                window.trayIconComponent = Qt.createComponent(Qt.resolvedUrl("TrayIcon.qml"))
            }
            if (window.trayIconComponent.status !== Component.Ready) {
                return null
            }
            return window.trayIconComponent.createObject(parent, {
                restoreWindow: window.restoreFromTray,
                exitMoonlight: window.exitApplication
            })
        }
        onRecoveryRequested: window.restoreFromTray()
    }

    CloseActionDialog {
        id: closeActionDialog
        onMinimizeRequested: function(remember, previousFocus) {
            window.chooseCloseAction(StreamingPreferences.CA_MINIMIZE_TO_TRAY, remember, previousFocus)
        }
        onExitRequested: function(remember) {
            window.chooseCloseAction(StreamingPreferences.CA_EXIT, remember)
        }
        onCancelRequested: function(previousFocus) {
            Qt.callLater(function() {
                if (window.trayCloseAllowed && !closeActionDialog.visible) {
                    trayState.rememberFocus(previousFocus, window.Overlay.overlay)
                    trayState.restoreFocus(window.activeFocusItem, window.Overlay.overlay,
                                           window.isNormalGuiMode ? mainWorkspace : stackView)
                }
            })
        }
    }

    function hasHardwareAccelerationChanged() {
        if (!SystemProperties.hasHardwareAcceleration && StreamingPreferences.videoDecoderSelection !== StreamingPreferences.VDS_FORCE_SOFTWARE) {
            if (SystemProperties.isRunningXWayland) {
                xWaylandDialog.open()
            } else {
                noHwDecoderDialog.open()
            }
        }
    }

    function hasUnmappedGamepadsChanged() {
        if (SystemProperties.unmappedGamepads) {
            unmappedGamepadDialog.unmappedGamepads = SystemProperties.unmappedGamepads
            unmappedGamepadDialog.open()
        }
    }

    // 轮询与手柄焦点联动
    Timer {
        id: inactivityTimer
        interval: 5 * 60000
        onTriggered: {
            if (!window.active && window.pollingActive) {
                ComputerManager.stopPollingAsync()
                window.pollingActive = false
            }
        }
    }

    onVisibleChanged: {
        if (!visible) {
            inactivityTimer.stop()
            if (pollingActive) {
                ComputerManager.stopPollingAsync()
                pollingActive = false
            }
        } else if (active) {
            inactivityTimer.stop()
            if (!pollingActive) {
                ComputerManager.startPolling()
                pollingActive = true
            }
        }
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active && !activeDirectSession)
    }

    onActiveChanged: {
        if (active) {
            if (isNormalGuiMode && mainWorkspace.isSettingsActive) {
                trayState.refreshAvailability()
            }
            inactivityTimer.stop()
            if (!pollingActive) {
                ComputerManager.startPolling()
                pollingActive = true
            }
        } else {
            inactivityTimer.restart()
        }
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active && !activeDirectSession)
    }

    // ==================== 48 dp 自定义标题栏（保留 toolBar 代理兼容 CLI Segue） ====================

    Item {
        id: toolBar
        property bool shown: true
        anchors.top: parent.top
        anchors.topMargin: -window.chromeInset
        anchors.left: parent.left
        anchors.right: parent.right
        height: shown ? UuTheme.titleBarHeight : 0
        visible: shown
        z: 10

        UuTitleBar {
            id: uuTitleBar
            anchors.fill: parent
            brandTitle: "Moonlight V+"
            brandIconSource: "qrc:/res/moonlight.svg"
            tintBrandIcon: false
            splitBackground: window.isNormalGuiMode
            showMenuButton: window.isNormalGuiMode
            showMinimizeButton: Qt.platform.os === "windows" && window.visibility !== Window.FullScreen
            showCloseButton: Qt.platform.os === "windows" && window.visibility !== Window.FullScreen
            handleQmlDrag: Qt.platform.os !== "windows" && !SystemProperties.isDarwin

            onMenuClicked: {
                if (titleOverflowMenu.opened) {
                    titleOverflowMenu.close()
                } else {
                    const pos = window.contentItem.mapFromItem(uuTitleBar.menuButtonItem, 0, uuTitleBar.menuButtonItem.height + 6)
                    titleOverflowMenu.x = Math.max(8, Math.min(pos.x - titleOverflowMenu.width + uuTitleBar.menuButtonItem.width, window.width - titleOverflowMenu.width - 8))
                    titleOverflowMenu.y = pos.y
                    titleOverflowMenu.open()
                }
            }
            onMinimizeClicked: windowsWindowChrome.minimize()
            onCloseClicked: windowsWindowChrome.close()
            onTitleDoubleClicked: windowsWindowChrome.toggleMaximized()
            onSystemMoveRequested: window.startSystemMove()
        }

        // 顶部标题栏下方极细分割线（仅右侧内容区）
        Rectangle {
            anchors.left: parent.left
            anchors.leftMargin: window.isNormalGuiMode ? UuTheme.sidebarWidth : 0
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: UuTheme.borderDivider
            opacity: 0.65
        }
    }

    // 标题栏精简菜单弹层（≡）
    Popup {
        id: titleOverflowMenu
        width: 184
        padding: 6
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: Rectangle {
            color: UuTheme.bgCard
            radius: UuTheme.radiusMd
            border.width: 1
            border.color: UuTheme.borderCard
        }

        contentItem: Column {
            id: overflowCol
            width: titleOverflowMenu.availableWidth
            spacing: 2

            readonly property var entries: [
                { key: "add", label: "手动添加主机", icon: "add-host", danger: false },
                { key: "all", label: "全部设备", icon: "all-devices", danger: false },
                { key: "settings", label: "设置", icon: "settings", danger: false },
                { key: "help", label: "使用指南", icon: "info", danger: false },
                { key: "quit", label: "退出程序", icon: "exit-remote", danger: true }
            ]

            Repeater {
                model: overflowCol.entries

                Rectangle {
                    id: overflowRow
                    required property var modelData
                    width: overflowCol.width
                    height: 36
                    radius: UuTheme.radiusSm
                    color: {
                        if (modelData.danger) {
                            if (ovMouse.pressed) return UuTheme.dangerPressedBg
                            if (ovMouse.containsMouse) return UuTheme.dangerHoverBg
                            return "transparent"
                        }
                        if (ovMouse.pressed) return UuTheme.surfacePressed
                        if (ovMouse.containsMouse) return UuTheme.surfaceHover
                        return "transparent"
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: UuTheme.spaceSm

                        UuIcon {
                            Layout.preferredWidth: UuTheme.iconSizeSm
                            Layout.preferredHeight: UuTheme.iconSizeSm
                            source: UuTheme.iconUrl(overflowRow.modelData.icon)
                            iconSize: UuTheme.iconSizeSm
                            color: overflowRow.modelData.danger ? UuTheme.textDanger : UuTheme.textPrimary
                        }

                        Text {
                            Layout.fillWidth: true
                            text: overflowRow.modelData.label
                            color: overflowRow.modelData.danger ? UuTheme.textDanger : UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                        }
                    }

                    MouseArea {
                        id: ovMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            var k = overflowRow.modelData.key
                            titleOverflowMenu.close()
                            if (k === "add") {
                                addPcDialog.open()
                            } else if (k === "all") {
                                mainWorkspace.openAllDevices()
                            } else if (k === "settings") {
                                mainWorkspace.openSettings(-1)
                            } else if (k === "help") {
                                if (SystemProperties.hasBrowser) {
                                    Qt.openUrlExternally("https://github.com/moonlight-stream/moonlight-docs/wiki/Setup-Guide")
                                }
                            } else if (k === "quit") {
                                window.exitApplication()
                            }
                        }
                    }
                }
            }
        }
    }

    // ==================== 正常 GUI 主工作区（920×680，240 侧栏 + 右侧内容） ====================

    UuMainWorkspace {
        id: mainWorkspace
        visible: window.isNormalGuiMode
        anchors.top: toolBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        focus: window.isNormalGuiMode
        launchController: window.directLaunchController
        pollingActive: window.pollingActive
        trayIntegrationAvailable: window.trayIntegrationAvailable

        onAddHostRequested: addPcDialog.open()
        onRequestRefreshPolling: window.refreshComputerPolling()
        onLaunchSessionReady: function(hostUuid, requestToken, sessionObj, appName, isResume) {
            window.startDirectDesktopSession(hostUuid, requestToken, sessionObj, appName, isResume)
        }
        onSettingsActivatedChanged: function(active) {
            if (active) {
                trayState.refreshAvailability()
            }
        }

        Keys.onEscapePressed: {
            if (activeSection !== "device") {
                activeSection = "device"
            } else {
                quitConfirmationDialog.open()
            }
        }
        Keys.onBackPressed: {
            if (activeSection !== "device") {
                activeSection = "device"
            } else {
                quitConfirmationDialog.open()
            }
        }
        Keys.onMenuPressed: mainWorkspace.openSettings(-1)
        Keys.onHangupPressed: mainWorkspace.openSettings(-1)
    }

    // ==================== CLI 模式专用 StackView（保持 CliStartStream/CliQuit/CliPair 100% 兼容） ====================

    StackView {
        id: stackView
        visible: !window.isNormalGuiMode
        anchors.fill: parent
        anchors.topMargin: -window.chromeInset
        focus: !window.isNormalGuiMode

        Component.onCompleted: {
            if (!window.isNormalGuiMode) {
                doEarlyInit()
                push(initialView)
            }
        }

        onCurrentItemChanged: {
            if (visible && currentItem) {
                currentItem.forceActiveFocus()
            }
        }
    }

    // ==================== 公共对话框（保留全部原有诊断与安全弹窗） ====================

    ErrorMessageDialog {
        id: noHwDecoderDialog
        text: Brand.text(qsTr("No functioning hardware accelerated video decoder was detected by Moonlight. " +
                              "Your streaming performance may be severely degraded in this configuration."))
        helpText: qsTr("Click the Help button for more information on solving this problem.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Fixing-Hardware-Decoding-Problems"
    }

    ErrorMessageDialog {
        id: xWaylandDialog
        text: qsTr("Hardware acceleration doesn't work on XWayland. Continuing on XWayland may result in poor streaming performance. " +
                   "Try running with QT_QPA_PLATFORM=wayland or switch to X11.")
        helpText: qsTr("Click the Help button for more information.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Fixing-Hardware-Decoding-Problems"
    }

    NavigableMessageDialog {
        id: wow64Dialog
        standardButtons: Dialog.Ok | Dialog.Cancel
        text: Brand.text(qsTr("This version of Moonlight isn't optimized for your PC. Please download the '%1' version of Moonlight for the best streaming performance.")).arg(SystemProperties.friendlyNativeArchName)
        onAccepted: {
            Qt.openUrlExternally("https://github.com/moonlight-stream/moonlight-qt/releases")
        }
    }

    ErrorMessageDialog {
        id: unmappedGamepadDialog
        property string unmappedGamepads: ""
        text: Brand.text(qsTr("Moonlight detected gamepads without a mapping:")) + "\n" + unmappedGamepads
        helpTextSeparator: "\n\n"
        helpText: qsTr("Click the Help button for information on how to map your gamepads.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Gamepad-Mapping"
    }

    NavigableMessageDialog {
        id: quitConfirmationDialog
        standardButtons: Dialog.Yes | Dialog.No
        text: qsTr("Are you sure you want to quit?")
        onAccepted: window.exitApplication()
    }

    ErrorMessageDialog {
        id: streamSegueErrorDialog
        property bool quitAfter: false
        onClosed: {
            if (quitAfter) {
                window.exitApplication()
            }
            text = ""
        }
    }

    GamepadKeyboard {
        id: gamepadKeyboard
    }

    UuDialog {
        id: addPcDialog
        title: "手动添加主机"
        primaryText: "添加"
        secondaryText: "取消"
        primaryEnabled: addPcInput.text.trim() !== ""

        onOpened: {
            addPcInput.text = ""
            addPcInput.forceActiveFocus()
        }

        onPrimaryClicked: {
            var hostText = addPcInput.text.trim()
            if (hostText !== "") {
                ComputerManager.addNewHostManually(hostText)
            }
            addPcDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "请输入目标主机的局域网 IP、外网 IP 或域名："
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            radius: UuTheme.radiusSm
            color: UuTheme.bgCard
            border.width: addPcInput.activeFocus ? 1.5 : 1
            border.color: addPcInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

            TextInput {
                id: addPcInput
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                verticalAlignment: TextInput.AlignVCenter
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeBody
                selectByMouse: true
                clip: true
                Keys.onReturnPressed: addPcDialog.primaryClicked()
                Keys.onEnterPressed: addPcDialog.primaryClicked()
            }

            Text {
                anchors.fill: parent
                anchors.leftMargin: 10
                verticalAlignment: Text.AlignVCenter
                visible: addPcInput.text === ""
                text: "例如 192.168.1.100"
                color: UuTheme.textMuted
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
            }
        }
    }
}
