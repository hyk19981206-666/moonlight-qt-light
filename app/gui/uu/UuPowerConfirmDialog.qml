import QtQuick
import QtQuick.Layouts
import "../theme"

// 远程主机重启/关机浅色二次确认弹窗
UuDialog {
    id: root

    // 0 = 重启 (Restart), 1 = 关机 (Shutdown)，与 HostPowerController.Action 对齐
    property string hostUuid: ""
    property string hostName: ""
    property int actionType: 0
    property bool busy: false

    readonly property bool isShutdown: actionType === 1
    readonly property string actionLabel: isShutdown ? "关机" : "重启"
    readonly property string displayHostName: hostName !== "" ? hostName : hostUuid

    signal confirmed(string hostUuid, int actionType)
    signal cancelled()

    function openForHost(uuid: string, name: string, action: int) {
        hostUuid = uuid
        hostName = name
        actionType = action
        open()
    }

    dialogWidth: 440
    title: isShutdown ? "确认关闭远程设备" : "确认重启远程设备"
    primaryText: isShutdown ? "确认关机" : "确认重启"
    secondaryText: "取消"
    showPrimaryButton: true
    showSecondaryButton: true
    primaryDanger: true
    primaryEnabled: !busy && hostUuid !== ""

    onPrimaryClicked: {
        const targetUuid = root.hostUuid
        const targetAction = root.actionType
        root.close()
        root.confirmed(targetUuid, targetAction)
    }

    onSecondaryClicked: {
        root.cancelled()
    }

    // 醒目危险警示与目标设备卡片
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: warningRow.implicitHeight + 24
        radius: UuTheme.radiusSm
        color: "#FFF5F5"
        border.width: 1
        border.color: "#F5C6CB"

        RowLayout {
            id: warningRow
            anchors.fill: parent
            anchors.margins: 12
            spacing: 12

            Rectangle {
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                Layout.alignment: Qt.AlignTop
                radius: 14
                color: UuTheme.statusDanger

                Text {
                    anchors.centerIn: parent
                    text: "!"
                    color: UuTheme.textOnAccent
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: 15
                    font.weight: Font.Bold
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Text {
                    Layout.fillWidth: true
                    text: root.isShutdown
                          ? ("即将关闭远程设备：" + root.displayHostName)
                          : ("即将重启远程设备：" + root.displayHostName)
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeBody
                    font.weight: Font.Bold
                    wrapMode: Text.WordWrap
                }

                Text {
                    Layout.fillWidth: true
                    text: root.isShutdown
                          ? "设备将立即执行系统关机，关机后需通过远程开机（WOL）或现场开机才能重新连接。"
                          : "设备将立即执行系统重启，重启完成前将暂时无法连接。"
                    color: UuTheme.textDanger
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    // 数据保存提醒
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6

        Text {
            Layout.fillWidth: true
            text: "操作前请确认："
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            font.weight: Font.Medium
        }

        Text {
            Layout.fillWidth: true
            text: "• 请先保存远程主机上未保存的文档、代码或游戏进度，避免强制" + root.actionLabel + "导致数据丢失。\n• 若当前正在串流该设备，本机串流会话将会自动断开。"
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            lineHeight: 1.45
            wrapMode: Text.WordWrap
        }
    }
}
