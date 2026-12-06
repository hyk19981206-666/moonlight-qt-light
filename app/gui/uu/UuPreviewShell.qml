pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import "../theme"

// 独立假数据交互预览壳 (920x680 dp)：一键切换 5 种验收态，不含真实截图、私人数据或后端单例调用
Rectangle {
    id: root

    // "01_settings" | "03_device_online" | "14_device_connected" | "21_all_devices" | "22_device_offline"
    property string previewState: "01_settings"
    property bool showPreviewSwitcher: true
    property string lastActionHint: ""

    readonly property var presetDevices: [
        {
            id: "host-studio",
            name: "Studio-PC-Primary-Workstation",
            online: true,
            paired: true,
            busy: false,
            connected: root.previewState === "14_device_connected",
            supportsWakeOnLan: true,
            address: "192.168.10.24:47989",
            displayTarget: "2560x1440 · 120fps",
            badgeText: root.previewState === "14_device_connected" ? "已连接" : ""
        },
        {
            id: "host-dev",
            name: "RenderNode-02",
            online: true,
            paired: true,
            busy: false,
            connected: false,
            supportsWakeOnLan: true,
            address: "192.168.10.45:47989",
            displayTarget: "1920x1080 · 60fps",
            badgeText: ""
        },
        {
            id: "host-htpc",
            name: "LivingRoom-HTPC",
            online: false,
            paired: true,
            busy: false,
            connected: false,
            supportsWakeOnLan: true,
            address: "192.168.10.88:47989",
            displayTarget: "3840x2160 · 60fps",
            badgeText: ""
        }
    ]

    property string selectedDeviceId: "host-studio"
    property int settingsTabIndex: 0

    function applyPresetState(stateKey) {
        previewState = stateKey
        if (stateKey === "01_settings") {
            sidebar.activeSection = "settings"
        } else if (stateKey === "03_device_online") {
            sidebar.activeSection = "device"
            selectedDeviceId = "host-studio"
        } else if (stateKey === "14_device_connected") {
            sidebar.activeSection = "device"
            selectedDeviceId = "host-studio"
        } else if (stateKey === "21_all_devices") {
            sidebar.activeSection = "allDevices"
        } else if (stateKey === "22_device_offline") {
            sidebar.activeSection = "device"
            selectedDeviceId = "host-htpc"
        }
    }

    function currentDeviceObj() {
        for (let i = 0; i < presetDevices.length; ++i) {
            if (presetDevices[i].id === selectedDeviceId) {
                return presetDevices[i]
            }
        }
        return presetDevices.length > 0 ? presetDevices[0] : null
    }

    function matchesSearch(title, subtitle) {
        const q = settingsTabs.searchText.trim().toLowerCase()
        if (q === "") return true
        return title.toLowerCase().indexOf(q) >= 0 || subtitle.toLowerCase().indexOf(q) >= 0
    }

    width: UuTheme.windowWidth
    height: UuTheme.windowHeight
    color: UuTheme.bgContent
    focus: true

    Shortcut {
        sequence: "Ctrl+K"
        enabled: sidebar.activeSection === "settings"
        onActivated: settingsTabs.openSearch()
    }

    onPreviewStateChanged: applyPresetState(previewState)
    Component.onCompleted: applyPresetState(previewState)

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // 顶部 48 dp 标题栏
        UuTitleBar {
            Layout.fillWidth: true
            Layout.preferredHeight: UuTheme.titleBarHeight
            onMenuClicked: root.lastActionHint = "点击主菜单"
            onMinimizeClicked: root.lastActionHint = "点击最小化"
            onCloseClicked: root.lastActionHint = "点击关闭"
        }

        // 主体区域：左侧 240 dp 侧栏 + 右侧 x=280 dp 起点内容区
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            UuSidebar {
                id: sidebar
                Layout.preferredWidth: UuTheme.sidebarWidth
                Layout.fillHeight: true
                devices: root.presetDevices
                selectedDeviceId: root.selectedDeviceId
                activeSection: "settings"

                onDeviceSelected: function(index, device) {
                    activeSection = "device"
                    if (device && device.id) {
                        root.selectedDeviceId = String(device.id)
                        if (!device.online) root.previewState = "22_device_offline"
                        else if (device.connected) root.previewState = "14_device_connected"
                        else root.previewState = "03_device_online"
                    }
                }
                onAllDevicesClicked: {
                    activeSection = "allDevices"
                    root.previewState = "21_all_devices"
                }
                onSettingsClicked: {
                    activeSection = "settings"
                    root.previewState = "01_settings"
                }
            }

            // 右侧视图容器
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                // 1. 设备详情页（03 / 14 / 22）
                UuDeviceDetailPane {
                    id: detailPane
                    readonly property var dev: root.currentDeviceObj()
                    visible: sidebar.activeSection === "device"
                    anchors.fill: parent
                    hasDevice: dev !== null
                    deviceId: dev ? dev.id : ""
                    deviceName: dev ? dev.name : ""
                    online: dev ? dev.online : false
                    paired: dev ? dev.paired : false
                    busy: dev ? dev.busy : false
                    connectionState: (dev && dev.connected) ? "connected" : "disconnected"
                    supportsWakeOnLan: dev ? dev.supportsWakeOnLan : false
                    activeAddress: dev ? dev.address : ""
                    displayTargetLabel: dev ? dev.displayTarget : ""

                    onConnectClicked: root.applyPresetState("14_device_connected")
                    onDisconnectClicked: root.applyPresetState("03_device_online")
                    onShowStreamWindowClicked: root.lastActionHint = "显示远控窗口"
                    onWakeClicked: root.lastActionHint = "发送 WOL 魔术包"
                    onDiagnosticsClicked: root.lastActionHint = "打开连接诊断"
                    onSelectAddressClicked: root.lastActionHint = "选择连接地址"
                    onDisplayConfigClicked: root.lastActionHint = "配置显示目标"
                    onMenuButtonClicked: function(anchorItem) {
                        deviceMenu.openBelow(anchorItem)
                    }
                }

                // 2. 全部设备页（21）
                UuAllDevicesPane {
                    visible: sidebar.activeSection === "allDevices"
                    anchors.fill: parent
                    devices: root.presetDevices
                    onAddHostClicked: root.lastActionHint = "手动添加主机"
                    onRefreshClicked: root.lastActionHint = "刷新主机列表"
                    onDeviceClicked: function(index, device) {
                        if (device && device.id) {
                            root.selectedDeviceId = String(device.id)
                            sidebar.activeSection = "device"
                            root.previewState = device.online ? (device.connected ? "14_device_connected" : "03_device_online") : "22_device_offline"
                        }
                    }
                    onDeviceInfoClicked: function(index, device) {
                        root.lastActionHint = "查看设备信息: " + (device && device.name ? device.name : "")
                    }
                }

                // 3. 四标签设置页（01 / 15-20）
                Flickable {
                    id: settingsFlick
                    visible: sidebar.activeSection === "settings"
                    anchors.fill: parent
                    contentWidth: width
                    contentHeight: settingsCol.implicitHeight + UuTheme.spaceXl * 2
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    Column {
                        id: settingsCol
                        x: UuTheme.contentPaddingX
                        y: UuTheme.spaceLg
                        width: Math.max(200, settingsFlick.width - UuTheme.contentPaddingX * 2)
                        spacing: UuTheme.spaceLg

                        UuSettingsTabs {
                            id: settingsTabs
                            width: parent.width
                            currentIndex: root.settingsTabIndex
                            onTabSelected: function(idx) {
                                root.settingsTabIndex = idx
                            }
                        }

                        // Tab 0: 常规
                        Column {
                            visible: root.settingsTabIndex === 0
                            width: parent.width
                            spacing: UuTheme.spaceMd

                            UuSettingsCard {
                                id: genCard1
                                width: parent.width
                                readonly property bool m1: root.matchesSearch(autoStartRow.title, autoStartRow.subtitle)
                                readonly property bool m2: root.matchesSearch(wolRow.title, wolRow.subtitle)
                                visible: m1 || m2

                                UuToggleRow {
                                    id: autoStartRow
                                    visible: genCard1.m1
                                    iconSource: UuTheme.iconUrl("settings")
                                    title: "开机自动启动"
                                    checked: true
                                }

                                UuToggleRow {
                                    id: wolRow
                                    visible: genCard1.m2
                                    showTopDivider: genCard1.m1
                                    iconSource: ""
                                    title: "允许接收局域网唤醒状态"
                                    subtitle: "启动后自动同步已配对主机的在线状态"
                                    linkText: "查看说明"
                                    checked: true
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(sleepRow.title, sleepRow.subtitle)

                                UuToggleRow {
                                    id: sleepRow
                                    iconSource: UuTheme.iconUrl("display")
                                    title: "串流期间防止电脑休眠"
                                    subtitle: "阻止本机在远控过程中自动息屏或进入睡眠"
                                    checked: true
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(updateRow.title, updateRow.subtitle)

                                UuToggleRow {
                                    id: updateRow
                                    iconSource: UuTheme.iconUrl("refresh")
                                    title: "自动检查客户端更新"
                                    subtitle: "仅在空闲时检查新版本提示，不中断当前会话"
                                    checked: false
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(topWindowRow.title, topWindowRow.subtitle)

                                UuToggleRow {
                                    id: topWindowRow
                                    iconSource: UuTheme.iconUrl("window-mode")
                                    title: "允许画中画小窗保持置顶"
                                    subtitle: "小窗模式下可始终悬浮于其他窗口上方"
                                    checked: true
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(clipboardRow.title, clipboardRow.subtitle)

                                UuToggleRow {
                                    id: clipboardRow
                                    iconSource: UuTheme.iconUrl("clipboard")
                                    title: "双向剪贴板同步"
                                    subtitle: "开启后支持主控端与被控端同步文本剪贴板"
                                    checked: true
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(savePathRow.title, savePathRow.subtitle)

                                UuActionRow {
                                    id: savePathRow
                                    iconSource: UuTheme.iconUrl("folder")
                                    title: "远控文件与日志存储路径"
                                    subtitle: "Documents/Moonlight/Captures"
                                    showEditButton: true
                                    showBrowseButton: true
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(closeActionRow.title, closeActionRow.subtitle)

                                UuChoiceRow {
                                    id: closeActionRow
                                    iconSource: UuTheme.iconUrl("window-close")
                                    title: "关闭主窗口时"
                                    options: ["询问", "最小化到系统托盘", "直接退出程序"]
                                    currentIndex: 1
                                }
                            }
                        }

                        // Tab 1: 安全
                        Column {
                            visible: root.settingsTabIndex === 1
                            width: parent.width
                            spacing: UuTheme.spaceMd

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(tlsRow.title, tlsRow.subtitle)

                                UuToggleRow {
                                    id: tlsRow
                                    iconSource: UuTheme.iconUrl("security-shield")
                                    title: "强制启用 TLS 证书校验"
                                    subtitle: "仅与完成 PIN 码配对的可信主机建立加密控制通道"
                                    checked: true
                                }
                            }

                            UuSettingsCard {
                                id: secCard2
                                width: parent.width
                                readonly property bool m1: root.matchesSearch(lockRow.title, lockRow.subtitle)
                                readonly property bool m2: root.matchesSearch(verifyModeRow.title, verifyModeRow.subtitle)
                                visible: m1 || m2

                                UuToggleRow {
                                    id: lockRow
                                    visible: secCard2.m1
                                    iconSource: UuTheme.iconUrl("security-shield")
                                    title: "远控结束后自动锁定被控端"
                                    subtitle: "断开会话时发送锁屏指令以保护主机隐私"
                                    checked: false
                                }

                                UuChoiceRow {
                                    id: verifyModeRow
                                    visible: secCard2.m2
                                    showTopDivider: secCard2.m1
                                    iconSource: ""
                                    title: "主机配对校验方式"
                                    options: ["4 位动态 PIN 码", "本地证书指纹校验"]
                                    currentIndex: 0
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(muteHostRow.title, muteHostRow.subtitle)

                                UuToggleRow {
                                    id: muteHostRow
                                    iconSource: UuTheme.iconUrl("sound-muted")
                                    title: "串流时静音远端主机扬声器"
                                    subtitle: "音频仅在本地设备播放，避免主机端外放"
                                    checked: true
                                }
                            }
                        }

                        // Tab 2: 键盘
                        Column {
                            visible: root.settingsTabIndex === 2
                            width: parent.width
                            spacing: UuTheme.spaceMd

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(sysKeyRow.title, sysKeyRow.subtitle)

                                UuToggleRow {
                                    id: sysKeyRow
                                    iconSource: UuTheme.iconUrl("keyboard")
                                    title: "转发系统快捷键到远端"
                                    subtitle: "全屏模式下将 Alt+Tab、Win 键直接发送给被控主机"
                                    checked: true
                                }
                            }

                            UuSettingsCard {
                                id: kbShortcutsCard
                                width: parent.width
                                readonly property bool m0: root.matchesSearch(shortcutHeader.title, shortcutHeader.subtitle)
                                readonly property bool m1: root.matchesSearch(scMouse.title, "")
                                readonly property bool m2: root.matchesSearch(scStats.title, "")
                                readonly property bool m3: root.matchesSearch(scFullscreen.title, "")
                                readonly property bool m4: root.matchesSearch(scExit.title, "")
                                visible: m0 || m1 || m2 || m3 || m4

                                UuActionRow {
                                    id: shortcutHeader
                                    visible: kbShortcutsCard.m0
                                    iconSource: UuTheme.iconUrl("keyboard")
                                    title: "功能快捷键"
                                    subtitle: "以下快捷键仅在控制端本地触发，不会发送到被控主机。"
                                    actionText: "还原默认按键"
                                }

                                UuShortcutRow {
                                    id: scMouse
                                    visible: kbShortcutsCard.m1
                                    showTopDivider: kbShortcutsCard.m0
                                    title: "切换相对/绝对鼠标模式"
                                    keys: ["Ctrl", "Alt", "M"]
                                }

                                UuShortcutRow {
                                    id: scStats
                                    visible: kbShortcutsCard.m2
                                    showTopDivider: kbShortcutsCard.m0 || kbShortcutsCard.m1
                                    title: "显示/隐藏性能统计浮层"
                                    keys: ["Ctrl", "Alt", "Shift", "S"]
                                }

                                UuShortcutRow {
                                    id: scFullscreen
                                    visible: kbShortcutsCard.m3
                                    showTopDivider: kbShortcutsCard.m0 || kbShortcutsCard.m1 || kbShortcutsCard.m2
                                    title: "切换全屏 / 窗口模式"
                                    keys: ["Ctrl", "Alt", "F"]
                                }

                                UuShortcutRow {
                                    id: scExit
                                    visible: kbShortcutsCard.m4
                                    showTopDivider: kbShortcutsCard.m0 || kbShortcutsCard.m1 || kbShortcutsCard.m2 || kbShortcutsCard.m3
                                    title: "退出当前远控会话"
                                    keys: ["Ctrl", "Alt", "Shift", "Q"]
                                }
                            }

                            UuSettingsCard {
                                width: parent.width
                                visible: root.matchesSearch(macMapRow.title, macMapRow.subtitle)

                                UuChoiceRow {
                                    id: macMapRow
                                    iconSource: UuTheme.iconUrl("keyboard")
                                    title: "跨平台修饰键映射"
                                    options: ["默认映射", "交换 Command 与 Control"]
                                    currentIndex: 0
                                }
                            }
                        }

                        // Tab 3: 网络
                        Column {
                            visible: root.settingsTabIndex === 3
                            width: parent.width
                            spacing: UuTheme.spaceMd

                            UuSettingsCard {
                                id: netCard
                                width: parent.width
                                readonly property bool m1: root.matchesSearch(bitrateRow.title, bitrateRow.subtitle)
                                readonly property bool m2: root.matchesSearch(proxyRow.title, proxyRow.subtitle)
                                visible: m1 || m2

                                UuChoiceRow {
                                    id: bitrateRow
                                    visible: netCard.m1
                                    iconSource: UuTheme.iconUrl("network-signal")
                                    title: "默认视频码率策略"
                                    subtitle: "局域网推荐 50 Mbps 以上以保持高帧率画质"
                                    options: ["自动匹配", "20 Mbps", "50 Mbps", "100 Mbps"]
                                    currentIndex: 2
                                }

                                UuChoiceRow {
                                    id: proxyRow
                                    visible: netCard.m2
                                    showTopDivider: netCard.m1
                                    iconSource: UuTheme.iconUrl("network-signal")
                                    title: "代理设置"
                                    options: ["不使用代理", "跟随系统代理", "自定义 HTTP 代理"]
                                    currentIndex: 0
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 设备三点菜单浮层
    UuDeviceActionMenu {
        id: deviceMenu
        parent: root
        onRefreshClicked: root.lastActionHint = "刷新当前设备"
        onRenameClicked: root.lastActionHint = "重命名当前设备"
        onSpecifyDesktopClicked: root.lastActionHint = "手动指定桌面/地址"
        onDeleteClicked: root.lastActionHint = "删除设备"
    }

    // 右下角轻量 5 态验收切换胶囊（测试专用，可通过 showPreviewSwitcher=false 隐藏）
    Rectangle {
        visible: root.showPreviewSwitcher
        z: 100
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 12
        width: switcherRow.implicitWidth + 16
        height: 34
        radius: UuTheme.radiusPill
        color: UuTheme.withAlpha(UuTheme.networkOverlayBg, 0.88)

        Row {
            id: switcherRow
            anchors.centerIn: parent
            spacing: 4

            Repeater {
                model: [
                    { key: "01_settings", label: "01 设置" },
                    { key: "03_device_online", label: "03 在线" },
                    { key: "14_device_connected", label: "14 已连" },
                    { key: "21_all_devices", label: "21 全部" },
                    { key: "22_device_offline", label: "22 离线" }
                ]

                Rectangle {
                    id: statePill
                    required property var modelData
                    readonly property bool active: root.previewState === modelData.key

                    width: pillTxt.implicitWidth + 14
                    height: 24
                    radius: UuTheme.radiusPill
                    color: active ? UuTheme.accentPrimary : (pillMouse.containsMouse ? "#33FFFFFF" : "transparent")

                    Text {
                        id: pillTxt
                        anchors.centerIn: parent
                        text: statePill.modelData.label
                        color: "#FFFFFF"
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 11
                        font.weight: statePill.active ? Font.Medium : Font.Normal
                    }

                    MouseArea {
                        id: pillMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.applyPresetState(statePill.modelData.key)
                    }
                }
            }
        }
    }
}
