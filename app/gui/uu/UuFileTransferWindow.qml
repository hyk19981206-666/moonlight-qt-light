pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// 现代浅色风格双栏文件传输独立窗口（960 × 620 dp，无会员/VIP 广告条）
// 双向传输：保留原 48020 只读浏览与流式下载；被控端部署上传伴侣且授权目录后启用本机 → 远端流式上传与新建文件夹
Window {
    id: root

    property var controller: null

    readonly property color kBgWindow: "#F7FBFE"
    readonly property color kBgCard: UuTheme.bgCard
    readonly property color kBgHeaderTint: "#FAFCFE"
    readonly property color kAccentBlue: "#3A7BFB"
    readonly property color kAccentBlueHover: "#2F6FE0"
    readonly property color kAccentBluePressed: "#245EC7"
    readonly property color kDisabledActionBg: "#C8CFD6"
    readonly property color kLocalBadgeBg: "#E5E9EE"
    readonly property color kLocalBadgeFg: "#5A6068"
    readonly property color kRemoteBadgeBg: "#D7F3E6"
    readonly property color kRemoteBadgeFg: "#17955E"
    readonly property color kUploadDirBg: "#E8F1FF"
    readonly property color kUploadDirFg: "#2B6BE6"
    readonly property color kDownloadDirBg: "#E6F7EE"
    readonly property color kDownloadDirFg: "#15803D"
    readonly property color kSuccessGreen: "#16A34A"
    readonly property color kWarnAmber: "#C27D0E"
    readonly property color kNoticeInfoBg: "#EEF5FE"
    readonly property color kNoticeInfoBorder: "#D6E6FD"
    readonly property color kNoticeSuccessBg: "#EDFBF3"
    readonly property color kNoticeSuccessBorder: "#C8EEDB"
    readonly property color kNoticeWarnBg: "#FFF8EB"
    readonly property color kNoticeWarnBorder: "#F3DCB0"
    readonly property color kNoticeErrorBg: "#FEF2F2"
    readonly property color kNoticeErrorBorder: "#F8CACA"
    readonly property color kRowSelectedBg: "#EDF4FF"
    readonly property color kRowHoverBg: "#F4F7FB"

    readonly property string localHostTitle: controller ? String(controller.localHostName || "本机") : "本机"
    readonly property string remoteHostTitle: controller ? String(controller.hostName || "远端主机") : "远端主机"
    readonly property string remoteStatusVal: controller ? String(controller.remoteStatus || "idle") : "idle"
    readonly property bool remoteReadyVal: controller ? Boolean(controller.remoteReady) : false
    readonly property bool remoteBusyVal: controller ? Boolean(controller.remoteBusy) : false
    readonly property string remoteStatusTitleVal: controller ? String(controller.remoteStatusTitle || "") : ""
    readonly property string remoteGuideVal: controller ? String(controller.remoteGuideMessage || "") : ""
    readonly property int selectedLocalCountVal: controller ? Number(controller.selectedLocalCount || 0) : 0
    readonly property int selectedRemoteCountVal: controller ? Number(controller.selectedRemoteCount || 0) : 0
    readonly property bool canDownloadNow: remoteReadyVal && selectedRemoteCountVal > 0

    readonly property string companionStatusVal: controller ? String(controller.companionStatus || "idle") : "idle"
    readonly property bool companionBusyVal: controller ? Boolean(controller.companionBusy) : false
    readonly property bool companionReadyVal: controller ? Boolean(controller.companionReady) : false
    readonly property string companionStatusTitleVal: controller ? String(controller.companionStatusTitle || "") : ""
    readonly property string companionStatusMessageVal: controller ? String(controller.companionStatusMessage || "") : ""
    readonly property bool currentRemoteWritableVal: controller ? Boolean(controller.currentRemoteWritable) : false
    readonly property bool canUploadNow: controller ? Boolean(controller.canUpload) : false
    readonly property bool remoteCanCreateFolderVal: controller ? Boolean(controller.remoteCanCreateFolder) : false
    readonly property int companionPortVal: controller ? Number(controller.companionPort || 48021) : 48021
    readonly property int companionWanPortVal: controller ? Number(controller.companionWanPort || 0) : 0
    readonly property bool companionEnabledVal: controller ? Boolean(controller.companionEnabled) : true
    readonly property string companionEndpointVal: controller ? String(controller.companionEndpointDisplay || "") : ""
    readonly property bool remoteListRefreshPendingVal: controller ? Boolean(controller.remoteListRefreshPending) : false

    readonly property string uploadHintText: controller
        ? String(controller.uploadUnsupportedMessage || "")
        : "未检测到被控端上传伴侣服务，当前仅可浏览和下载（只读）。"
    readonly property string mountSnapshotVal: controller ? String(controller.mountSnapshotPath || "") : ""

    readonly property var localEntriesList: controller && controller.localEntries ? controller.localEntries : []
    readonly property var remoteEntriesList: controller && controller.remoteEntries ? controller.remoteEntries : []
    readonly property var localSelectedList: controller && controller.selectedLocalPaths ? controller.selectedLocalPaths : []
    readonly property var remoteSelectedList: controller && controller.selectedRemoteKeys ? controller.selectedRemoteKeys : []
    readonly property var localPathOptionsList: controller && controller.localPathOptions ? controller.localPathOptions : []
    readonly property var remotePathOptionsList: controller && controller.remotePathOptions ? controller.remotePathOptions : []
    readonly property var transfersList: controller && controller.transfers ? controller.transfers : []
    readonly property int completedCountVal: controller ? Number(controller.completedTransferCount || 0) : 0
    readonly property int activeCountVal: controller ? Number(controller.activeTransferCount || 0) : 0
    readonly property bool hasActiveTransfersVal: controller ? Boolean(controller.hasActiveTransfers) : false
    readonly property bool hasFinishedTransfersVal: controller ? Boolean(controller.hasFinishedTransfers) : false

    readonly property bool allLocalSelectableChecked: {
        var selectable = 0
        for (var i = 0; i < localEntriesList.length; ++i) {
            if (!localEntriesList[i].isDrive) {
                selectable++
            }
        }
        return selectable > 0 && localSelectedList.length >= selectable
    }

    readonly property bool allRemoteChecked: remoteEntriesList.length > 0 &&
                                             remoteSelectedList.length >= remoteEntriesList.length

    width: 960
    height: 620
    minimumWidth: 820
    minimumHeight: 540
    title: "文件传输"
    color: kBgWindow

    onClosing: function(closeEvent) {
        if (controller && controller.closeWindow) {
            controller.closeWindow()
        }
        closeEvent.accepted = true
    }

    function openCompanionSettingsDialog() {
        companionPortInput.text = String(root.companionPortVal > 0 ? root.companionPortVal : 48021)
        companionWanPortInput.text = root.companionWanPortVal > 0 ? String(root.companionWanPortVal) : ""
        companionSettingsDialog.open()
    }

    function submitCompanionSettings() {
        if (!root.controller || !root.controller.saveCompanionHostConfig) {
            return false
        }
        var p = parseInt(companionPortInput.text.trim(), 10)
        if (isNaN(p)) {
            p = 0
        }
        var wanStr = companionWanPortInput.text.trim()
        var wp = wanStr.length === 0 ? 0 : parseInt(wanStr, 10)
        if (isNaN(wp)) {
            wp = -1
        }
        if (root.controller.saveCompanionHostConfig(p, wp, true)) {
            companionSettingsDialog.close()
            return true
        }
        return false
    }

    function listContains(arr, value) {
        if (!arr) {
            return false
        }
        for (var i = 0; i < arr.length; ++i) {
            if (arr[i] === value) {
                return true
            }
        }
        return false
    }

    component FileGlyph: Item {
        id: fgRoot
        property string kind: "file" // "drive" | "folder" | "mapping" | "file"
        implicitWidth: 16
        implicitHeight: 16
        width: 16
        height: 16

        UuIcon {
            visible: fgRoot.kind !== "file"
            anchors.centerIn: parent
            source: fgRoot.kind === "drive"
                ? UuTheme.iconUrl("device-pc")
                : UuTheme.iconUrl("folder")
            iconSize: 15
            color: fgRoot.kind === "drive" ? "#5A6B7D"
                 : (fgRoot.kind === "mapping" ? root.kAccentBlue : "#E6A23C")
        }

        // 细线文档图标（替代圆形 info 图标，视觉更贴合文件列表）
        Rectangle {
            visible: fgRoot.kind === "file"
            anchors.centerIn: parent
            width: 12
            height: 14
            radius: 2
            color: "#F8FAFC"
            border.width: 1.2
            border.color: "#7C8B9E"

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 2.5
                anchors.rightMargin: 2.5
                anchors.topMargin: 4
                height: 1
                color: "#9AA7B8"
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 2.5
                anchors.rightMargin: 4
                anchors.topMargin: 7
                height: 1
                color: "#9AA7B8"
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 2.5
                anchors.rightMargin: 3
                anchors.topMargin: 10
                height: 1
                color: "#9AA7B8"
            }
        }
    }

    component FlatCheckbox: Rectangle {
        id: cbRoot
        property bool checked: false
        property bool interactive: true
        signal toggled()

        width: 16
        height: 16
        radius: 3
        color: checked ? root.kAccentBlue : UuTheme.bgCard
        border.width: 1
        border.color: checked ? root.kAccentBlue : (cbMouse.containsMouse && interactive ? root.kAccentBlue : UuTheme.borderControl)
        opacity: interactive ? 1.0 : 0.45

        UuIcon {
            anchors.centerIn: parent
            visible: cbRoot.checked
            source: UuTheme.iconUrl("check")
            iconSize: 11
            color: UuTheme.textOnAccent
        }

        MouseArea {
            id: cbMouse
            anchors.fill: parent
            anchors.margins: -4
            enabled: cbRoot.interactive
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: cbRoot.toggled()
        }
    }

    component ToolbarIconButton: Rectangle {
        id: tbBtn
        property string glyphText: ""
        property url iconSource: ""
        property string tooltipText: ""
        property bool actionEnabled: true
        signal triggered()

        width: 28
        height: 28
        radius: UuTheme.radiusSm
        color: !actionEnabled ? "transparent"
             : (tbMouse.pressed ? UuTheme.surfacePressed
             : (tbMouse.containsMouse ? UuTheme.surfaceHover : "transparent"))

        Text {
            visible: tbBtn.glyphText !== "" && tbBtn.iconSource.toString() === ""
            anchors.centerIn: parent
            text: tbBtn.glyphText
            color: tbBtn.actionEnabled ? UuTheme.textPrimary : UuTheme.textDisabled
            font.family: UuTheme.fontFamilySans
            font.pixelSize: 15
            font.weight: Font.Medium
        }

        UuIcon {
            visible: tbBtn.iconSource.toString() !== ""
            anchors.centerIn: parent
            source: tbBtn.iconSource
            iconSize: 15
            color: tbBtn.actionEnabled ? UuTheme.textPrimary : UuTheme.textDisabled
        }

        MouseArea {
            id: tbMouse
            anchors.fill: parent
            enabled: tbBtn.actionEnabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: tbBtn.triggered()
        }

        ToolTip.visible: tbBtn.tooltipText !== "" && tbMouse.containsMouse
        ToolTip.delay: 350
        ToolTip.text: tbBtn.tooltipText
    }

    component LightPathDropdown: Rectangle {
        id: ddRoot
        property string displayText: ""
        property var options: []
        property bool dropdownEnabled: true
        signal optionSelected(int optionIndex)

        height: 28
        radius: UuTheme.radiusSm
        color: dropdownEnabled
             ? (ddMouse.containsMouse ? "#FAFCFE" : UuTheme.bgCard)
             : "#F5F7FA"
        border.width: 1
        border.color: ddPopup.opened ? root.kAccentBlue : UuTheme.borderControl

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 8
            spacing: 6

            Text {
                Layout.fillWidth: true
                text: ddRoot.displayText
                color: ddRoot.dropdownEnabled ? UuTheme.textPrimary : UuTheme.textMuted
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 12
                elide: Text.ElideMiddle
                verticalAlignment: Text.AlignVCenter
            }

            UuIcon {
                source: UuTheme.iconUrl("chevron-down")
                iconSize: 12
                color: UuTheme.textSecondary
            }
        }

        MouseArea {
            id: ddMouse
            anchors.fill: parent
            enabled: ddRoot.dropdownEnabled && ddRoot.options && ddRoot.options.length > 0
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: {
                if (ddPopup.opened) {
                    ddPopup.close()
                } else {
                    ddPopup.open()
                }
            }
        }

        Popup {
            id: ddPopup
            y: ddRoot.height + 4
            width: Math.max(ddRoot.width, 220)
            padding: 4
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

            background: Rectangle {
                color: UuTheme.bgCard
                radius: 6
                border.width: 1
                border.color: UuTheme.borderCard
            }

            contentItem: ListView {
                implicitHeight: Math.min(contentHeight, 220)
                model: ddRoot.options
                clip: true
                spacing: 2

                delegate: Rectangle {
                    id: optItem
                    required property var modelData
                    required property int index

                    readonly property bool isCurrent: String(modelData.label || "") === ddRoot.displayText

                    width: ListView.view.width
                    height: 30
                    radius: UuTheme.radiusSm
                    color: optMouse.containsMouse ? root.kRowHoverBg
                         : (isCurrent ? UuTheme.surfaceSelected : "transparent")

                    Rectangle {
                        visible: optItem.isCurrent
                        anchors.left: parent.left
                        anchors.leftMargin: 2
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: 14
                        radius: 2
                        color: root.kAccentBlue
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 12
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: String(optItem.modelData.label || "")
                        color: optItem.isCurrent ? root.kAccentBlue : UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 12
                        font.weight: optItem.isCurrent ? Font.Medium : Font.Normal
                        elide: Text.ElideMiddle
                    }

                    MouseArea {
                        id: optMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            ddPopup.close()
                            ddRoot.optionSelected(optItem.index)
                        }
                    }
                }
            }
        }
    }

    // 主内容容器（便于离屏测试直接抓取完整双栏画布）
    Rectangle {
        id: fileTransferRootPane
        objectName: "fileTransferRootPane"
        anchors.fill: parent
        color: root.kBgWindow

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            anchors.topMargin: 12
            anchors.bottomMargin: 12
            spacing: 10

            // ================================================================
            // 1. 顶部主控栏：本机名+徽标 | 发送→ (只读禁用) / ← 下载 | 远端徽标+远端名
            // ================================================================
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                spacing: 12

                // 左侧：本机名 + 本机徽标
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    spacing: 8

                    Text {
                        objectName: "localHostNameLabel"
                        text: root.localHostTitle
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 18
                        font.weight: Font.Bold
                        elide: Text.ElideRight
                        Layout.maximumWidth: 220
                    }

                    Rectangle {
                        width: localTagText.implicitWidth + 14
                        height: 22
                        radius: UuTheme.radiusSm
                        color: root.kLocalBadgeBg

                        Text {
                            id: localTagText
                            anchors.centerIn: parent
                            text: "本机"
                            color: root.kLocalBadgeFg
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: 12
                            font.weight: Font.Medium
                        }
                    }

                    Item { Layout.fillWidth: true }
                }

                // 中间操作按钮组：发送 →（可写且已选本机项时亮主蓝） / ← 下载（主蓝可用）
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter | Qt.AlignVCenter
                    spacing: 16

                    Rectangle {
                        id: sendUploadBtn
                        objectName: "sendUploadButton"
                        width: 102
                        height: 32
                        radius: UuTheme.radiusSm
                        color: !root.canUploadNow ? root.kDisabledActionBg
                             : (sendUploadMouse.pressed ? root.kAccentBluePressed
                             : (sendUploadMouse.containsMouse ? root.kAccentBlueHover : root.kAccentBlue))
                        border.width: root.canUploadNow ? 0 : 1
                        border.color: "#BFC7D0"

                        Row {
                            anchors.centerIn: parent
                            spacing: 5

                            Text {
                                text: root.canUploadNow && root.selectedLocalCountVal > 0
                                      ? ("发送 (" + root.selectedLocalCountVal + ")")
                                      : "发送"
                                color: "#FFFFFF"
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }

                            Text {
                                text: "→"
                                color: "#FFFFFF"
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 13
                                font.weight: Font.Bold
                            }
                        }

                        MouseArea {
                            id: sendUploadMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: root.canUploadNow ? Qt.PointingHandCursor : Qt.ForbiddenCursor
                            onClicked: {
                                if (root.controller && root.controller.requestUploadSelected) {
                                    root.controller.requestUploadSelected()
                                }
                            }
                        }

                        ToolTip.visible: sendUploadMouse.containsMouse
                        ToolTip.delay: 200
                        ToolTip.text: root.canUploadNow
                            ? "将已勾选的本机文件或文件夹发送到当前远端目录"
                            : root.uploadHintText
                    }

                    Rectangle {
                        id: downloadBtn
                        objectName: "downloadButton"
                        width: 102
                        height: 32
                        radius: UuTheme.radiusSm
                        color: !root.canDownloadNow ? root.kDisabledActionBg
                             : (downloadMouse.pressed ? root.kAccentBluePressed
                             : (downloadMouse.containsMouse ? root.kAccentBlueHover : root.kAccentBlue))

                        Row {
                            anchors.centerIn: parent
                            spacing: 5

                            Text {
                                text: "←"
                                color: "#FFFFFF"
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 13
                                font.weight: Font.Bold
                            }

                            Text {
                                text: root.selectedRemoteCountVal > 0
                                      ? ("下载 (" + root.selectedRemoteCountVal + ")")
                                      : "下载"
                                color: "#FFFFFF"
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                        }

                        MouseArea {
                            id: downloadMouse
                            anchors.fill: parent
                            enabled: root.canDownloadNow
                            hoverEnabled: true
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: {
                                if (root.controller && root.controller.downloadSelectedToCurrentLocal) {
                                    root.controller.downloadSelectedToCurrentLocal()
                                }
                            }
                        }

                        ToolTip.visible: downloadMouse.containsMouse
                        ToolTip.delay: 300
                        ToolTip.text: root.canDownloadNow
                            ? "将已勾选的远端项目下载到左侧本机目录"
                            : "请先在右侧勾选要下载的远端文件或文件夹"
                    }
                }

                // 右侧：远端徽标 + 远端主机名
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    spacing: 8

                    Item { Layout.fillWidth: true }

                    Rectangle {
                        width: remoteTagText.implicitWidth + 14
                        height: 22
                        radius: UuTheme.radiusSm
                        color: root.kRemoteBadgeBg

                        Text {
                            id: remoteTagText
                            anchors.centerIn: parent
                            text: "远端"
                            color: root.kRemoteBadgeFg
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: 12
                            font.weight: Font.Medium
                        }
                    }

                    Text {
                        objectName: "remoteHostNameLabel"
                        text: root.remoteHostTitle
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 18
                        font.weight: Font.Bold
                        elide: Text.ElideRight
                        Layout.maximumWidth: 220
                    }
                }
            }

            // ================================================================
            // 2. 中部双栏文件卡片：左本机 + 右远端
            // ================================================================
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 12

                // ------------------------------------------------------------
                // 2.1 左栏：本机文件卡片
                // ------------------------------------------------------------
                Rectangle {
                    id: localPaneCard
                    objectName: "localPaneCard"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    color: root.kBgCard
                    radius: UuTheme.radiusMd
                    border.width: 1
                    border.color: UuTheme.borderCard
                    clip: true

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        // 本机工具栏
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 40
                            color: root.kBgCard

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 10
                                spacing: 4

                                ToolbarIconButton {
                                    glyphText: "←"
                                    tooltipText: "后退"
                                    actionEnabled: root.controller ? Boolean(root.controller.localCanGoBack) : false
                                    onTriggered: {
                                        if (root.controller) root.controller.goLocalBack()
                                    }
                                }

                                ToolbarIconButton {
                                    glyphText: "↑"
                                    tooltipText: "上一级"
                                    actionEnabled: root.controller ? Boolean(root.controller.localCanGoUp) : false
                                    onTriggered: {
                                        if (root.controller) root.controller.goLocalUp()
                                    }
                                }

                                ToolbarIconButton {
                                    iconSource: UuTheme.iconUrl("refresh")
                                    tooltipText: "刷新本机列表"
                                    actionEnabled: root.controller !== null
                                    onTriggered: {
                                        if (root.controller) root.controller.refreshLocal()
                                    }
                                }

                                Rectangle {
                                    width: 1
                                    height: 16
                                    color: UuTheme.borderDivider
                                }

                                ToolbarIconButton {
                                    glyphText: "+"
                                    tooltipText: "在当前本机目录新建文件夹"
                                    actionEnabled: root.controller ? Boolean(root.controller.localCanCreateFolder) : false
                                    onTriggered: {
                                        newFolderInput.text = ""
                                        newFolderDialog.open()
                                    }
                                }

                                ToolbarIconButton {
                                    iconSource: UuTheme.iconUrl("folder")
                                    tooltipText: "在资源管理器中打开"
                                    actionEnabled: root.controller !== null
                                    onTriggered: {
                                        if (root.controller) root.controller.openInLocalExplorer("")
                                    }
                                }

                                LightPathDropdown {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 4
                                    displayText: root.controller ? String(root.controller.localDisplayPath || "此电脑") : "此电脑"
                                    options: root.localPathOptionsList
                                    dropdownEnabled: root.controller !== null
                                    onOptionSelected: function(idx) {
                                        if (root.controller) root.controller.navigateLocalPathOption(idx)
                                    }
                                }
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: UuTheme.borderDivider
                            }
                        }

                        // 本机列头
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 32
                            color: root.kBgHeaderTint

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 8

                                FlatCheckbox {
                                    checked: root.allLocalSelectableChecked
                                    interactive: root.localEntriesList.length > 0
                                    onToggled: {
                                        if (root.controller) {
                                            root.controller.selectAllLocal(!root.allLocalSelectableChecked)
                                        }
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: "名称"
                                    color: UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 12
                                }

                                Text {
                                    Layout.preferredWidth: 110
                                    text: "修改日期"
                                    color: UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 12
                                }

                                Text {
                                    Layout.preferredWidth: 56
                                    text: "类型"
                                    color: UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 12
                                }

                                Text {
                                    Layout.preferredWidth: 64
                                    horizontalAlignment: Text.AlignRight
                                    text: "大小"
                                    color: UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 12
                                }
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: "#EEF1F5"
                            }
                        }

                        // 本机文件列表
                        ListView {
                            id: localListView
                            objectName: "localListView"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            model: root.localEntriesList
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            delegate: Rectangle {
                                id: localRow
                                required property var modelData
                                required property int index

                                readonly property string rowPath: String(modelData.path || "")
                                readonly property bool rowIsDir: Boolean(modelData.isDirectory)
                                readonly property bool rowIsDrive: Boolean(modelData.isDrive)
                                readonly property bool rowSelected: root.listContains(root.localSelectedList, rowPath)

                                width: localListView.width
                                height: 34
                                color: rowSelected ? root.kRowSelectedBg
                                     : (localRowMouse.containsMouse ? root.kRowHoverBg : root.kBgCard)

                                MouseArea {
                                    id: localRowMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onClicked: {
                                        if (!localRow.rowIsDrive && root.controller) {
                                            root.controller.toggleLocalSelection(localRow.rowPath)
                                        }
                                    }
                                    onDoubleClicked: {
                                        if (localRow.rowIsDir && root.controller) {
                                            root.controller.openLocalEntry(localRow.rowPath)
                                        }
                                    }
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 8

                                    FlatCheckbox {
                                        checked: localRow.rowSelected
                                        interactive: !localRow.rowIsDrive
                                        onToggled: {
                                            if (root.controller) {
                                                root.controller.toggleLocalSelection(localRow.rowPath)
                                            }
                                        }
                                    }

                                    FileGlyph {
                                        kind: localRow.rowIsDrive ? "drive"
                                            : (localRow.rowIsDir ? "folder" : "file")
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: String(localRow.modelData.name || "")
                                        color: UuTheme.textPrimary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }

                                    Text {
                                        Layout.preferredWidth: 110
                                        text: String(localRow.modelData.modifiedText || "--")
                                        color: UuTheme.textMuted
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }

                                    Text {
                                        Layout.preferredWidth: 56
                                        text: String(localRow.modelData.typeText || "")
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }

                                    Text {
                                        Layout.preferredWidth: 64
                                        horizontalAlignment: Text.AlignRight
                                        text: String(localRow.modelData.sizeText || "--")
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: "#F3F5F8"
                                }
                            }
                        }
                    }
                }

                // ------------------------------------------------------------
                // 2.2 右栏：远端文件卡片
                // ------------------------------------------------------------
                Rectangle {
                    id: remotePaneCard
                    objectName: "remotePaneCard"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    color: root.kBgCard
                    radius: UuTheme.radiusMd
                    border.width: 1
                    border.color: UuTheme.borderCard
                    clip: true

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        // 远端工具栏
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 40
                            color: root.kBgCard

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 10
                                spacing: 4

                                ToolbarIconButton {
                                    glyphText: "←"
                                    tooltipText: "后退"
                                    actionEnabled: root.remoteReadyVal && root.controller && Boolean(root.controller.remoteCanGoBack)
                                    onTriggered: {
                                        if (root.controller) root.controller.goRemoteBack()
                                    }
                                }

                                ToolbarIconButton {
                                    glyphText: "↑"
                                    tooltipText: "上一级"
                                    actionEnabled: root.remoteReadyVal && root.controller && Boolean(root.controller.remoteCanGoUp)
                                    onTriggered: {
                                        if (root.controller) root.controller.goRemoteUp()
                                    }
                                }

                                ToolbarIconButton {
                                    iconSource: UuTheme.iconUrl("refresh")
                                    tooltipText: "刷新远端目录"
                                    actionEnabled: root.controller !== null && !root.remoteBusyVal
                                    onTriggered: {
                                        if (root.controller) root.controller.refreshRemote()
                                    }
                                }

                                Rectangle {
                                    width: 1
                                    height: 16
                                    color: UuTheme.borderDivider
                                }

                                ToolbarIconButton {
                                    id: createRemoteFolderBtn
                                    objectName: "createRemoteFolderButton"
                                    glyphText: "+"
                                    tooltipText: root.remoteCanCreateFolderVal
                                        ? "在当前远端目录新建文件夹"
                                        : "当前远端目录不可写，暂不可新建文件夹"
                                    actionEnabled: root.remoteCanCreateFolderVal
                                    onTriggered: {
                                        newRemoteFolderInput.text = ""
                                        newRemoteFolderDialog.open()
                                    }
                                }

                                ToolbarIconButton {
                                    id: companionSettingsBtn
                                    objectName: "companionSettingsButton"
                                    iconSource: UuTheme.iconUrl("settings")
                                    tooltipText: "上传伴侣部署指引与端口设置"
                                    actionEnabled: root.controller !== null
                                    onTriggered: root.openCompanionSettingsDialog()
                                }

                                ToolbarIconButton {
                                    visible: root.mountSnapshotVal !== ""
                                    iconSource: UuTheme.iconUrl("folder")
                                    tooltipText: "打开已有串流挂载镜像目录"
                                    actionEnabled: root.mountSnapshotVal !== ""
                                    onTriggered: {
                                        if (root.controller) root.controller.openInLocalExplorer(root.mountSnapshotVal)
                                    }
                                }

                                LightPathDropdown {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 4
                                    displayText: root.controller ? String(root.controller.remoteDisplayPath || "远端共享根目录") : "远端共享根目录"
                                    options: root.remotePathOptionsList
                                    dropdownEnabled: root.remoteReadyVal && !root.remoteBusyVal
                                    onOptionSelected: function(idx) {
                                        if (root.controller) root.controller.navigateRemotePathOption(idx)
                                    }
                                }
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: UuTheme.borderDivider
                            }
                        }

                        // 上传伴侣状态轻提示条（独立于 48020 只读状态，紧凑不挤占列表）
                        Rectangle {
                            id: companionStatusBar
                            objectName: "companionStatusBar"
                            visible: root.remoteReadyVal && root.companionStatusVal !== "idle"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 28
                            color: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                                 ? root.kNoticeErrorBg
                                 : (root.companionStatusVal === "not_detected" || root.companionStatusVal === "unauthorized_mapping" || root.remoteListRefreshPendingVal)
                                 ? root.kNoticeWarnBg
                                 : (root.currentRemoteWritableVal ? root.kNoticeSuccessBg : root.kNoticeInfoBg)

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 8
                                spacing: 6

                                UuIcon {
                                    source: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                                        ? UuTheme.iconUrl("security-shield")
                                        : (root.currentRemoteWritableVal ? UuTheme.iconUrl("check") : UuTheme.iconUrl("info"))
                                    iconSize: 13
                                    color: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                                         ? UuTheme.statusDanger
                                         : (root.companionStatusVal === "not_detected" || root.companionStatusVal === "unauthorized_mapping" || root.remoteListRefreshPendingVal)
                                         ? root.kWarnAmber
                                         : (root.currentRemoteWritableVal ? root.kSuccessGreen : root.kAccentBlue)
                                }

                                Text {
                                    id: companionStatusBarText
                                    objectName: "companionStatusBarText"
                                    Layout.fillWidth: true
                                    text: {
                                        if (root.remoteListRefreshPendingVal) {
                                            return "文件已送达远端，但列表待刷新，请点击上方刷新"
                                        }
                                        if (root.companionStatusVal === "probing") {
                                            return "正在检测被控端上传伴侣（端口 " + root.companionPortVal + "）…"
                                        }
                                        if (root.companionStatusVal === "ready") {
                                            if (root.currentRemoteWritableVal) {
                                                return root.companionEndpointVal !== ""
                                                    ? ("上传伴侣已就绪 · 当前目录可写 (" + root.companionEndpointVal + ")")
                                                    : "上传伴侣已就绪 · 当前目录可写"
                                            }
                                            return root.companionStatusTitleVal !== "" ? root.companionStatusTitleVal : "上传伴侣已就绪 · 请进入可写共享目录"
                                        }
                                        if (root.companionStatusVal === "unauthorized_mapping") {
                                            return "当前目录未开放写入权限（仅可浏览和下载）"
                                        }
                                        if (root.companionStatusVal === "auth_failed") {
                                            return root.companionStatusTitleVal !== "" ? root.companionStatusTitleVal : "上传伴侣认证失败，已拒绝写入"
                                        }
                                        if (root.companionStatusVal === "version_unsupported") {
                                            return "上传伴侣版本不兼容，当前仅可浏览和下载"
                                        }
                                        return "未检测到被控端上传伴侣服务，当前仅可浏览和下载"
                                    }
                                    color: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                                         ? UuTheme.statusDanger
                                         : UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                }

                                Rectangle {
                                    id: companionGuideBtn
                                    objectName: "companionGuideButton"
                                    height: 20
                                    width: companionGuideTxt.implicitWidth + 10
                                    radius: 3
                                    color: companionGuideMouse.containsMouse ? UuTheme.surfaceHover : "transparent"

                                    Text {
                                        id: companionGuideTxt
                                        anchors.centerIn: parent
                                        text: root.companionStatusVal === "ready" ? "端口设置" : "部署指引 / 端口"
                                        color: root.kAccentBlue
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 11
                                    }

                                    MouseArea {
                                        id: companionGuideMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.openCompanionSettingsDialog()
                                    }
                                }

                                Rectangle {
                                    id: retryCompanionBtn
                                    objectName: "retryCompanionButton"
                                    visible: root.companionStatusVal !== "ready"
                                    height: 20
                                    width: retryCompTxt.implicitWidth + 10
                                    radius: 3
                                    color: retryCompMouse.containsMouse && !root.companionBusyVal ? UuTheme.surfaceHover : "transparent"

                                    Text {
                                        id: retryCompTxt
                                        anchors.centerIn: parent
                                        text: root.companionBusyVal ? "检测中…" : "重新检测"
                                        color: root.companionBusyVal ? UuTheme.textMuted : root.kAccentBlue
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 11
                                    }

                                    MouseArea {
                                        id: retryCompMouse
                                        anchors.fill: parent
                                        enabled: !root.companionBusyVal && root.controller !== null
                                        hoverEnabled: true
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: {
                                            if (root.controller && root.controller.retryCompanionProbe) {
                                                root.controller.retryCompanionProbe()
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                                     ? root.kNoticeErrorBorder
                                     : (root.companionStatusVal === "not_detected" || root.companionStatusVal === "unauthorized_mapping" || root.remoteListRefreshPendingVal)
                                     ? root.kNoticeWarnBorder
                                     : (root.currentRemoteWritableVal ? root.kNoticeSuccessBorder : root.kNoticeInfoBorder)
                            }
                        }

                        // 远端就绪态：列头 + 文件列表
                        ColumnLayout {
                            visible: root.remoteReadyVal
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            spacing: 0

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 32
                                color: root.kBgHeaderTint

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 8

                                    FlatCheckbox {
                                        checked: root.allRemoteChecked
                                        interactive: root.remoteEntriesList.length > 0
                                        onToggled: {
                                            if (root.controller) {
                                                root.controller.selectAllRemote(!root.allRemoteChecked)
                                            }
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: "名称"
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                    }

                                    Text {
                                        Layout.preferredWidth: 110
                                        text: "修改日期"
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                    }

                                    Text {
                                        Layout.preferredWidth: 56
                                        text: "类型"
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                    }

                                    Text {
                                        Layout.preferredWidth: 64
                                        horizontalAlignment: Text.AlignRight
                                        text: "大小"
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: "#EEF1F5"
                                }
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                ListView {
                                    id: remoteListView
                                    objectName: "remoteListView"
                                    anchors.fill: parent
                                    model: root.remoteEntriesList
                                    clip: true
                                    boundsBehavior: Flickable.StopAtBounds

                                    ScrollBar.vertical: ScrollBar {
                                        policy: ScrollBar.AsNeeded
                                    }

                                    delegate: Rectangle {
                                        id: remoteRow
                                        required property var modelData
                                        required property int index

                                        readonly property string rowKey: String(modelData.entryKey || "")
                                        readonly property bool rowIsDir: Boolean(modelData.isDirectory)
                                        readonly property bool rowIsMappingRoot: Boolean(modelData.isMappingRoot)
                                        readonly property bool rowSelected: root.listContains(root.remoteSelectedList, rowKey)

                                        width: remoteListView.width
                                        height: 34
                                        color: rowSelected ? root.kRowSelectedBg
                                             : (remoteRowMouse.containsMouse ? root.kRowHoverBg : root.kBgCard)

                                        MouseArea {
                                            id: remoteRowMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            onClicked: {
                                                if (root.controller) {
                                                    root.controller.toggleRemoteSelection(remoteRow.rowKey)
                                                }
                                            }
                                            onDoubleClicked: {
                                                if (remoteRow.rowIsDir && root.controller) {
                                                    root.controller.openRemoteEntry(remoteRow.rowKey)
                                                }
                                            }
                                        }

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 12
                                            anchors.rightMargin: 12
                                            spacing: 8

                                            FlatCheckbox {
                                                checked: remoteRow.rowSelected
                                                onToggled: {
                                                    if (root.controller) {
                                                        root.controller.toggleRemoteSelection(remoteRow.rowKey)
                                                    }
                                                }
                                            }

                                            FileGlyph {
                                                kind: remoteRow.rowIsMappingRoot ? "mapping"
                                                    : (remoteRow.rowIsDir ? "folder" : "file")
                                            }

                                            Text {
                                                Layout.fillWidth: true
                                                text: String(remoteRow.modelData.name || "")
                                                color: UuTheme.textPrimary
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 12
                                                elide: Text.ElideRight
                                            }

                                            Rectangle {
                                                visible: remoteRow.rowIsMappingRoot && Boolean(remoteRow.modelData.isWritable)
                                                width: 32
                                                height: 16
                                                radius: 3
                                                color: root.kDownloadDirBg

                                                Text {
                                                    anchors.centerIn: parent
                                                    text: "可写"
                                                    color: root.kDownloadDirFg
                                                    font.family: UuTheme.fontFamilySans
                                                    font.pixelSize: 10
                                                    font.weight: Font.Medium
                                                }
                                            }

                                            Text {
                                                Layout.preferredWidth: 110
                                                text: String(remoteRow.modelData.modifiedText || "--")
                                                color: UuTheme.textMuted
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }

                                            Text {
                                                Layout.preferredWidth: 56
                                                text: String(remoteRow.modelData.typeText || "")
                                                color: UuTheme.textSecondary
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }

                                            Text {
                                                Layout.preferredWidth: 64
                                                horizontalAlignment: Text.AlignRight
                                                text: String(remoteRow.modelData.sizeText || "--")
                                                color: UuTheme.textSecondary
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Rectangle {
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            height: 1
                                            color: "#F3F5F8"
                                        }
                                    }
                                }

                                // 远端目录为空提示
                                Text {
                                    visible: root.remoteEntriesList.length === 0 && !root.remoteBusyVal
                                    anchors.centerIn: parent
                                    text: "当前远端文件夹为空"
                                    color: UuTheme.textMuted
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 13
                                }
                            }
                        }

                        // 远端非就绪态：诚实浅色空态指引卡片 + 重新检测
                        Item {
                            id: remoteEmptyState
                            objectName: "remoteEmptyState"
                            visible: !root.remoteReadyVal
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            ColumnLayout {
                                anchors.centerIn: parent
                                width: Math.min(parent.width - 48, 340)
                                spacing: 10

                                Rectangle {
                                    Layout.alignment: Qt.AlignHCenter
                                    width: 44
                                    height: 44
                                    radius: 22
                                    color: root.remoteStatusVal === "error" ? "#FDECEC"
                                         : (root.remoteStatusVal === "connecting" ? "#EBF3FF" : "#F0F5F8")

                                    UuIcon {
                                        anchors.centerIn: parent
                                        source: root.remoteStatusVal === "connecting"
                                            ? UuTheme.iconUrl("refresh")
                                            : (root.remoteStatusVal === "offline"
                                               ? UuTheme.iconUrl("network-signal")
                                               : UuTheme.iconUrl("folder"))
                                        iconSize: 20
                                        color: root.remoteStatusVal === "error" ? UuTheme.statusDanger
                                             : (root.remoteStatusVal === "connecting" ? root.kAccentBlue : UuTheme.textSecondary)
                                    }
                                }

                                Text {
                                    objectName: "remoteStatusTitleText"
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    text: root.remoteStatusTitleVal !== "" ? root.remoteStatusTitleVal : "正在准备远端连接"
                                    color: UuTheme.textPrimary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 14
                                    font.weight: Font.Bold
                                    wrapMode: Text.WordWrap
                                }

                                Text {
                                    objectName: "remoteGuideText"
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    text: root.remoteGuideVal !== ""
                                        ? root.remoteGuideVal
                                        : "请在远端主机共享文件夹并确保 Sunshine 文件映射服务已开启。"
                                    color: UuTheme.textSecondary
                                    font.family: UuTheme.fontFamilySans
                                    font.pixelSize: 12
                                    lineHeight: 1.45
                                    wrapMode: Text.WordWrap
                                }

                                Rectangle {
                                    id: retryDetectBtn
                                    objectName: "retryRemoteButton"
                                    Layout.alignment: Qt.AlignHCenter
                                    Layout.topMargin: 4
                                    width: 108
                                    height: 32
                                    radius: UuTheme.radiusSm
                                    color: root.remoteBusyVal ? root.kDisabledActionBg
                                         : (retryMouse.pressed ? root.kAccentBluePressed
                                         : (retryMouse.containsMouse ? root.kAccentBlueHover : root.kAccentBlue))

                                    Text {
                                        anchors.centerIn: parent
                                        text: root.remoteBusyVal ? "正在检测..." : "重新检测"
                                        color: "#FFFFFF"
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                        font.weight: Font.Medium
                                    }

                                    MouseArea {
                                        id: retryMouse
                                        anchors.fill: parent
                                        enabled: !root.remoteBusyVal && root.controller !== null
                                        hoverEnabled: true
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: {
                                            if (root.controller) root.controller.retryRemoteConnection()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ================================================================
            // 3. 底部「传输列表」白色圆角卡片（无任何会员/VIP 广告条）
            // ================================================================
            Rectangle {
                id: transferListCard
                objectName: "transferListCard"
                Layout.fillWidth: true
                Layout.preferredHeight: 190
                color: root.kBgCard
                radius: UuTheme.radiusMd
                border.width: 1
                border.color: UuTheme.borderCard
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    // 传输列表标题栏
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 38
                        color: root.kBgCard

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: 12

                            Text {
                                text: "传输列表"
                                color: UuTheme.textPrimary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 14
                                font.weight: Font.Bold
                            }

                            Text {
                                objectName: "transferSummaryText"
                                text: root.activeCountVal > 0
                                    ? ("已完成 " + root.completedCountVal + " 项 · 进行中 " + root.activeCountVal + " 项")
                                    : ("已传输 " + root.completedCountVal + " 项")
                                color: UuTheme.textMuted
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }

                            Item { Layout.fillWidth: true }

                            // 全部取消
                            Rectangle {
                                id: cancelAllBtn
                                objectName: "cancelAllButton"
                                height: 26
                                width: cancelAllRow.implicitWidth + 14
                                radius: UuTheme.radiusSm
                                color: !root.hasActiveTransfersVal ? "transparent"
                                     : (cancelAllMouse.pressed ? UuTheme.surfacePressed
                                     : (cancelAllMouse.containsMouse ? UuTheme.surfaceHover : "transparent"))

                                Row {
                                    id: cancelAllRow
                                    anchors.centerIn: parent
                                    spacing: 4

                                    Text {
                                        text: "×"
                                        color: root.hasActiveTransfersVal ? UuTheme.textPrimary : UuTheme.textDisabled
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 13
                                    }

                                    Text {
                                        text: "全部取消"
                                        color: root.hasActiveTransfersVal ? UuTheme.textPrimary : UuTheme.textDisabled
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                    }
                                }

                                MouseArea {
                                    id: cancelAllMouse
                                    anchors.fill: parent
                                    enabled: root.hasActiveTransfersVal && root.controller !== null
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        if (root.controller) root.controller.cancelAllTransfers()
                                    }
                                }
                            }

                            // 清除完结任务
                            Rectangle {
                                id: clearFinishedBtn
                                objectName: "clearFinishedButton"
                                height: 26
                                width: clearFinRow.implicitWidth + 14
                                radius: UuTheme.radiusSm
                                color: !root.hasFinishedTransfersVal ? "transparent"
                                     : (clearFinMouse.pressed ? UuTheme.surfacePressed
                                     : (clearFinMouse.containsMouse ? UuTheme.surfaceHover : "transparent"))

                                Row {
                                    id: clearFinRow
                                    anchors.centerIn: parent
                                    spacing: 4

                                    UuIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        source: UuTheme.iconUrl("delete-trash")
                                        iconSize: 13
                                        color: root.hasFinishedTransfersVal ? UuTheme.textPrimary : UuTheme.textDisabled
                                    }

                                    Text {
                                        text: "清除完结任务"
                                        color: root.hasFinishedTransfersVal ? UuTheme.textPrimary : UuTheme.textDisabled
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 12
                                    }
                                }

                                MouseArea {
                                    id: clearFinMouse
                                    anchors.fill: parent
                                    enabled: root.hasFinishedTransfersVal && root.controller !== null
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        if (root.controller) root.controller.clearFinishedTransfers()
                                    }
                                }
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: UuTheme.borderDivider
                        }
                    }

                    // 传输列表列头
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        color: root.kBgHeaderTint

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: 10

                            Text {
                                Layout.preferredWidth: 185
                                Layout.minimumWidth: 185
                                Layout.maximumWidth: 185
                                text: "名称"
                                color: UuTheme.textSecondary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }

                            Text {
                                Layout.preferredWidth: 135
                                Layout.minimumWidth: 135
                                Layout.maximumWidth: 135
                                text: "状态"
                                color: UuTheme.textSecondary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }

                            Text {
                                Layout.preferredWidth: 72
                                Layout.minimumWidth: 72
                                Layout.maximumWidth: 72
                                text: "大小"
                                color: UuTheme.textSecondary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                text: "来源路径"
                                color: UuTheme.textSecondary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                text: "目标路径"
                                color: UuTheme.textSecondary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }

                            Text {
                                Layout.preferredWidth: 88
                                Layout.minimumWidth: 88
                                Layout.maximumWidth: 88
                                horizontalAlignment: Text.AlignRight
                                text: "操作"
                                color: UuTheme.textSecondary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: 12
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: "#EEF1F5"
                        }
                    }

                    // 传输任务行列表
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: transferListView
                            objectName: "transferListView"
                            anchors.fill: parent
                            model: root.transfersList
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            delegate: Rectangle {
                                id: trRow
                                required property var modelData
                                required property int index

                                readonly property string taskId: String(modelData.id || "")
                                readonly property string taskDirection: String(modelData.direction || "download")
                                readonly property bool isUploadTask: taskDirection === "upload"
                                readonly property string taskStatus: String(modelData.status || "")
                                readonly property bool taskRefreshPending: Boolean(modelData.refreshPending)
                                readonly property real taskProgress: Number(modelData.progress || 0)
                                readonly property bool canCancelTask: Boolean(modelData.canCancel)
                                readonly property bool canOpenTaskDir: Boolean(modelData.canOpenDir)

                                width: transferListView.width
                                height: 36
                                color: trRowMouse.containsMouse ? root.kRowHoverBg : root.kBgCard

                                MouseArea {
                                    id: trRowMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    acceptedButtons: Qt.NoButton
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 14
                                    spacing: 10

                                    // 方向徽标 + 名称
                                    RowLayout {
                                        Layout.preferredWidth: 185
                                        Layout.minimumWidth: 185
                                        Layout.maximumWidth: 185
                                        spacing: 5

                                        Rectangle {
                                            width: 44
                                            height: 17
                                            radius: 3
                                            color: trRow.isUploadTask ? root.kUploadDirBg : root.kDownloadDirBg

                                            Text {
                                                anchors.centerIn: parent
                                                text: trRow.isUploadTask ? "上传 →" : "← 下载"
                                                color: trRow.isUploadTask ? root.kUploadDirFg : root.kDownloadDirFg
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 10
                                                font.weight: Font.Medium
                                            }
                                        }

                                        FileGlyph {
                                            kind: Boolean(trRow.modelData.isDirectory) ? "folder" : "file"
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: String(trRow.modelData.actualTargetName || trRow.modelData.name || "")
                                            color: UuTheme.textPrimary
                                            font.family: UuTheme.fontFamilySans
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                        }
                                    }

                                    // 状态与进度
                                    ColumnLayout {
                                        Layout.preferredWidth: 135
                                        Layout.minimumWidth: 135
                                        Layout.maximumWidth: 135
                                        spacing: 3

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 4

                                            UuIcon {
                                                visible: trRow.taskStatus === "completed" && !trRow.taskRefreshPending
                                                source: UuTheme.iconUrl("check")
                                                iconSize: 12
                                                color: root.kSuccessGreen
                                            }

                                            Text {
                                                Layout.fillWidth: true
                                                text: String(trRow.modelData.statusText || "")
                                                color: (trRow.taskStatus === "completed" && trRow.taskRefreshPending) ? root.kWarnAmber
                                                     : (trRow.taskStatus === "completed" ? root.kSuccessGreen
                                                     : (trRow.taskStatus === "pending_verify" ? root.kWarnAmber
                                                     : (trRow.taskStatus === "failed" ? UuTheme.statusDanger
                                                     : ((trRow.taskStatus === "downloading" || trRow.taskStatus === "uploading") ? root.kAccentBlue : UuTheme.textSecondary))))
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Rectangle {
                                            visible: trRow.taskStatus === "downloading" || trRow.taskStatus === "uploading" || trRow.taskStatus === "queued"
                                            Layout.fillWidth: true
                                            height: 4
                                            radius: 2
                                            color: "#E8EEF5"

                                            Rectangle {
                                                width: parent.width * Math.max(0, Math.min(1, trRow.taskProgress))
                                                height: parent.height
                                                radius: 2
                                                color: root.kAccentBlue
                                            }
                                        }
                                    }

                                    // 大小
                                    Text {
                                        Layout.preferredWidth: 72
                                        Layout.minimumWidth: 72
                                        Layout.maximumWidth: 72
                                        text: String(trRow.modelData.sizeText || "--")
                                        color: UuTheme.textSecondary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }

                                    // 来源路径
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.preferredWidth: 1
                                        spacing: 4

                                        Rectangle {
                                            width: 30
                                            height: 17
                                            radius: 3
                                            color: trRow.isUploadTask ? root.kLocalBadgeBg : root.kRemoteBadgeBg

                                            Text {
                                                anchors.centerIn: parent
                                                text: trRow.isUploadTask ? "本机" : "远端"
                                                color: trRow.isUploadTask ? root.kLocalBadgeFg : root.kRemoteBadgeFg
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 10
                                            }
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: String(trRow.modelData.sourcePath || "")
                                            color: UuTheme.textSecondary
                                            font.family: UuTheme.fontFamilySans
                                            font.pixelSize: 11
                                            elide: Text.ElideMiddle
                                        }
                                    }

                                    // 目标路径
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.preferredWidth: 1
                                        spacing: 4

                                        Rectangle {
                                            width: 30
                                            height: 17
                                            radius: 3
                                            color: trRow.isUploadTask ? root.kRemoteBadgeBg : root.kLocalBadgeBg

                                            Text {
                                                anchors.centerIn: parent
                                                text: trRow.isUploadTask ? "远端" : "本机"
                                                color: trRow.isUploadTask ? root.kRemoteBadgeFg : root.kLocalBadgeFg
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 10
                                            }
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: String(trRow.modelData.destinationPath || "")
                                            color: UuTheme.textSecondary
                                            font.family: UuTheme.fontFamilySans
                                            font.pixelSize: 11
                                            elide: Text.ElideMiddle
                                        }
                                    }

                                    // 操作按钮：打开目录 / 取消
                                    RowLayout {
                                        Layout.preferredWidth: 88
                                        Layout.minimumWidth: 88
                                        Layout.maximumWidth: 88
                                        spacing: 6

                                        Item { Layout.fillWidth: true }

                                        Rectangle {
                                            visible: trRow.canOpenTaskDir
                                            width: openDirTxt.implicitWidth + 10
                                            height: 22
                                            radius: 3
                                            color: openDirMouse.containsMouse ? UuTheme.surfaceHover : "transparent"

                                            Text {
                                                id: openDirTxt
                                                anchors.centerIn: parent
                                                text: "打开目录"
                                                color: root.kAccentBlue
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 11
                                            }

                                            MouseArea {
                                                id: openDirMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    if (root.controller) {
                                                        root.controller.openTransferDestination(trRow.taskId)
                                                    }
                                                }
                                            }
                                        }

                                        Rectangle {
                                            visible: trRow.canCancelTask
                                            width: cancelOneTxt.implicitWidth + 10
                                            height: 22
                                            radius: 3
                                            color: cancelOneMouse.containsMouse ? "#FDECEC" : "transparent"

                                            Text {
                                                id: cancelOneTxt
                                                anchors.centerIn: parent
                                                text: "取消"
                                                color: UuTheme.statusDanger
                                                font.family: UuTheme.fontFamilySans
                                                font.pixelSize: 11
                                            }

                                            MouseArea {
                                                id: cancelOneMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    if (root.controller) {
                                                        root.controller.cancelTransfer(trRow.taskId)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: "#F3F5F8"
                                }
                            }
                        }

                        // 空传输列表柔和占位
                        Text {
                            visible: root.transfersList.length === 0
                            anchors.centerIn: parent
                            text: root.currentRemoteWritableVal
                                ? "勾选左侧本机文件点「发送 →」上传，或勾选右侧远端文件点「← 下载」"
                                : "勾选右侧远端文件或文件夹，点击上方「← 下载」即可流式下载到本地"
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: 12
                        }
                    }
                }
            }

            // ================================================================
            // 4. 底部只读诚实边界轻提示条
            // ================================================================
            Rectangle {
                id: readOnlyNoticeBar
                objectName: "readOnlyNoticeBar"
                Layout.fillWidth: true
                Layout.preferredHeight: 30
                radius: 6
                readonly property string noticeKind: root.controller ? String(root.controller.lastNoticeKind || "info") : "info"
                readonly property string noticeMsg: root.controller ? String(root.controller.lastNoticeMessage || "") : ""
                color: noticeKind === "error" ? root.kNoticeErrorBg
                     : (noticeKind === "warning" ? root.kNoticeWarnBg : root.kNoticeInfoBg)
                border.width: 1
                border.color: noticeKind === "error" ? root.kNoticeErrorBorder
                            : (noticeKind === "warning" ? root.kNoticeWarnBorder : root.kNoticeInfoBorder)

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 6

                    UuIcon {
                        source: UuTheme.iconUrl("info")
                        iconSize: 14
                        color: readOnlyNoticeBar.noticeKind === "error" ? UuTheme.statusDanger
                             : (readOnlyNoticeBar.noticeKind === "warning" ? "#C27D0E" : root.kAccentBlue)
                    }

                    Text {
                        objectName: "readOnlyNoticeText"
                        Layout.fillWidth: true
                        text: readOnlyNoticeBar.noticeMsg !== "" ? readOnlyNoticeBar.noticeMsg : root.uploadHintText
                        color: UuTheme.textSecondary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
            }
        }

        // 新建本机文件夹浅色弹窗
        UuDialog {
            id: newFolderDialog
            title: "新建本地文件夹"
            primaryText: "创建"
            secondaryText: "取消"
            dialogWidth: 380
            primaryEnabled: newFolderInput.text.trim().length > 0

            onPrimaryClicked: {
                if (root.controller && root.controller.createLocalFolder(newFolderInput.text)) {
                    newFolderDialog.close()
                }
            }

            Text {
                Layout.fillWidth: true
                text: "将在当前本机目录创建子文件夹："
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 12
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: 1
                border.color: newFolderInput.activeFocus ? root.kAccentBlue : UuTheme.borderControl

                TextInput {
                    id: newFolderInput
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    selectionColor: "#CFE1FF"
                    selectedTextColor: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: 13
                    clip: true

                    onAccepted: {
                        if (newFolderInput.text.trim().length > 0 &&
                            root.controller &&
                            root.controller.createLocalFolder(newFolderInput.text)) {
                            newFolderDialog.close()
                        }
                    }
                }
            }
        }

        // 新建远端文件夹浅色弹窗
        UuDialog {
            id: newRemoteFolderDialog
            objectName: "newRemoteFolderDialog"
            title: "新建远端文件夹"
            primaryText: "创建"
            secondaryText: "取消"
            dialogWidth: 380
            primaryEnabled: newRemoteFolderInput.text.trim().length > 0 && root.remoteCanCreateFolderVal

            onPrimaryClicked: {
                if (root.controller && root.controller.createRemoteFolder(newRemoteFolderInput.text, "rename")) {
                    newRemoteFolderDialog.close()
                }
            }

            Text {
                Layout.fillWidth: true
                text: "将在当前可写远端目录创建子文件夹（若同名将由被控端自动编号，不覆盖已有项）："
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: 1
                border.color: newRemoteFolderInput.activeFocus ? root.kAccentBlue : UuTheme.borderControl

                TextInput {
                    id: newRemoteFolderInput
                    objectName: "newRemoteFolderInput"
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    selectionColor: "#CFE1FF"
                    selectedTextColor: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: 13
                    clip: true

                    onAccepted: {
                        if (newRemoteFolderInput.text.trim().length > 0 &&
                            root.remoteCanCreateFolderVal &&
                            root.controller &&
                            root.controller.createRemoteFolder(newRemoteFolderInput.text, "rename")) {
                            newRemoteFolderDialog.close()
                        }
                    }
                }
            }
        }

        // 上传伴侣部署指引与当前主机端口设置弹窗
        UuDialog {
            id: companionSettingsDialog
            objectName: "companionSettingsDialog"
            title: "上传伴侣指引与端口设置"
            primaryText: "保存并检测"
            secondaryText: "关闭"
            extraActionText: "重新检测"
            dialogWidth: 460
            primaryEnabled: companionPortInput.text.trim().length > 0

            onPrimaryClicked: root.submitCompanionSettings()
            onExtraActionClicked: {
                if (root.controller && root.controller.retryCompanionProbe) {
                    root.controller.retryCompanionProbe()
                }
            }

            // 当前伴侣状态摘要卡
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: statusSummaryCol.implicitHeight + 16
                radius: UuTheme.radiusSm
                color: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                     ? root.kNoticeErrorBg
                     : (root.companionReadyVal ? root.kNoticeSuccessBg : root.kNoticeInfoBg)
                border.width: 1
                border.color: (root.companionStatusVal === "auth_failed" || root.companionStatusVal === "version_unsupported")
                            ? root.kNoticeErrorBorder
                            : (root.companionReadyVal ? root.kNoticeSuccessBorder : root.kNoticeInfoBorder)

                ColumnLayout {
                    id: statusSummaryCol
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 4

                    Text {
                        Layout.fillWidth: true
                        text: root.companionStatusTitleVal !== "" ? root.companionStatusTitleVal : "上传伴侣状态"
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 12
                        font.weight: Font.Bold
                        wrapMode: Text.WordWrap
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.companionStatusMessageVal !== "" ? root.companionStatusMessageVal : root.uploadHintText
                        color: UuTheme.textSecondary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 11
                        lineHeight: 1.4
                        wrapMode: Text.WordWrap
                    }
                }
            }

            // 被控端部署指引
            Text {
                Layout.fillWidth: true
                text: "部署与授权步骤：\n1. 在被控端电脑安装并运行 Moonlight 上传伴侣服务（默认 TCP 48021），无需改动 Sunshine。\n2. 在被控端伴侣配置中显式勾选允许写入的共享目录，并确保防火墙/覆盖网放行该端口。\n3. 客户端自动复用已有配对 mTLS 证书与服务端指纹校验，无需额外密码；若提示证书不匹配请重新配对主机。"
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 11
                lineHeight: 1.5
                wrapMode: Text.WordWrap
            }

            // 端口配置表单
            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    Text {
                        text: "伴侣端口（默认 48021）"
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        radius: UuTheme.radiusSm
                        color: UuTheme.bgCard
                        border.width: 1
                        border.color: companionPortInput.activeFocus ? root.kAccentBlue : UuTheme.borderControl

                        TextInput {
                            id: companionPortInput
                            objectName: "companionPortInput"
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            verticalAlignment: TextInput.AlignVCenter
                            text: String(root.companionPortVal)
                            color: UuTheme.textPrimary
                            selectionColor: "#CFE1FF"
                            selectedTextColor: UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: 13
                            clip: true
                            validator: IntValidator { bottom: 1; top: 65535 }
                            onAccepted: root.submitCompanionSettings()
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    Text {
                        text: "外部/公网端口（可选，留空同左）"
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        radius: UuTheme.radiusSm
                        color: UuTheme.bgCard
                        border.width: 1
                        border.color: companionWanPortInput.activeFocus ? root.kAccentBlue : UuTheme.borderControl

                        TextInput {
                            id: companionWanPortInput
                            objectName: "companionWanPortInput"
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            verticalAlignment: TextInput.AlignVCenter
                            text: root.companionWanPortVal > 0 ? String(root.companionWanPortVal) : ""
                            color: UuTheme.textPrimary
                            selectionColor: "#CFE1FF"
                            selectedTextColor: UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: 13
                            clip: true
                            validator: IntValidator { bottom: 0; top: 65535 }
                            onAccepted: root.submitCompanionSettings()
                        }
                    }
                }
            }
        }
    }
}
