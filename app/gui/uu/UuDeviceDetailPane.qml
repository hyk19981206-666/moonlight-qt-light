pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import "../theme"

// 右侧设备详情面板（支持在线未连接、被控中/已连接、离线 WOL、长主机名省略与空列表态；动态前 4 工具项 + 更多工具入口）
Rectangle {
    id: root

    property bool hasDevice: true
    property string deviceId: ""
    property string deviceName: "我的电脑"
    property bool online: true
    property bool paired: true
    property bool busy: false
    // "disconnected" | "connecting" | "connected"
    property string connectionState: "disconnected"
    property bool supportsWakeOnLan: true
    property string activeAddress: "192.168.1.100"
    property string displayTargetLabel: "1080p · 60fps"
    property url coverSource: ""
    property int coverImageGeneration: 0
    signal coverPresentationError(url imageUrl, int imageGeneration)
    property bool isNetworkBackground: false
    // 外部注入的工具栏项：[{ id, label, icon, enabled }]；为空时回退默认 4 项以兼容旧预览与单测
    property var toolbarTools: []

    readonly property var effectiveToolbarTools: {
        if (root.toolbarTools && root.toolbarTools.length > 0) {
            const count = Math.min(4, root.toolbarTools.length)
            const out = []
            for (let i = 0; i < count; ++i) {
                out.push(root.toolbarTools[i])
            }
            return out
        }
        return [
            { id: "diagnostics", label: "连接诊断", icon: "diagnostics", enabled: root.online },
            { id: "select_address", label: "地址选择", icon: "network-signal", enabled: true },
            { id: "display_target", label: "显示目标", icon: "display", enabled: true },
            (!root.online && root.supportsWakeOnLan)
                ? { id: "wake_on_lan", label: "远程唤醒", icon: "wake-power", enabled: true, accent: true }
                : { id: "file_transfer", label: "文件传输", icon: "file-transfer", enabled: root.online && root.paired }
        ]
    }

    signal connectClicked()
    signal pairClicked()
    signal showStreamWindowClicked()
    signal disconnectClicked()
    signal wakeClicked()
    signal diagnosticsClicked()
    signal selectAddressClicked()
    signal displayConfigClicked()
    signal toolActionClicked(string toolId)
    signal moreToolsClicked()
    signal changeBackgroundClicked()
    signal refreshBackgroundClicked()
    signal saveBackgroundClicked()
    signal menuButtonClicked(Item anchorItem)
    signal addHostClicked()
    signal refreshClicked()

    function triggerToolAction(toolId) {
        root.toolActionClicked(toolId)
        if (!root.toolbarTools || root.toolbarTools.length === 0) {
            if (toolId === "diagnostics") root.diagnosticsClicked()
            else if (toolId === "select_address") root.selectAddressClicked()
            else if (toolId === "display_target") root.displayConfigClicked()
            else if (toolId === "wake_on_lan") root.wakeClicked()
        }
    }

    color: UuTheme.bgContent

    // 空设备列表态
    Item {
        visible: !root.hasDevice
        anchors.fill: parent
        anchors.margins: UuTheme.contentPaddingX

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width, 460)
            height: emptyCol.implicitHeight + 64
            radius: UuTheme.radiusMd
            color: UuTheme.bgCard
            border.width: 1
            border.color: UuTheme.borderCard

            Column {
                id: emptyCol
                anchors.centerIn: parent
                width: parent.width - 48
                spacing: UuTheme.spaceMd

                UuIcon {
                    anchors.horizontalCenter: parent.horizontalCenter
                    source: UuTheme.iconUrl("device-pc")
                    iconSize: 40
                    color: UuTheme.textMuted
                }

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: "暂无可用远程设备"
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeSectionTitle
                    font.weight: Font.Bold
                }

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: "请确认被控端已开启 Sunshine / GameStream，或手动输入主机地址添加设备。"
                    color: UuTheme.textSecondary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                }

                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    topPadding: UuTheme.spaceSm
                    spacing: UuTheme.spaceMd

                    Rectangle {
                        width: 124
                        height: 36
                        radius: UuTheme.radiusSm
                        color: UuTheme.accentStateColor(true, emptyAddMouse.pressed, emptyAddMouse.containsMouse)

                        Row {
                            anchors.centerIn: parent
                            spacing: 6

                            UuIcon {
                                anchors.verticalCenter: parent.verticalCenter
                                source: UuTheme.iconUrl("add-host")
                                iconSize: UuTheme.iconSizeSm
                                color: UuTheme.textOnAccent
                            }

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "手动添加主机"
                                color: UuTheme.textOnAccent
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: UuTheme.fontSizeCaption
                                font.weight: Font.Medium
                            }
                        }

                        MouseArea {
                            id: emptyAddMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.addHostClicked()
                        }
                    }

                    Rectangle {
                        width: 96
                        height: 36
                        radius: UuTheme.radiusSm
                        color: UuTheme.secondaryButtonBg(true, emptyRefreshMouse.pressed, emptyRefreshMouse.containsMouse)
                        border.width: 1
                        border.color: UuTheme.borderControl

                        Row {
                            anchors.centerIn: parent
                            spacing: 6

                            UuIcon {
                                anchors.verticalCenter: parent.verticalCenter
                                source: UuTheme.iconUrl("refresh")
                                iconSize: UuTheme.iconSizeSm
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
                            id: emptyRefreshMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.refreshClicked()
                        }
                    }
                }
            }
        }
    }

    // 正常设备详情滚动区
    Flickable {
        id: detailFlick
        visible: root.hasDevice
        anchors.fill: parent
        contentWidth: width
        contentHeight: detailCol.implicitHeight + UuTheme.spaceXl * 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ColumnLayout {
            id: detailCol
            x: UuTheme.contentPaddingX
            y: UuTheme.spaceLg
            width: Math.max(200, detailFlick.width - UuTheme.contentPaddingX * 2)
            spacing: UuTheme.spaceLg

            // 1. 头部：状态胶囊 + 设备名（长名称省略） + 三点菜单按钮
            RowLayout {
                Layout.fillWidth: true
                spacing: UuTheme.spaceMd

                UuStatusBadge {
                    Layout.alignment: Qt.AlignVCenter
                    status: !root.online ? "offline"
                          : (root.connectionState === "connecting" ? "connecting"
                          : (root.busy ? "busy" : "online"))
                }

                Text {
                    id: hostNameText
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    text: root.deviceName
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizePageTitle
                    font.weight: Font.Bold
                    elide: Text.ElideRight

                    ToolTip.visible: hostNameText.truncated && nameHover.containsMouse
                    ToolTip.text: root.deviceName

                    MouseArea {
                        id: nameHover
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                    }
                }

                Rectangle {
                    id: moreMenuAnchor
                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 32
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: moreMouse.pressed ? UuTheme.surfacePressed
                         : (moreMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

                    UuIcon {
                        anchors.centerIn: parent
                        source: UuTheme.iconUrl("more-vertical")
                        iconSize: UuTheme.iconSizeLg
                        color: UuTheme.textPrimary
                    }

                    MouseArea {
                        id: moreMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.menuButtonClicked(moreMenuAnchor)
                    }
                }
            }

            // 2. 连接中态横幅（#DEEFFF）
            Rectangle {
                visible: root.connectionState === "connected"
                Layout.fillWidth: true
                Layout.preferredHeight: 48
                radius: UuTheme.radiusMd
                color: UuTheme.bgConnectionBanner

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: UuTheme.spaceLg
                    anchors.rightMargin: UuTheme.spaceMd
                    spacing: UuTheme.spaceSm

                    UuIcon {
                        Layout.preferredWidth: UuTheme.iconSizeMd
                        Layout.preferredHeight: UuTheme.iconSizeMd
                        Layout.alignment: Qt.AlignVCenter
                        source: UuTheme.iconUrl("control-center")
                        iconSize: UuTheme.iconSizeMd
                        color: UuTheme.accentPrimary
                    }

                    Text {
                        Layout.alignment: Qt.AlignVCenter
                        text: "被控中"
                        color: UuTheme.accentPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeBody
                        font.weight: Font.Bold
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        text: "本机正在控制此电脑"
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        Layout.preferredWidth: 84
                        Layout.preferredHeight: 30
                        Layout.alignment: Qt.AlignVCenter
                        radius: UuTheme.radiusSm
                        color: UuTheme.secondaryButtonBg(true, disconnectMouse.pressed, disconnectMouse.containsMouse)
                        border.width: 1
                        border.color: UuTheme.borderControl

                        Text {
                            anchors.centerIn: parent
                            text: "断开连接"
                            color: UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        MouseArea {
                            id: disconnectMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.disconnectClicked()
                        }
                    }
                }
            }

            // 3. 大封面卡（参考 600x240 dp 封面 + 下方真实操作区）
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: coverArea.height + actionBar.height + 1
                radius: UuTheme.radiusMd
                color: UuTheme.bgCard
                border.width: 1
                border.color: UuTheme.borderCard
                clip: true

                Column {
                    anchors.fill: parent
                    spacing: 0

                    // 3.1 封面区（纯合成深海渐变底图 + 可选背景壁纸 + 底部 UU 箭头提示 + 悬停平滑模糊与轻暗遮罩）
                    Item {
                        id: coverArea
                        objectName: "coverArea"
                        width: parent.width
                        height: 240
                        clip: true

                        readonly property bool coverHovered:
                            root.online && root.connectionState !== "connected" && coverBodyMouse.containsMouse
                        property real hoverBlurAmount: coverArea.coverHovered ? 0.42 : 0.0

                        Behavior on hoverBlurAmount {
                            NumberAnimation {
                                duration: 200
                                easing.type: Easing.OutCubic
                            }
                        }

                        // 封面视觉整层：内层承载底图/壁纸/悬停暗层/护字渐变与悬停模糊，外层由 coverMaskEffect 统一做顶部 8 dp 圆角与底缝直线裁切，
                        // 确保悬停模糊开启时圆角边缘也 100% 锐利不溢角，非悬停态零额外离屏开销。
                        Item {
                            id: coverVisualLayer
                            objectName: "coverVisualLayer"
                            anchors.fill: parent

                            Item {
                                id: coverContentLayer
                                anchors.fill: parent

                                // 合成底图（在线：深海渐变 + 几何光晕；离线：浅灰蓝柔光渐变）
                                Rectangle {
                                    anchors.fill: parent
                                    gradient: Gradient {
                                        orientation: Gradient.Horizontal
                                        GradientStop { position: 0.0; color: root.online ? "#1D3650" : "#CEDAE6" }
                                        GradientStop { position: 0.55; color: root.online ? "#2D5A82" : "#DCE6F0" }
                                        GradientStop { position: 1.0; color: root.online ? "#18293B" : "#C7D4E2" }
                                    }
                                }

                                // 合成几何波纹装饰（纯粹矢量渐变球）
                                Rectangle {
                                    width: 280
                                    height: 280
                                    radius: 140
                                    x: parent.width * 0.52
                                    y: -60
                                    color: root.online ? "#3B7EEF" : "#9BB7D4"
                                    opacity: root.online ? 0.28 : 0.25
                                }

                                Rectangle {
                                    width: 200
                                    height: 200
                                    radius: 100
                                    x: parent.width * 0.14
                                    y: 80
                                    color: root.online ? "#16E294" : "#B0C4D8"
                                    opacity: root.online ? 0.16 : 0.22
                                }

                                // 自定义/网络封面壁纸（有效时覆盖底图，留空优雅回退上方深海渐变）
                                Image {
                                    id: coverWallpaperImage
                                    objectName: "coverWallpaperImage"
                                    anchors.fill: parent
                                    visible: root.coverSource.toString() !== ""
                                    source: root.coverSource
                                    fillMode: Image.PreserveAspectCrop
                                    smooth: true
                                    onStatusChanged: {
                                        if (status === Image.Error && root.isNetworkBackground)
                                            root.coverPresentationError(source, root.coverImageGeneration)
                                    }
                                }

                                // 悬停全幅轻暗遮罩（默认态 opacity === 0，受外层顶部 8 dp 圆角遮罩裁切绝不溢角）
                                Rectangle {
                                    id: coverHoverScrim
                                    objectName: "coverHoverScrim"
                                    anchors.fill: parent
                                    color: "#000000"
                                    opacity: coverArea.coverHovered ? 0.24 : 0.0

                                    Behavior on opacity {
                                        NumberAnimation {
                                            duration: 200
                                            easing.type: Easing.OutCubic
                                        }
                                    }
                                }

                                // 底部护字渐变（严格限定底 92 dp，绝不覆盖封面顶部，保住非悬停默认态顶部原图色）
                                Rectangle {
                                    id: coverBottomScrim
                                    objectName: "coverBottomScrim"
                                    visible: root.online && root.connectionState !== "connected"
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 92
                                    gradient: Gradient {
                                        GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.0) }
                                        GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.44) }
                                    }
                                }

                                // 连接中态模糊质感遮罩（多层半透明暗色叠加）
                                Rectangle {
                                    visible: root.connectionState === "connected"
                                    anchors.fill: parent
                                    color: "#121B26"
                                    opacity: 0.56
                                }

                                Rectangle {
                                    visible: root.connectionState === "connected"
                                    anchors.centerIn: parent
                                    width: 260
                                    height: 170
                                    radius: 85
                                    color: "#3B7EEF"
                                    opacity: 0.14
                                }

                                // 离线态柔白蒙层
                                Rectangle {
                                    visible: !root.online
                                    anchors.fill: parent
                                    color: "#F7FBFE"
                                    opacity: 0.35
                                }
                            }

                            ShaderEffectSource {
                                id: coverBlurSource
                                anchors.fill: parent
                                visible: false
                                hideSource: coverArea.hoverBlurAmount > 0.001
                                sourceItem: coverContentLayer
                            }

                            MultiEffect {
                                id: coverEffect
                                objectName: "coverEffect"
                                anchors.fill: parent
                                visible: coverArea.hoverBlurAmount > 0.001
                                source: coverBlurSource
                                blurEnabled: coverArea.hoverBlurAmount > 0.001
                                blurMax: 32
                                blur: coverArea.hoverBlurAmount
                            }
                        }

                        ShaderEffectSource {
                            id: coverVisualSource
                            anchors.fill: parent
                            visible: false
                            hideSource: true
                            sourceItem: coverVisualLayer
                        }

                        Rectangle {
                            id: coverTopRoundedMask
                            anchors.fill: parent
                            topLeftRadius: UuTheme.radiusMd
                            topRightRadius: UuTheme.radiusMd
                            bottomLeftRadius: 0
                            bottomRightRadius: 0
                            color: "#FFFFFF"
                        }

                        ShaderEffectSource {
                            id: coverMaskSource
                            anchors.fill: parent
                            visible: false
                            hideSource: true
                            sourceItem: coverTopRoundedMask
                        }

                        MultiEffect {
                            id: coverMaskEffect
                            objectName: "coverMaskEffect"
                            anchors.fill: coverVisualLayer
                            source: coverVisualSource
                            maskEnabled: true
                            maskSource: coverMaskSource
                        }

                        // 点击封面主体直接进入桌面/前置远控窗口，悬停触发平滑模糊，右键打开封面背景菜单
                        MouseArea {
                            id: coverBodyMouse
                            objectName: "coverBodyMouse"
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            cursorShape: (root.online && root.connectionState !== "connecting")
                                         ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: function(mouse) {
                                if (mouse.button === Qt.RightButton) {
                                    coverContextMenu.openAt(coverArea, mouse.x, mouse.y)
                                    return
                                }
                                if (!root.online || root.connectionState === "connecting") {
                                    return
                                }
                                if (root.connectionState === "connected") {
                                    root.showStreamWindowClicked()
                                } else if (root.paired) {
                                    root.connectClicked()
                                } else {
                                    root.pairClicked()
                                }
                            }
                        }

                        // 封面交互区：三种状态
                        // A. 在线未连接态：底部居中白色 16 px 文案 + 细线水平右箭头（无蓝色胶囊）
                        Row {
                            id: coverEnterPrompt
                            objectName: "coverEnterPrompt"
                            visible: root.online && root.connectionState !== "connected"
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 32
                            spacing: 14

                            Text {
                                id: coverEnterLabel
                                objectName: "coverEnterLabel"
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.connectionState === "connecting"
                                      ? "正在连接..."
                                      : (root.paired ? "进入桌面" : "配对并连接")
                                color: "#FFFFFF"
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 16
                                font.weight: Font.Medium
                            }

                            UuIcon {
                                id: coverEnterArrow
                                objectName: "coverEnterArrow"
                                visible: root.connectionState !== "connecting"
                                anchors.verticalCenter: parent.verticalCenter
                                source: UuTheme.iconUrl("arrow-right")
                                iconSize: 16
                                color: "#FFFFFF"
                            }
                        }

                        // B. 连接中态：显示“已建立远程连接”与“显示远控窗口”蓝色主按钮
                        Column {
                            visible: root.connectionState === "connected"
                            anchors.centerIn: parent
                            spacing: UuTheme.spaceMd

                            UuIcon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                source: UuTheme.iconUrl("display")
                                iconSize: 40
                                color: UuTheme.textOnAccent
                            }

                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: "已建立远程连接"
                                color: UuTheme.textOnAccent
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: UuTheme.fontSizeBody
                            }

                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 144
                                height: 38
                                radius: UuTheme.radiusSm
                                color: UuTheme.accentStateColor(true, showWinMouse.pressed, showWinMouse.containsMouse)

                                Text {
                                    anchors.centerIn: parent
                                    text: "显示远控窗口"
                                    color: UuTheme.textOnAccent
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: UuTheme.fontSizeBody
                                    font.weight: Font.Medium
                                }

                                MouseArea {
                                    id: showWinMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.showStreamWindowClicked()
                                }
                            }
                        }

                        // C. 离线态：主按钮灰显，支持唤醒时提供 WOL 按钮
                        Row {
                            visible: !root.online
                            anchors.centerIn: parent
                            spacing: UuTheme.spaceMd

                            Rectangle {
                                width: 120
                                height: 38
                                radius: UuTheme.radiusPill
                                color: UuTheme.statusOfflineBg
                                border.width: 1
                                border.color: UuTheme.borderControl

                                Text {
                                    anchors.centerIn: parent
                                    text: "设备已离线"
                                    color: UuTheme.statusOfflineText
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: UuTheme.fontSizeBody
                                }
                            }

                            Rectangle {
                                visible: root.supportsWakeOnLan
                                width: 138
                                height: 38
                                radius: UuTheme.radiusPill
                                color: UuTheme.accentStateColor(true, wolCoverMouse.pressed, wolCoverMouse.containsMouse)

                                Row {
                                    anchors.centerIn: parent
                                    spacing: 6

                                    UuIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        source: UuTheme.iconUrl("wake-power")
                                        iconSize: UuTheme.iconSizeSm
                                        color: UuTheme.textOnAccent
                                    }

                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "唤醒设备"
                                        color: UuTheme.textOnAccent
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeBody
                                        font.weight: Font.Medium
                                    }
                                }

                                MouseArea {
                                    id: wolCoverMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.wakeClicked()
                                }
                            }
                        }
                    }

                    // 细分割线
                    Rectangle {
                        width: parent.width
                        height: 1
                        color: UuTheme.borderDivider
                    }

                    // 3.2 封面下方动态工具栏（严守 height: 54；左侧等宽前 4 项 + 右侧固定 52×54 四宫格按钮）
                    RowLayout {
                        id: actionBar
                        objectName: "actionBar"
                        width: parent.width
                        height: 54
                        spacing: 0

                        RowLayout {
                            id: toolbarItemsRow
                            objectName: "toolbarItemsRow"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            spacing: 0

                            Repeater {
                                id: toolbarRepeater
                                model: root.effectiveToolbarTools

                                Item {
                                    id: toolSlot
                                    required property var modelData
                                    required property int index

                                    readonly property bool itemEnabled: modelData.enabled !== false
                                    readonly property bool itemAccent: Boolean(modelData.accent)
                                    readonly property color itemColor: !itemEnabled
                                                                       ? UuTheme.textDisabled
                                                                       : (itemAccent ? UuTheme.accentPrimary : UuTheme.textPrimary)

                                    objectName: "toolbarSlot_" + String(modelData.id)
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true

                                    Rectangle {
                                        anchors.fill: parent
                                        anchors.margins: 4
                                        radius: UuTheme.radiusSm
                                        color: !toolSlot.itemEnabled
                                               ? "transparent"
                                               : (toolMouse.pressed ? UuTheme.surfacePressed
                                               : (toolMouse.containsMouse ? UuTheme.surfaceHover : "transparent"))
                                    }

                                    Row {
                                        anchors.centerIn: parent
                                        spacing: UuTheme.spaceSm

                                        UuIcon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            source: UuTheme.iconUrl(String(toolSlot.modelData.icon || "settings"))
                                            iconSize: UuTheme.iconSizeMd
                                            color: toolSlot.itemColor
                                        }

                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: String(toolSlot.modelData.label || "")
                                            color: toolSlot.itemColor
                                            font.family: UuTheme.fontFamilySans
                                            font.pixelSize: 13
                                        }
                                    }

                                    MouseArea {
                                        id: toolMouse
                                        anchors.fill: parent
                                        enabled: toolSlot.itemEnabled
                                        hoverEnabled: true
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: root.triggerToolAction(String(toolSlot.modelData.id || ""))
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.preferredWidth: 1
                            Layout.preferredHeight: 22
                            Layout.alignment: Qt.AlignVCenter
                            color: UuTheme.borderDivider
                        }

                        // 最右侧固定 52×54 dp 四宫格「更多工具」按钮
                        Item {
                            id: moreToolsButton
                            objectName: "moreToolsButton"
                            Layout.preferredWidth: 52
                            Layout.preferredHeight: 54

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: 4
                                radius: UuTheme.radiusSm
                                color: moreToolsMouse.pressed ? UuTheme.surfacePressed
                                     : (moreToolsMouse.containsMouse ? UuTheme.surfaceHover : "transparent")
                            }

                            UuIcon {
                                anchors.centerIn: parent
                                source: UuTheme.iconUrl("more-grid")
                                iconSize: UuTheme.iconSizeMd
                                color: UuTheme.textPrimary
                            }

                            MouseArea {
                                id: moreToolsMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.moreToolsClicked()
                            }
                        }
                    }
                }
            }

            // 4. 设备摘要卡片（纯真实连接信息，不含 UU 快速启动空框或无后端入口）
            Text {
                text: "连接概览"
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeBody
                font.weight: Font.Medium
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: summaryGrid.implicitHeight + UuTheme.spaceLg * 2
                radius: UuTheme.radiusMd
                color: UuTheme.bgCard
                border.width: 1
                border.color: UuTheme.borderCard

                GridLayout {
                    id: summaryGrid
                    anchors.fill: parent
                    anchors.margins: UuTheme.spaceLg
                    columns: 2
                    columnSpacing: UuTheme.spaceXl
                    rowSpacing: UuTheme.spaceMd

                    Column {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 200
                        spacing: 2

                        Text {
                            text: "当前连接地址"
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        Text {
                            width: parent.width
                            text: root.activeAddress !== "" ? root.activeAddress : "自动选择"
                            color: root.online ? UuTheme.textPrimary : UuTheme.textSecondary
                            font.family: UuTheme.fontFamilyMono
                            font.pixelSize: UuTheme.fontSizeBody
                            elide: Text.ElideRight
                        }
                    }

                    Column {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 200
                        spacing: 2

                        Text {
                            text: "显示目标"
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        Text {
                            width: parent.width
                            text: root.displayTargetLabel
                            color: root.online ? UuTheme.textPrimary : UuTheme.textSecondary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                            elide: Text.ElideRight
                        }
                    }

                    Column {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 200
                        spacing: 2

                        Text {
                            text: "配对状态"
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        Text {
                            text: root.paired ? "已配对" : "未配对"
                            color: root.paired ? UuTheme.textPrimary : UuTheme.statusWarning
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                        }
                    }

                    Column {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 200
                        spacing: 2

                        Text {
                            text: "远程唤醒 (WOL)"
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        Text {
                            text: root.supportsWakeOnLan ? "已就绪" : "不可用"
                            color: root.supportsWakeOnLan ? UuTheme.textPrimary : UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                        }
                    }
                }
            }
        }
    }

    // 封面右键浅色上下文菜单（更换封面背景 / 刷新封面壁纸 / 保存当前壁纸）
    Popup {
        id: coverContextMenu
        objectName: "coverContextMenu"
        parent: root
        width: 184
        padding: 6
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        function openAt(sourceItem, localX, localY) {
            if (sourceItem && root) {
                var pos = root.mapFromItem(sourceItem, localX, localY)
                var maxX = Math.max(8, root.width - coverContextMenu.width - 8)
                var maxY = Math.max(8, root.height - coverContextMenu.implicitHeight - 8)
                coverContextMenu.x = Math.max(8, Math.min(pos.x, maxX))
                coverContextMenu.y = Math.max(8, Math.min(pos.y, maxY))
            }
            coverContextMenu.open()
        }

        background: Rectangle {
            color: UuTheme.bgCard
            radius: UuTheme.radiusMd
            border.width: 1
            border.color: UuTheme.borderCard
        }

        contentItem: Column {
            id: coverMenuCol
            spacing: 2
            width: coverContextMenu.availableWidth

            readonly property var entries: [
                {
                    key: "changeBg",
                    label: "更换封面背景…",
                    icon: "wallpaper",
                    visible: true,
                    enabled: true
                },
                {
                    key: "refreshBg",
                    label: "刷新封面壁纸",
                    icon: "refresh",
                    visible: root.isNetworkBackground,
                    enabled: root.isNetworkBackground
                },
                {
                    key: "saveBg",
                    label: "保存当前壁纸",
                    icon: "folder",
                    visible: true,
                    enabled: root.coverSource.toString() !== ""
                }
            ]

            Repeater {
                model: coverMenuCol.entries

                Rectangle {
                    id: coverMenuRow
                    required property var modelData
                    objectName: "coverMenu_" + String(modelData.key)

                    readonly property bool rowVisible: Boolean(modelData.visible)
                    readonly property bool rowEnabled: Boolean(modelData.enabled)

                    visible: rowVisible
                    width: coverMenuCol.width
                    height: visible ? 36 : 0
                    radius: UuTheme.radiusSm
                    color: !rowEnabled
                           ? "transparent"
                           : (coverRowMouse.pressed ? UuTheme.surfacePressed
                           : (coverRowMouse.containsMouse ? UuTheme.surfaceHover : "transparent"))

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: UuTheme.spaceSm

                        UuIcon {
                            Layout.preferredWidth: UuTheme.iconSizeSm
                            Layout.preferredHeight: UuTheme.iconSizeSm
                            Layout.alignment: Qt.AlignVCenter
                            source: UuTheme.iconUrl(String(coverMenuRow.modelData.icon))
                            iconSize: UuTheme.iconSizeSm
                            color: coverMenuRow.rowEnabled ? UuTheme.textPrimary : UuTheme.textDisabled
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignVCenter
                            text: String(coverMenuRow.modelData.label)
                            color: coverMenuRow.rowEnabled ? UuTheme.textPrimary : UuTheme.textDisabled
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                            elide: Text.ElideRight
                        }
                    }

                    MouseArea {
                        id: coverRowMouse
                        anchors.fill: parent
                        enabled: coverMenuRow.rowEnabled
                        hoverEnabled: true
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: {
                            var key = String(coverMenuRow.modelData.key)
                            coverContextMenu.close()
                            if (key === "changeBg") root.changeBackgroundClicked()
                            else if (key === "refreshBg") root.refreshBackgroundClicked()
                            else if (key === "saveBg") root.saveBackgroundClicked()
                        }
                    }
                }
            }
        }
    }
}
