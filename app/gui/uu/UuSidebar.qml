pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import "../theme"

// 左侧导航栏（240 dp 宽，#F0F5F8 底色；含“我的设备”、设备列表、“全部设备”与底部固定“设置”；隐藏 UU 账号/远程协助/无线副屏）
Rectangle {
    id: root

    // 设备列表模型：支持 JS 对象数组或 ListModel，字段：{ id, name, online, connected, badgeText }
    property var devices: []
    property string activeSection: "device" // "device" | "allDevices" | "settings"
    property string selectedDeviceId: ""
    property bool devicesExpanded: true
    property string devicesGroupTitle: "我的设备"
    property string allDevicesLabel: "全部设备"
    property string settingsLabel: "设置"

    signal deviceSelected(int index, var device)
    signal allDevicesClicked()
    signal settingsClicked()
    signal devicesExpandedToggled(bool expanded)

    implicitWidth: UuTheme.sidebarWidth
    width: implicitWidth
    color: UuTheme.bgSidebar

    // 右侧极细分隔线
    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: UuTheme.borderDivider
        opacity: 0.7
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // 顶部设备与全部设备可滚动区域
        Flickable {
            id: navScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: navCol.implicitHeight + UuTheme.spaceMd
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: navCol
                width: navScroll.width
                topPadding: UuTheme.spaceXs
                spacing: 2

                // 分组标题行：“我的设备” + 折叠箭头
                Item {
                    width: parent.width
                    height: 34

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 16
                        spacing: UuTheme.spaceSm

                        UuIcon {
                            Layout.preferredWidth: UuTheme.iconSizeSm
                            Layout.preferredHeight: UuTheme.iconSizeSm
                            source: UuTheme.iconUrl("device-pc")
                            iconSize: UuTheme.iconSizeSm
                            color: UuTheme.textSecondary
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.devicesGroupTitle
                            color: UuTheme.textSecondary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        UuIcon {
                            Layout.preferredWidth: 14
                            Layout.preferredHeight: 14
                            source: root.devicesExpanded
                                    ? UuTheme.iconUrl("chevron-up")
                                    : UuTheme.iconUrl("chevron-down")
                            iconSize: 14
                            color: UuTheme.textMuted
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.devicesExpanded = !root.devicesExpanded
                            root.devicesExpandedToggled(root.devicesExpanded)
                        }
                    }
                }

                // 设备列表项
                Column {
                    visible: root.devicesExpanded
                    width: parent.width
                    spacing: 2

                    Repeater {
                        model: root.devices

                        UuSidebarItem {
                            required property int index
                            required property var modelData

                            readonly property string devId: modelData && modelData.id !== undefined ? String(modelData.id) : String(index)
                            readonly property bool isOnline: modelData && modelData.online !== undefined ? Boolean(modelData.online) : false
                            readonly property bool isConnected: modelData && modelData.connected !== undefined ? Boolean(modelData.connected) : false

                            width: navCol.width
                            label: modelData && modelData.name ? String(modelData.name) : "未命名设备"
                            iconSource: UuTheme.iconUrl("device-pc")
                            online: isOnline
                            showStatusDot: true
                            streaming: isConnected
                            badgeText: modelData && modelData.badgeText ? String(modelData.badgeText) : (isConnected ? "已连接" : "")
                            useCustomIconColor: true
                            customIconColor: isOnline ? UuTheme.accentPrimary : UuTheme.textMuted
                            selected: root.activeSection === "device" && root.selectedDeviceId === devId

                            onClicked: root.deviceSelected(index, modelData)
                        }
                    }

                    // 空设备提示
                    Text {
                        visible: {
                            if (!root.devices) return true
                            if (typeof root.devices.count === "number") return root.devices.count === 0
                            if (typeof root.devices.length === "number") return root.devices.length === 0
                            return true
                        }
                        width: parent.width
                        leftPadding: 42
                        rightPadding: 16
                        topPadding: 6
                        bottomPadding: 6
                        text: "暂无已添加设备"
                        color: UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        elide: Text.ElideRight
                    }
                }

                // “全部设备”入口
                UuSidebarItem {
                    width: navCol.width
                    label: root.allDevicesLabel
                    iconSource: UuTheme.iconUrl("all-devices")
                    useCustomIconColor: true
                    customIconColor: UuTheme.accentPrimary
                    selected: root.activeSection === "allDevices"
                    onClicked: root.allDevicesClicked()
                }
            }
        }

        // 底部固定“设置”区（上带 1px 分割线）
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: UuTheme.borderDivider
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 50

            UuSidebarItem {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width
                label: root.settingsLabel
                iconSource: UuTheme.iconUrl("settings")
                indentForDot: false
                useCustomIconColor: true
                customIconColor: UuTheme.textPrimary
                selected: root.activeSection === "settings"
                onClicked: root.settingsClicked()
            }
        }
    }
}
