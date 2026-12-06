pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ".."
import "../theme"
import SystemProperties 1.0
import UsbForwardingBackend 1.0

// USB 设备共享管理对话框（UU 浅色风格）。平台语义不同：
//  - Windows：共享/停止共享触发一次 UAC（usbipd bind/unbind 写 HKLM 注册表，
//    需要管理员；每个设备一次）。bind 持久化在 usbipd 自己的注册表里。
//  - macOS：共享只是记在 Moonlight 偏好里，无提权；转发用的 serve 进程由
//    串流会话按需拉起。被 macOS 系统驱动占用（HID/存储/摄像头）的设备
//    显示「In use by macOS」，不可共享。
// 串流中是否真正转发，两平台都由悬浮菜单逐台确认。
NavigableDialog {
    id: dialog

    readonly property bool isMac: SystemProperties.isDarwin
    readonly property bool isLinux: SystemProperties.isLinux

    title: qsTr("Share USB devices")
    closePolicy: Popup.CloseOnEscape
    width: Math.max(380, Math.min(600, (Overlay.overlay ? Overlay.overlay.width : 640) - 48))
    standardButtons: Dialog.Close

    property string statusText: ""
    property bool statusIsError: false
    property bool pendingShare: false

    onOpened: {
        statusText = ""
        UsbForwardingBackend.refresh()
    }

    Connections {
        target: UsbForwardingBackend
        function onOperationFinished(success, message) {
            const activationHint = dialog.isMac || dialog.isLinux
                    ? qsTr("In a stream, open USB Devices in the overlay and select this device to activate forwarding.")
                    : qsTr("If sharing succeeds, open USB Devices in the overlay and select this device to activate forwarding.")
            dialog.statusText = success && dialog.pendingShare
                    ? message + "\n" + activationHint
                    : message
            dialog.statusIsError = !success
            dialog.pendingShare = false
        }
    }

    function deviceStatusText(d) {
        if (d.isReplaced !== undefined && d.isReplaced) {
            return qsTr("Device changed — release and share again")
        }
        if (d.isOccupied !== undefined && d.isOccupied) {
            return qsTr("In use by macOS")
        }
        if (!d.isConnected) {
            return d.isBound ? qsTr("Not connected") : ""
        }
        if (!d.isSupported) {
            return qsTr("Unsupported")
        }
        if (d.isAttached) {
            return qsTr("In use")
        }
        return d.isBound ? qsTr("Shared") : qsTr("Not shared")
    }

    function deviceStatusColor(d) {
        if (d.isReplaced !== undefined && d.isReplaced) {
            return UuTheme.statusDanger
        }
        if (d.isOccupied !== undefined && d.isOccupied) {
            return UuTheme.statusDanger
        }
        if (!d.isConnected || !d.isSupported) {
            return UuTheme.textMuted
        }
        if (d.isAttached) {
            return UuTheme.statusSuccess
        }
        return d.isBound ? UuTheme.accentPrimary : UuTheme.textMuted
    }

    contentItem: ColumnLayout {
        spacing: UuTheme.spaceMd

        // 接管语义警告
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: warningLayout.implicitHeight + 22
            radius: UuTheme.radiusDropdown
            color: UuTheme.dangerBg
            border.width: 1
            border.color: UuTheme.dangerBorder

            ColumnLayout {
                id: warningLayout
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: 14
                    rightMargin: 14
                }
                spacing: 4

                Text {
                    Layout.fillWidth: true
                    text: qsTr("A shared device is taken over by the forwarding service and becomes unavailable on this computer.")
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    lineHeight: 1.35
                    wrapMode: Text.Wrap
                }
                Text {
                    Layout.fillWidth: true
                    text: dialog.isMac
                          ? qsTr("To restore a device during a stream, release it from the USB Devices menu in the stream overlay or end the stream. Sharing is remembered by Moonlight and needs no administrator confirmation.")
                          : dialog.isLinux
                            ? qsTr("Stop sharing to restore it locally. Sharing takes over the device and asks for administrator confirmation; the authorization is remembered for a few minutes.")
                            : qsTr("Stop sharing to restore it. Sharing needs administrator confirmation, once per device.")
                    color: UuTheme.textSecondary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    lineHeight: 1.35
                    wrapMode: Text.Wrap
                }
            }
        }

        // 状态反馈行（bind/unbind 结果）
        Text {
            Layout.fillWidth: true
            visible: dialog.statusText !== ""
            text: dialog.statusText
            color: dialog.statusIsError ? UuTheme.statusDanger : UuTheme.accentPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            lineHeight: 1.35
            wrapMode: Text.Wrap
        }

        // 错误 / 空态
        Text {
            Layout.fillWidth: true
            visible: UsbForwardingBackend.error !== ""
            text: UsbForwardingBackend.error
            color: UuTheme.statusDanger
            font.family: UuTheme.fontFamilySans
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 68
            visible: UsbForwardingBackend.error === ""
                     && UsbForwardingBackend.devices.length === 0
                     && !UsbForwardingBackend.busy
            radius: UuTheme.radiusDropdown
            color: UuTheme.bgDialogFooter
            border.width: 1
            border.color: UuTheme.borderCard

            Text {
                anchors.centerIn: parent
                text: qsTr("No USB devices found.")
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
            }
        }

        // 设备列表
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(300, deviceColumn.implicitHeight + 2)
            visible: UsbForwardingBackend.devices.length > 0
            radius: UuTheme.radiusDropdown
            color: UuTheme.bgCard
            border.width: 1
            border.color: UuTheme.borderCard
            clip: true

            ScrollView {
                id: deviceScroll
                anchors.fill: parent
                anchors.margins: 1
                clip: true

                Column {
                    id: deviceColumn
                    width: deviceScroll.availableWidth

                    Repeater {
                        model: UsbForwardingBackend.devices

                        Rectangle {
                            id: row
                            required property int index
                            required property var modelData

                            width: deviceColumn.width
                            height: Math.max(54, rowLayout.implicitHeight + 20)
                            color: "transparent"

                            Rectangle {
                                anchors {
                                    left: parent.left
                                    right: parent.right
                                    bottom: parent.bottom
                                    leftMargin: 12
                                    rightMargin: 12
                                }
                                height: 1
                                color: UuTheme.borderDivider
                                visible: row.index < UsbForwardingBackend.devices.length - 1
                            }

                            RowLayout {
                                id: rowLayout
                                anchors.fill: parent
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 10
                                anchors.bottomMargin: 10
                                spacing: UuTheme.spaceMd

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Text {
                                        Layout.fillWidth: true
                                        text: row.modelData.description !== ""
                                              ? row.modelData.description
                                              : qsTr("USB device")
                                        color: UuTheme.textPrimary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 13
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: row.modelData.vidPid !== ""
                                        text: row.modelData.vidPid.toUpperCase()
                                        color: UuTheme.textMuted
                                        font.family: UuTheme.fontFamilyMono
                                        font.pixelSize: UuTheme.fontSizeCaption
                                    }
                                }

                                Text {
                                    Layout.alignment: Qt.AlignVCenter
                                    text: dialog.deviceStatusText(row.modelData)
                                    color: dialog.deviceStatusColor(row.modelData)
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: UuTheme.fontSizeCaption
                                    font.weight: Font.DemiBold
                                }

                                Button {
                                    id: actionBtn

                                    readonly property Item __focusFrameTarget: null
                                    readonly property bool isPrimaryAction: !row.modelData.isBound

                                    Layout.alignment: Qt.AlignVCenter
                                    implicitWidth: Math.max(82, actionLabel.implicitWidth + 24)
                                    implicitHeight: 30
                                    leftInset: 0
                                    topInset: 0
                                    rightInset: 0
                                    bottomInset: 0
                                    padding: 0
                                    spacing: 0
                                    hoverEnabled: true
                                    text: row.modelData.isBound
                                          ? qsTr("Stop sharing")
                                          : qsTr("Share")
                                    visible: row.modelData.isBound
                                             || (row.modelData.isConnected && row.modelData.isSupported)
                                    enabled: !UsbForwardingBackend.busy
                                             && UsbForwardingBackend.error === ""

                                    HoverHandler {
                                        cursorShape: actionBtn.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    }

                                    contentItem: Text {
                                        id: actionLabel
                                        text: actionBtn.text
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeCaption
                                        font.weight: actionBtn.isPrimaryAction ? Font.Medium : Font.Normal
                                        color: actionBtn.isPrimaryAction
                                               ? UuTheme.textOnAccent
                                               : (actionBtn.enabled ? UuTheme.textPrimary : UuTheme.textDisabled)
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }

                                    background: Rectangle {
                                        radius: UuTheme.radiusSm
                                        color: actionBtn.isPrimaryAction
                                               ? UuTheme.dialogPrimaryButtonBg(actionBtn.enabled, actionBtn.down, actionBtn.hovered)
                                               : UuTheme.secondaryButtonBg(actionBtn.enabled, actionBtn.down, actionBtn.hovered)
                                        border.width: actionBtn.visualFocus ? 2 : (actionBtn.isPrimaryAction ? 0 : 1)
                                        border.color: actionBtn.visualFocus
                                                      ? (actionBtn.isPrimaryAction ? UuTheme.accentPressed : UuTheme.focusRingColor)
                                                      : UuTheme.borderControl
                                    }

                                    onClicked: {
                                        dialog.statusText = ""
                                        if (row.modelData.isBound) {
                                            dialog.pendingShare = false
                                            UsbForwardingBackend.unbind(
                                                row.modelData.busId,
                                                row.modelData.persistedGuid)
                                        } else {
                                            dialog.pendingShare = true
                                            UsbForwardingBackend.bind(row.modelData.busId)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
