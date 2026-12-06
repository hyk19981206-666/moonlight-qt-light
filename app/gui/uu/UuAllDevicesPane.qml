pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import "../theme"

// 全部设备列表页（对照 21：顶部简洁引导卡（手动添加主机/刷新）、可折叠“电脑”白色分组列表行）
Rectangle {
    id: root

    // 设备对象数组：[{ id, name, online, connected, address, isLocal, badgeText }]
    property var devices: []
    property bool showGuideCard: true
    property bool computersExpanded: true
    property string pageTitle: "全部设备"
    property string groupTitle: "电脑"

    signal addHostClicked()
    signal refreshClicked()
    signal guideDismissed()
    signal deviceClicked(int index, var device)
    signal deviceInfoClicked(int index, var device)

    readonly property int deviceCount: {
        if (!devices) return 0
        if (typeof devices.count === "number") return devices.count
        if (typeof devices.length === "number") return devices.length
        return 0
    }

    color: UuTheme.bgContent

    Flickable {
        id: allFlick
        anchors.fill: parent
        contentWidth: width
        contentHeight: mainCol.implicitHeight + UuTheme.spaceXl * 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ColumnLayout {
            id: mainCol
            x: UuTheme.contentPaddingX
            y: UuTheme.spaceLg
            width: Math.max(200, allFlick.width - UuTheme.contentPaddingX * 2)
            spacing: UuTheme.spaceLg

            // 页面标题
            Text {
                text: root.pageTitle
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizePageTitle
                font.weight: Font.Bold
            }

            // 顶部简洁引导卡（手动添加主机 / 刷新）
            Rectangle {
                visible: root.showGuideCard
                Layout.fillWidth: true
                implicitHeight: guideLayout.implicitHeight + UuTheme.spaceLg * 2
                radius: UuTheme.radiusMd
                color: UuTheme.bgCard
                border.width: 1
                border.color: UuTheme.borderCard

                RowLayout {
                    id: guideLayout
                    anchors.fill: parent
                    anchors.margins: UuTheme.spaceLg
                    spacing: UuTheme.spaceMd

                    UuIcon {
                        Layout.preferredWidth: UuTheme.iconSizeMd
                        Layout.preferredHeight: UuTheme.iconSizeMd
                        Layout.alignment: Qt.AlignTop
                        source: UuTheme.iconUrl("info")
                        iconSize: UuTheme.iconSizeMd
                        color: UuTheme.accentPrimary
                    }

                    Column {
                        Layout.fillWidth: true
                        spacing: UuTheme.spaceSm

                        Text {
                            width: parent.width
                            text: "添加或刷新你的远程主机"
                            color: UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                            font.weight: Font.Bold
                        }

                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "在同一局域网开启 Sunshine / GameStream 后会自动发现，也可通过 IP 或域名手动添加主机。"
                            color: UuTheme.textSecondary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        Row {
                            topPadding: 4
                            spacing: UuTheme.spaceSm

                            Rectangle {
                                width: 118
                                height: 30
                                radius: UuTheme.radiusSm
                                color: UuTheme.secondaryButtonBg(true, addBtnMouse.pressed, addBtnMouse.containsMouse)
                                border.width: 1
                                border.color: UuTheme.borderControl

                                Row {
                                    anchors.centerIn: parent
                                    spacing: 6

                                    UuIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        source: UuTheme.iconUrl("add-host")
                                        iconSize: 14
                                        color: UuTheme.textPrimary
                                    }

                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "手动添加主机"
                                        color: UuTheme.textPrimary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeCaption
                                    }
                                }

                                MouseArea {
                                    id: addBtnMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.addHostClicked()
                                }
                            }

                            Rectangle {
                                width: 76
                                height: 30
                                radius: UuTheme.radiusSm
                                color: UuTheme.secondaryButtonBg(true, refBtnMouse.pressed, refBtnMouse.containsMouse)
                                border.width: 1
                                border.color: UuTheme.borderControl

                                Row {
                                    anchors.centerIn: parent
                                    spacing: 5

                                    UuIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        source: UuTheme.iconUrl("refresh")
                                        iconSize: 14
                                        color: UuTheme.textPrimary
                                    }

                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "刷新"
                                        color: UuTheme.textPrimary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeCaption
                                    }
                                }

                                MouseArea {
                                    id: refBtnMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.refreshClicked()
                                }
                            }
                        }
                    }

                    // 关闭引导卡按钮
                    Rectangle {
                        Layout.preferredWidth: 26
                        Layout.preferredHeight: 26
                        Layout.alignment: Qt.AlignTop
                        radius: UuTheme.radiusSm
                        color: dismissMouse.containsMouse ? UuTheme.surfaceHover : "transparent"

                        UuIcon {
                            anchors.centerIn: parent
                            source: UuTheme.iconUrl("window-close")
                            iconSize: 14
                            color: UuTheme.textMuted
                        }

                        MouseArea {
                            id: dismissMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.showGuideCard = false
                                root.guideDismissed()
                            }
                        }
                    }
                }
            }

            // 可折叠“电脑”分组头
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 28

                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: UuTheme.spaceSm

                    UuIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: root.computersExpanded
                                ? UuTheme.iconUrl("chevron-down")
                                : UuTheme.iconUrl("chevron-right")
                        iconSize: 14
                        color: UuTheme.textSecondary
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.groupTitle + " " + root.deviceCount
                        color: UuTheme.textSecondary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeBody
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.computersExpanded = !root.computersExpanded
                }
            }

            // 白色分组列表行
            Column {
                visible: root.computersExpanded
                Layout.fillWidth: true
                spacing: UuTheme.spaceSm

                Repeater {
                    model: root.devices

                    Rectangle {
                        id: deviceRow
                        required property int index
                        required property var modelData

                        readonly property bool isOnline: modelData && modelData.online !== undefined ? Boolean(modelData.online) : false
                        readonly property bool isConnected: modelData && modelData.connected !== undefined ? Boolean(modelData.connected) : false

                        width: mainCol.width
                        height: 62
                        radius: UuTheme.radiusSm
                        color: rowMouse.pressed ? UuTheme.surfacePressed
                             : (rowMouse.containsMouse ? UuTheme.surfaceHover : UuTheme.bgCard)
                        border.width: 1
                        border.color: UuTheme.borderCard

                        Behavior on color {
                            ColorAnimation { duration: UuTheme.durationFastMs }
                        }

                        MouseArea {
                            id: rowMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.deviceClicked(deviceRow.index, deviceRow.modelData)
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: UuTheme.spaceLg
                            anchors.rightMargin: UuTheme.spaceMd
                            spacing: UuTheme.spaceMd

                            // 左侧蓝色/灰色方块设备图标
                            Rectangle {
                                Layout.preferredWidth: 34
                                Layout.preferredHeight: 34
                                Layout.alignment: Qt.AlignVCenter
                                radius: 6
                                color: deviceRow.isOnline ? UuTheme.accentPrimary : UuTheme.textDisabled

                                UuIcon {
                                    anchors.centerIn: parent
                                    source: UuTheme.iconUrl("device-pc")
                                    iconSize: UuTheme.iconSizeMd
                                    color: UuTheme.textOnAccent
                                }
                            }

                            // 设备名与地址摘要
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                                spacing: UuTheme.spaceSm

                                Text {
                                    Layout.maximumWidth: 260
                                    text: deviceRow.modelData && deviceRow.modelData.name
                                          ? String(deviceRow.modelData.name) : "未命名主机"
                                    color: deviceRow.isOnline ? UuTheme.textPrimary : UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: UuTheme.fontSizeBody
                                    font.weight: Font.Medium
                                    elide: Text.ElideRight
                                }

                                // 可选地址副标签
                                Text {
                                    visible: deviceRow.modelData && deviceRow.modelData.address ? true : false
                                    Layout.fillWidth: true
                                    text: deviceRow.modelData && deviceRow.modelData.address
                                          ? String(deviceRow.modelData.address) : ""
                                    color: UuTheme.textMuted
                                    font.family: UuTheme.fontFamilyMono
                                    font.pixelSize: UuTheme.fontSizeCaption
                                    elide: Text.ElideRight
                                }

                                Item {
                                    visible: !(deviceRow.modelData && deviceRow.modelData.address)
                                    Layout.fillWidth: true
                                }
                            }

                            // 状态胶囊
                            UuStatusBadge {
                                Layout.alignment: Qt.AlignVCenter
                                status: !deviceRow.isOnline ? "offline"
                                      : (deviceRow.isConnected ? "connected" : "online")
                            }

                            // 信息按钮
                            Rectangle {
                                Layout.preferredWidth: 28
                                Layout.preferredHeight: 28
                                Layout.alignment: Qt.AlignVCenter
                                radius: UuTheme.radiusSm
                                color: infoMouse.containsMouse ? UuTheme.surfacePressed : "transparent"

                                UuIcon {
                                    anchors.centerIn: parent
                                    source: UuTheme.iconUrl("info")
                                    iconSize: UuTheme.iconSizeSm
                                    color: UuTheme.textSecondary
                                }

                                MouseArea {
                                    id: infoMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.deviceInfoClicked(deviceRow.index, deviceRow.modelData)
                                }
                            }

                            // 右箭头
                            UuIcon {
                                Layout.preferredWidth: UuTheme.iconSizeSm
                                Layout.preferredHeight: UuTheme.iconSizeSm
                                Layout.alignment: Qt.AlignVCenter
                                source: UuTheme.iconUrl("chevron-right")
                                iconSize: UuTheme.iconSizeSm
                                color: UuTheme.textMuted
                            }
                        }
                    }
                }

                // 空设备列表提示
                Rectangle {
                    visible: root.deviceCount === 0
                    width: mainCol.width
                    height: 84
                    radius: UuTheme.radiusMd
                    color: UuTheme.bgCard
                    border.width: 1
                    border.color: UuTheme.borderDashed

                    Text {
                        anchors.centerIn: parent
                        text: "当前没有已配对或发现的电脑，点击上方“手动添加主机”或“刷新”。"
                        color: UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                    }
                }
            }
        }
    }
}
