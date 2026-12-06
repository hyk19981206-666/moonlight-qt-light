import QtQuick
import "../theme"

// 设备状态胶囊（在线黑底+绿点、离线浅灰、连接中/已连接/忙碌态）
Rectangle {
    id: root

    // "online" | "offline" | "connecting" | "connected" | "busy"
    property string status: "online"
    property string customLabel: ""

    readonly property bool isOnline: status === "online"
    readonly property bool isOffline: status === "offline"
    readonly property bool isConnecting: status === "connecting" || status === "connected"
    readonly property bool isBusy: status === "busy"

    readonly property string displayLabel: {
        if (customLabel !== "") {
            return customLabel
        }
        if (isOffline) return "离线"
        if (status === "connecting") return "连接中"
        if (status === "connected") return "被控中"
        if (isBusy) return "忙碌"
        return "在线"
    }

    implicitWidth: badgeRow.implicitWidth + 16
    implicitHeight: 22
    width: implicitWidth
    height: implicitHeight
    radius: UuTheme.radiusPill

    color: isOnline ? UuTheme.statusOnlineBg
         : (isConnecting ? UuTheme.bgConnectionBanner
         : (isBusy ? UuTheme.withAlpha(UuTheme.statusWarning, 0.16) : UuTheme.statusOfflineBg))

    Row {
        id: badgeRow
        anchors.centerIn: parent
        spacing: 5

        Rectangle {
            visible: !root.isOffline
            width: 6
            height: 6
            radius: 3
            anchors.verticalCenter: parent.verticalCenter
            color: root.isOnline ? UuTheme.statusOnlineDot
                 : (root.isConnecting ? UuTheme.accentPrimary : UuTheme.statusWarning)
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: root.displayLabel
            color: root.isOnline ? UuTheme.textOnAccent
                 : (root.isConnecting ? UuTheme.accentPrimary
                 : (root.isBusy ? UuTheme.statusWarning : UuTheme.statusOfflineText))
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeMicro
            font.weight: Font.Medium
        }
    }
}
