pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import StreamingPreferences 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0

import "../theme"

// 设置 · 键盘标签页：系统键捕获、键位交换、鼠标与触控板、手柄全部属性 + 内置快捷键胶囊表
Column {
    id: root

    width: parent ? parent.width : 560
    spacing: UuTheme.spaceLg

    property int captureSysKeysSelection: StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF
                                          ? StreamingPreferences.captureSysKeysMode
                                          : StreamingPreferences.CSK_FULLSCREEN
    property int lastAbsoluteMouseMode: StreamingPreferences.mouseMode === StreamingPreferences.MM_ABSOLUTE_VIDEO
                                        ? StreamingPreferences.MM_ABSOLUTE_VIDEO
                                        : StreamingPreferences.MM_ABSOLUTE_LOCAL

    readonly property var quitComboOptions: {
        var nav = SdlGamepadKeyNavigation
        var swap = StreamingPreferences.swapFaceButtons
        var face = function(i) { return nav.faceButtonGlyph(swap ? (i ^ 1) : i) }
        var lb = nav.leftShoulderName()
        var rb = nav.rightShoulderName()
        return [
            { label: nav.startButtonName() + "+" + nav.selectButtonName() + "+" + lb + "+" + rb + "（默认）", value: StreamingPreferences.GQC_DEFAULT },
            { label: nav.selectButtonName() + "+" + lb + "+" + rb + "+" + face(3), value: StreamingPreferences.GQC_SELECT_L1_R1_Y },
            { label: nav.startButtonName() + "+" + lb + "+" + rb + "+" + face(0), value: StreamingPreferences.GQC_START_L1_R1_A },
            { label: nav.startButtonName() + "+" + lb + "+" + rb + "+" + face(1), value: StreamingPreferences.GQC_START_L1_R1_B },
            { label: lb + "+" + rb + "+" + face(2) + "+" + face(3), value: StreamingPreferences.GQC_L1_R1_X_Y },
            { label: lb + "+" + rb + "+" + face(0) + "+" + face(1), value: StreamingPreferences.GQC_L1_R1_A_B }
        ]
    }

    readonly property var hapticsOptions: SystemProperties.hasPhysicalDualSenseHaptics
        ? [
            { label: "物理 DualSense（原生 HD 触觉）", value: StreamingPreferences.DSHM_PHYSICAL },
            { label: "模拟 DualSense（震动马达分析）", value: StreamingPreferences.DSHM_EMULATED }
        ]
        : [
            { label: "模拟 DualSense（震动马达分析）", value: StreamingPreferences.DSHM_EMULATED }
        ]

    function indexForValue(list, val) {
        for (var i = 0; i < list.length; ++i) {
            if (list[i].value === val) {
                return i
            }
        }
        return 0
    }

    // 卡片 1：键盘与系统快捷键捕获
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_captureSysKeysMode"
            visible: SystemProperties.hasDesktopEnvironment
            iconSource: UuTheme.iconUrl("keyboard")
            title: "捕获系统级键盘快捷键"
            subtitle: "将 Alt+Tab、Win 键等系统组合键转发到远程主机（Ctrl+Alt+Del 受系统保护无法拦截）。"
            checked: StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF
            onToggled: function(val) {
                StreamingPreferences.captureSysKeysMode = val
                    ? root.captureSysKeysSelection
                    : StreamingPreferences.CSK_OFF
            }
        }

        UuChoiceRow {
            objectName: "setting_captureSysKeysScope"
            visible: SystemProperties.hasDesktopEnvironment
            showTopDivider: true
            title: "系统快捷键捕获范围"
            subtitle: "选择何时拦截本地系统快捷键。"
            enabled: StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF
            options: [
                { label: "仅全屏时", value: StreamingPreferences.CSK_FULLSCREEN },
                { label: "始终捕获", value: StreamingPreferences.CSK_ALWAYS }
            ]
            currentIndex: root.captureSysKeysSelection === StreamingPreferences.CSK_ALWAYS ? 1 : 0
            onOptionSelected: function(idx, opt) {
                root.captureSysKeysSelection = opt.value
                if (StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF) {
                    StreamingPreferences.captureSysKeysMode = opt.value
                }
            }
        }

        UuToggleRow {
            objectName: "setting_swapWinAltKeys"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("keyboard")
            title: "交换 Win 与 Alt 键"
            subtitle: "适用于跨平台或习惯 macOS 修饰键布局的用户。"
            checked: StreamingPreferences.swapWinAltKeys
            onToggled: function(val) { StreamingPreferences.swapWinAltKeys = val }
        }
    }

    // 卡片 2：鼠标与触控
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_mouseMode"
            iconSource: UuTheme.iconUrl("mouse")
            title: "绝对鼠标模式（远程桌面推荐）"
            subtitle: "直接同步指针位置而非相对位移（串流中可按 Ctrl+Alt+Shift+M 切换相对游戏模式）。"
            checked: StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE
            onToggled: function(val) {
                if (val) {
                    StreamingPreferences.mouseMode = root.lastAbsoluteMouseMode
                } else {
                    root.lastAbsoluteMouseMode = StreamingPreferences.mouseMode === StreamingPreferences.MM_ABSOLUTE_VIDEO
                                                 ? StreamingPreferences.MM_ABSOLUTE_VIDEO
                                                 : StreamingPreferences.MM_ABSOLUTE_LOCAL
                    StreamingPreferences.mouseMode = StreamingPreferences.MM_RELATIVE
                }
            }
        }

        UuToggleRow {
            objectName: "setting_mouseLocalCursor"
            showTopDivider: true
            title: "在本地渲染远程光标"
            subtitle: "绝对鼠标模式下由本地光标即时呈现指针以降低体感延迟（串流中按 Ctrl+Alt+Shift+C 切换）。"
            enabled: StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE
            checked: StreamingPreferences.mouseMode === StreamingPreferences.MM_ABSOLUTE_LOCAL
            onToggled: function(val) {
                if (StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE) {
                    StreamingPreferences.mouseMode = val ? StreamingPreferences.MM_ABSOLUTE_LOCAL
                                                         : StreamingPreferences.MM_ABSOLUTE_VIDEO
                }
            }
        }

        UuChoiceRow {
            objectName: "setting_pointerRegionLockMode"
            showTopDivider: true
            title: "指针区域锁定"
            subtitle: "在绝对鼠标模式下将指针限制在串流画面区域内（串流中按 Ctrl+Alt+Shift+L 切换）。"
            enabled: StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE
            options: [
                { label: "自动", value: StreamingPreferences.PRL_AUTO },
                { label: "关闭", value: StreamingPreferences.PRL_OFF },
                { label: "始终锁定", value: StreamingPreferences.PRL_ALWAYS }
            ]
            currentIndex: StreamingPreferences.pointerRegionLockMode
            onOptionSelected: function(idx, opt) { StreamingPreferences.pointerRegionLockMode = opt.value }
        }

        UuToggleRow {
            objectName: "setting_swapMouseButtons"
            showTopDivider: true
            title: "交换鼠标左右键"
            checked: StreamingPreferences.swapMouseButtons
            onToggled: function(val) { StreamingPreferences.swapMouseButtons = val }
        }

        UuToggleRow {
            objectName: "setting_reverseScrollDirection"
            showTopDivider: true
            title: "反转鼠标滚轮方向"
            checked: StreamingPreferences.reverseScrollDirection
            onToggled: function(val) { StreamingPreferences.reverseScrollDirection = val }
        }

        UuToggleRow {
            objectName: "setting_absoluteTouchMode"
            showTopDivider: true
            title: "将触摸屏作为虚拟触控板使用"
            subtitle: "开启后以相对手势控制光标；关闭则直接点按屏幕绝对位置。"
            checked: !StreamingPreferences.absoluteTouchMode
            onToggled: function(val) { StreamingPreferences.absoluteTouchMode = !val }
        }

        UuToggleRow {
            objectName: "setting_enableNativeTouchpad"
            showTopDivider: true
            title: "启用精确触控板原生多点输入"
            subtitle: "向兼容的 Sunshine 主机直传原生多指触控板接触点（下次串流生效）。"
            checked: StreamingPreferences.enableNativeTouchpad
            onToggled: function(val) { StreamingPreferences.enableNativeTouchpad = val }
        }
    }

    // 卡片 3：手柄控制与触觉反馈
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_enableGamepadUiNavigation"
            iconSource: UuTheme.iconUrl("gamepad")
            title: "允许使用手柄导航客户端界面"
            subtitle: "关闭后手柄不再操控主界面，不影响串流中的游戏输入。"
            checked: StreamingPreferences.enableGamepadUiNavigation
            onToggled: function(val) { StreamingPreferences.enableGamepadUiNavigation = val }
        }

        UuToggleRow {
            objectName: "setting_swapFaceButtons"
            showTopDivider: true
            title: "交换 A/B 与 X/Y 按键（任天堂布局）"
            checked: StreamingPreferences.swapFaceButtons
            onToggled: function(val) { StreamingPreferences.swapFaceButtons = val }
        }

        UuSettingRowFrame {
            objectName: "setting_gamepadDeadzone"
            showTopDivider: true
            title: "摇杆死区补偿"
            subtitle: "忽略低于此百分比的摇杆偏移（0% 表示原始直通）。"

            Slider {
                id: deadzoneSlider
                width: 140
                from: 0
                to: 30
                stepSize: 1
                snapMode: Slider.SnapAlways
                value: StreamingPreferences.gamepadDeadzone
                onMoved: StreamingPreferences.gamepadDeadzone = Math.round(value)
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: 36
                horizontalAlignment: Text.AlignRight
                text: Math.round(deadzoneSlider.value) + "%"
                color: UuTheme.accentPrimary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
                font.weight: Font.Medium
            }
        }

        UuToggleRow {
            objectName: "setting_multiController"
            showTopDivider: true
            title: "强制 1 号手柄始终保持连接"
            subtitle: "即使本机未插入手柄也向主机声明 1 号手柄在线（适用于不支持热插拔的老游戏）。"
            checked: !StreamingPreferences.multiController
            onToggled: function(val) { StreamingPreferences.multiController = !val }
        }

        UuToggleRow {
            objectName: "setting_gamepadMouse"
            showTopDivider: true
            title: "长按 " + SdlGamepadKeyNavigation.startButtonName() + " 启用手柄模拟鼠标"
            subtitle: "关闭时，长按 " + SdlGamepadKeyNavigation.startButtonName() + " 将改为打开串流悬浮菜单。"
            checked: StreamingPreferences.gamepadMouse
            onToggled: function(val) { StreamingPreferences.gamepadMouse = val }
        }

        UuToggleRow {
            objectName: "setting_backgroundGamepad"
            visible: SystemProperties.hasDesktopEnvironment
            showTopDivider: true
            title: "窗口在后台时继续响应手柄输入"
            checked: StreamingPreferences.backgroundGamepad
            onToggled: function(val) { StreamingPreferences.backgroundGamepad = val }
        }

        UuChoiceRow {
            objectName: "setting_dualSenseHapticsMode"
            showTopDivider: true
            title: "DualSense 触觉反馈模式"
            subtitle: StreamingPreferences.dualSenseHapticsMode === StreamingPreferences.DSHM_PHYSICAL
                      ? "通过 USB 连接的 DualSense 3/4 声道直出原生 HD 触觉音频。"
                      : "接收压缩触觉分析信号并映射至普通手柄震动马达。"
            selectorMinWidth: 210
            options: root.hapticsOptions
            currentIndex: root.indexForValue(root.hapticsOptions, StreamingPreferences.dualSenseHapticsMode)
            onOptionSelected: function(idx, opt) { StreamingPreferences.dualSenseHapticsMode = opt.value }
        }

        UuChoiceRow {
            objectName: "setting_gamepadQuitCombo"
            showTopDivider: true
            title: "手柄退出串流组合键"
            subtitle: "按住组合键可安全断开当前串流会话。"
            selectorMinWidth: 210
            options: root.quitComboOptions
            currentIndex: root.indexForValue(root.quitComboOptions, StreamingPreferences.gamepadQuitCombo)
            onOptionSelected: function(idx, opt) { StreamingPreferences.gamepadQuitCombo = opt.value }
        }
    }

    // 卡片 4：串流内置快捷键总览（只读浅蓝等宽胶囊）
    UuSettingsCard {
        width: parent.width

        UuActionRow {
            objectName: "setting_shortcutsHeader"
            iconSource: UuTheme.iconUrl("keyboard")
            title: "串流功能快捷键"
            subtitle: "Moonlight V+ 内置串流控制快捷键（固定组合键，串流中直接生效）。"
            statusText: "内置只读"
        }

        Repeater {
            model: [
                { label: "打开 / 关闭串流控制菜单", keys: ["Ctrl", "Alt", "Shift", "O"] },
                { label: "断开远程串流连接", keys: ["Ctrl", "Alt", "Shift", "Q"] },
                { label: "切换全屏 / 窗口模式", keys: ["Ctrl", "Alt", "Shift", "X"] },
                { label: "显示 / 隐藏性能统计浮层", keys: ["Ctrl", "Alt", "Shift", "S"] },
                { label: "切换绝对 / 相对鼠标模式", keys: ["Ctrl", "Alt", "Shift", "M"] },
                { label: "切换本地 / 视频光标", keys: ["Ctrl", "Alt", "Shift", "C"] },
                { label: "切换主机视频光标 (Sunshine)", keys: ["Ctrl", "Alt", "Shift", "N"] },
                { label: "切换指针区域锁定", keys: ["Ctrl", "Alt", "Shift", "L"] },
                { label: "捕获 / 释放鼠标键盘输入", keys: ["Ctrl", "Alt", "Shift", "Z"] },
                { label: "发送本地文本剪贴板", keys: ["Ctrl", "Alt", "Shift", "V"] },
                { label: "最小化串流窗口", keys: ["Ctrl", "Alt", "Shift", "D"] },
                { label: "切换系统快捷键捕获", keys: ["Ctrl", "Alt", "Shift", "K"] },
                { label: "退出主机应用并退出客户端", keys: ["Ctrl", "Alt", "Shift", "E"] }
            ]

            UuShortcutRow {
                required property var modelData
                showTopDivider: true
                reserveIconSpace: true
                title: modelData.label
                keys: modelData.keys
                editable: false
            }
        }
    }
}
