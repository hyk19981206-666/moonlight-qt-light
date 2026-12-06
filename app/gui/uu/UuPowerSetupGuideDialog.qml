pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import "../theme"

// 远程重启/关机 Sunshine 配置指引与已有应用绑定弹窗
UuDialog {
    id: root

    // actionType: 0 = 重启 (Restart), 1 = 关机 (Shutdown)
    // setupReason: 1 = NotConfigured, 2 = Ambiguous, 3 = InvalidBinding
    property string hostUuid: ""
    property string hostName: ""
    property int actionType: 0
    property int setupReason: 1
    property string reasonMessage: ""
    property var candidateApps: []
    property string commandText: ""
    property bool busy: false

    property int selectedAppId: 0
    property string selectedAppName: ""
    property bool copiedFeedback: false

    readonly property bool isShutdown: actionType === 1
    readonly property string actionLabel: isShutdown ? "关机" : "重启"
    readonly property string displayHostName: hostName !== "" ? hostName : hostUuid
    readonly property string effectiveCommand: commandText !== ""
                                               ? commandText
                                               : (isShutdown ? "cmd /c shutdown /s /t 0"
                                                             : "cmd /c shutdown /r /t 0")
    readonly property bool hasCandidates: Array.isArray(candidateApps) && candidateApps.length > 0
    readonly property bool hasValidSelection: selectedAppId > 0 || selectedAppName.trim() !== ""

    signal bindAppRequested(string hostUuid, int actionType, int appId, string appName)
    signal retryRequested(string hostUuid, int actionType)

    function openGuide(uuid: string, name: string, action: int, reason: int,
                       message: string, apps: var, command: string) {
        hostUuid = uuid
        hostName = name
        actionType = action
        setupReason = reason
        reasonMessage = message
        candidateApps = Array.isArray(apps) ? apps : []
        commandText = command
        selectedAppId = 0
        selectedAppName = ""
        copiedFeedback = false
        copyFeedbackTimer.stop()
        open()
    }

    function copyCommandToClipboard() {
        clipboardProxy.text = root.effectiveCommand
        clipboardProxy.selectAll()
        clipboardProxy.copy()
        root.copiedFeedback = true
        copyFeedbackTimer.restart()
    }

    dialogWidth: 560
    title: (isShutdown ? "配置远程关机命令" : "配置远程重启命令")
           + (displayHostName !== "" ? (" · " + displayHostName) : "")
    primaryText: "刷新并重试"
    secondaryText: "关闭"
    showPrimaryButton: true
    showSecondaryButton: true
    primaryDanger: false
    primaryEnabled: !busy && hostUuid !== ""

    onPrimaryClicked: {
        const targetUuid = root.hostUuid
        const targetAction = root.actionType
        root.close()
        root.retryRequested(targetUuid, targetAction)
    }

    // 隐藏的纯 QML 剪贴板代理，确保一键复制零额外依赖
    TextEdit {
        id: clipboardProxy
        visible: false
    }

    Timer {
        id: copyFeedbackTimer
        interval: 2000
        repeat: false
        onTriggered: root.copiedFeedback = false
    }

    // 1. 当前状态说明横幅
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: reasonLabel.implicitHeight + 20
        radius: UuTheme.radiusSm
        color: root.setupReason === 1 ? "#EBF2FA" : "#FFF8E7"
        border.width: 1
        border.color: root.setupReason === 1 ? "#C7DCF7" : "#F3D19E"

        Text {
            id: reasonLabel
            anchors.fill: parent
            anchors.margins: 10
            text: root.reasonMessage !== ""
                  ? root.reasonMessage
                  : (root.setupReason === 2
                     ? ("当前主机上匹配到多个" + root.actionLabel + "应用，请从下方列表中手动绑定唯一应用。")
                     : (root.setupReason === 3
                        ? ("此前绑定的" + root.actionLabel + "应用已改名或不存在，请重新选择并绑定。")
                        : ("当前主机尚未检测到可用的" + root.actionLabel + "命令，请按以下步骤配置或直接绑定已有应用。")))
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            lineHeight: 1.4
            wrapMode: Text.WordWrap
        }
    }

    // 2. Sunshine Web UI 配置步骤
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6

        Text {
            Layout.fillWidth: true
            text: "方式一：在 Sunshine Web UI 中添加" + root.actionLabel + "应用"
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            font.weight: Font.Medium
        }

        Text {
            Layout.fillWidth: true
            text: "1. 在远程主机打开 Sunshine Web 控制台（默认 https://localhost:47990），进入「Applications（应用）」并点击「Add New（新增）」。\n"
                  + "2. 将应用名称填写为「" + root.actionLabel + "」（或 " + (root.isShutdown ? "Shutdown" : "Restart") + "）。\n"
                  + "3. 在「Detached Commands（独立命令）」或「Command（命令）」中粘贴下方命令并保存，随后点击底部「刷新并重试」。"
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            lineHeight: 1.45
            wrapMode: Text.WordWrap
        }

        // 等宽命令块 + 一键复制按钮
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            radius: UuTheme.radiusSm
            color: UuTheme.bgContent
            border.width: 1
            border.color: UuTheme.borderControl

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                spacing: 8

                TextEdit {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    readOnly: true
                    selectByMouse: true
                    text: root.effectiveCommand
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilyMono
                    font.pixelSize: UuTheme.fontSizeCaption
                }

                Rectangle {
                    Layout.preferredWidth: Math.max(82, copyBtnLabel.implicitWidth + 20)
                    Layout.preferredHeight: 30
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: root.copiedFeedback
                           ? "#EBF2FA"
                           : UuTheme.secondaryButtonBg(true, copyMouse.pressed, copyMouse.containsMouse)
                    border.width: 1
                    border.color: root.copiedFeedback ? UuTheme.accentPrimary : UuTheme.borderControl

                    Text {
                        id: copyBtnLabel
                        anchors.centerIn: parent
                        text: root.copiedFeedback ? "已复制" : "一键复制"
                        color: root.copiedFeedback ? UuTheme.accentPrimary : UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        font.weight: root.copiedFeedback ? Font.Medium : Font.Normal
                    }

                    MouseArea {
                        id: copyMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.copyCommandToClipboard()
                    }
                }
            }
        }
    }

    // 分割线（仅在存在候选应用时显示）
    Rectangle {
        visible: root.hasCandidates
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: UuTheme.borderDivider
    }

    // 3. 从当前主机已有应用中绑定
    ColumnLayout {
        visible: root.hasCandidates
        Layout.fillWidth: true
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    Layout.fillWidth: true
                    text: "方式二：从当前主机已有应用中绑定"
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeBody
                    font.weight: Font.Medium
                }

                Text {
                    Layout.fillWidth: true
                    text: "绑定仅作用于当前设备，与「进入桌面」配置完全隔离。"
                    color: UuTheme.textMuted
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeMicro
                }
            }

            Rectangle {
                Layout.preferredWidth: Math.max(112, bindBtnLabel.implicitWidth + 24)
                Layout.preferredHeight: 32
                Layout.alignment: Qt.AlignVCenter
                radius: UuTheme.radiusSm
                color: UuTheme.accentStateColor(root.hasValidSelection && !root.busy,
                                                bindMouse.pressed,
                                                bindMouse.containsMouse)

                Text {
                    id: bindBtnLabel
                    anchors.centerIn: parent
                    text: "绑定并立即执行"
                    color: UuTheme.textOnAccent
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    font.weight: Font.Medium
                }

                MouseArea {
                    id: bindMouse
                    anchors.fill: parent
                    enabled: root.hasValidSelection && !root.busy
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: {
                        const targetUuid = root.hostUuid
                        const targetAction = root.actionType
                        const appId = root.selectedAppId
                        const appName = root.selectedAppName
                        root.close()
                        root.bindAppRequested(targetUuid, targetAction, appId, appName)
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(168, (root.candidateApps ? root.candidateApps.length : 0) * 40 + 8)
            radius: UuTheme.radiusSm
            color: UuTheme.bgCard
            border.width: 1
            border.color: UuTheme.borderCard
            clip: true

            ListView {
                id: appListView
                anchors.fill: parent
                anchors.margins: 4
                spacing: 2
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.candidateApps

                delegate: Rectangle {
                    id: appRow
                    required property var modelData
                    required property int index

                    readonly property int itemId: Number(modelData.id)
                    readonly property string itemName: String(modelData.name)
                    readonly property bool isSelected: root.selectedAppId === itemId
                                                       && root.selectedAppName === itemName

                    width: appListView.width
                    height: 38
                    radius: UuTheme.radiusSm
                    color: isSelected
                           ? UuTheme.surfaceSelected
                           : (rowMouse.pressed
                              ? UuTheme.surfacePressed
                              : (rowMouse.containsMouse ? UuTheme.surfaceHover : "transparent"))

                    // 选中态左侧 3 dp 主蓝竖条
                    Rectangle {
                        visible: appRow.isSelected
                        anchors.left: parent.left
                        anchors.leftMargin: 4
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: 16
                        radius: 1.5
                        color: UuTheme.accentPrimary
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 12
                        spacing: 8

                        Text {
                            Layout.fillWidth: true
                            text: appRow.itemName
                            color: appRow.isSelected ? UuTheme.accentPrimary : UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                            font.weight: appRow.isSelected ? Font.Medium : Font.Normal
                            elide: Text.ElideRight
                        }

                        Text {
                            text: "ID: " + appRow.itemId
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilyMono
                            font.pixelSize: UuTheme.fontSizeMicro
                        }
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.selectedAppId = appRow.itemId
                            root.selectedAppName = appRow.itemName
                        }
                    }
                }
            }
        }
    }
}
