pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls

import AutoUpdateChecker 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import UsbForwardingEnvironment 1.0
import UsbForwardingBackend 1.0

import "../theme"
import "../settings"

// 设置 · 安全标签页：便携更新防覆盖保护、麦克风权限、USB 设备转发、物理屏防窥指引
Column {
    id: root

    width: parent ? parent.width : 560
    spacing: UuTheme.spaceLg

    readonly property bool isMac: SystemProperties.isDarwin
    readonly property bool isLinux: SystemProperties.isLinux
    readonly property string usbipdUrl: "https://github.com/dorssel/usbipd-win/releases/latest"

    function openExternal(url) {
        if (!Qt.openUrlExternally(url)) {
            ToolTip.show("当前环境未检测到可用浏览器。", 3000)
        }
    }

    function usbEnvStatusText() {
        if (UsbForwardingEnvironment.checking) {
            return "正在检测 USB 共享服务环境…"
        }
        switch (UsbForwardingEnvironment.state) {
        case UsbForwardingEnvironment.Checking:
            return "正在检测 USB 共享服务环境…"
        case UsbForwardingEnvironment.DriverStopped:
            return root.isLinux
                   ? "USB/IP 内核模块尚未加载，共享设备时将自动加载。"
                   : "USB 驱动未运行，请以管理员权限启动 VBoxUSBMon 或重启 Windows。"
        case UsbForwardingEnvironment.CheckFailed:
            return root.isMac
                   ? "无法校验内置 USB 共享服务，请重新部署客户端。"
                   : (root.isLinux ? "无法校验 usbip 环境，请检查安装。" : "无法校验 usbipd-win 服务与驱动状态。")
        case UsbForwardingEnvironment.Ready:
            return (root.isMac || root.isLinux)
                   ? (UsbForwardingEnvironment.usbipdVersion + " · 就绪")
                   : ("v" + UsbForwardingEnvironment.usbipdVersion + " · 服务运行中")
        case UsbForwardingEnvironment.ServiceStopped:
            return "已安装 (v" + UsbForwardingEnvironment.usbipdVersion + ")，当前服务未运行。"
        case UsbForwardingEnvironment.NotInstalled:
        default:
            return root.isMac
                   ? "未找到内置 USB 共享服务。"
                   : (root.isLinux ? "未安装 usbip 工具包（usbip-utils / linux-tools）。" : "未安装 usbipd-win，无法共享本地 USB 设备。")
        }
    }

    Component.onCompleted: {
        if (SystemProperties.usbForwardingAvailable) {
            UsbForwardingEnvironment.refresh()
        }
    }

    onVisibleChanged: {
        if (visible && SystemProperties.usbForwardingAvailable) {
            UsbForwardingEnvironment.refresh()
        }
    }

    // 卡片 1：更新防覆盖保护与版本安全
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_autoUpdateCheck"
            iconSource: UuTheme.iconUrl("security-shield")
            title: "启动时自动检查官方更新"
            subtitle: AutoUpdateChecker.customPortableUpdatesDisabled
                      ? "定制便携版已禁用官方覆盖更新，避免自动覆盖定制界面或破坏 _rollback 回滚槽（原 INI 值已保留）。"
                      : "应用启动时自动检查新版本。"
            enabled: !AutoUpdateChecker.customPortableUpdatesDisabled
            checked: AutoUpdateChecker.customPortableUpdatesDisabled ? false : StreamingPreferences.autoUpdateCheck
            onToggled: function(val) {
                if (!AutoUpdateChecker.customPortableUpdatesDisabled) {
                    StreamingPreferences.autoUpdateCheck = val
                }
            }
        }

        UuActionRow {
            objectName: "setting_portableUpdateGuard"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("info")
            title: "便携版更新渠道保护"
            subtitle: AutoUpdateChecker.customPortableUpdatesDisabled
                      ? ("当前版本 " + SystemProperties.versionString + " · 已锁定禁止官方覆盖包写入")
                      : ("当前版本 " + SystemProperties.versionString)
            statusText: AutoUpdateChecker.customPortableUpdatesDisabled ? "已受保护" : "官方渠道"
        }
    }

    // 卡片 2：语音与防窥隐私权限
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_enableMicrophone"
            iconSource: UuTheme.iconUrl("mic-on")
            title: "允许麦克风音频串流"
            subtitle: "启动串流时向主机请求麦克风通道，并在协商成功后采集本地语音（串流菜单可随时静音或关闭）。"
            checked: StreamingPreferences.enableMicrophone
            onToggled: function(val) { StreamingPreferences.enableMicrophone = val }
        }

        UuActionRow {
            objectName: "setting_physicalDisplayGuide"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("display")
            title: "主机物理显示器防窥策略"
            subtitle: "可在各设备详情页点击「显示目标」，为已配对的 Foundation Sunshine 主机单独设置关闭物理屏或显示隐私画面。"
            statusText: "按主机独立配置"
        }
    }

    // 卡片 3：USB 设备转发权限管理
    UuSettingsCard {
        visible: SystemProperties.usbForwardingAvailable
        width: parent.width

        UuToggleRow {
            objectName: "setting_usbForwardingEnabled"
            iconSource: UuTheme.iconUrl("tools-cube")
            title: "启用 USB 设备转发"
            subtitle: "将本机手柄或外设转发给远程主机。关闭时不会探测或启动本地 USB/IP 服务。"
            checked: StreamingPreferences.usbForwardingEnabled
            onToggled: function(val) { StreamingPreferences.usbForwardingEnabled = val }
        }

        UuActionRow {
            objectName: "setting_usbEnvironment"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("diagnostics")
            title: (!root.isMac && !root.isLinux) ? "usbipd-win 共享服务" : "USB 共享服务状态"
            subtitle: root.usbEnvStatusText()
            linkText: (!root.isMac && !root.isLinux) ? "安装 / 修复" : ""
            actionText: "刷新"
            onLinkClicked: root.openExternal(root.usbipdUrl)
            onActionClicked: UsbForwardingEnvironment.refresh()
        }

        UuActionRow {
            objectName: "setting_usbForwardingBoundDevices"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("gamepad")
            title: "共享 USB 设备列表"
            subtitle: {
                var count = StreamingPreferences.usbForwardingBoundDevices ? StreamingPreferences.usbForwardingBoundDevices.length : 0
                return count > 0
                       ? ("已配置 " + count + " 个待共享设备。实际转发需在串流菜单中逐台确认。")
                       : "选择允许转发的本地 USB 设备（共享会接管该设备，停止共享后恢复本机使用）。"
            }
            actionText: "管理设备…"
            onActionClicked: usbBindDialog.open()
        }
    }

    UsbForwardingBindDialog {
        id: usbBindDialog
    }
}
