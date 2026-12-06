pragma ComponentBehavior: Bound
import QtQuick
import "../theme"

// 键盘设置快捷键行（左图标 + 中动作名 + 右浅蓝按键胶囊 + 可选铅笔编辑按钮）
UuSettingRowFrame {
    id: root

    // 按键列表，例如 ["Ctrl", "Alt", "Enter"]
    property var keys: []
    property string emptyKeysText: "未配置"
    property bool editable: true

    signal editClicked()
    signal keysClicked()

    dividerInset: 20

    // 按键胶囊组容器（将 MouseArea 与 Row 分离，避免 Row 子项锚点冲突）
    Item {
        id: keycapsContainer
        anchors.verticalCenter: parent.verticalCenter
        implicitWidth: keycapsRow.implicitWidth
        implicitHeight: 24
        width: implicitWidth
        height: implicitHeight

        Row {
            id: keycapsRow
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6

            Repeater {
                model: root.keys

                Rectangle {
                    id: keycap
                    required property var modelData

                    height: 24
                    width: Math.max(26, keyLabel.implicitWidth + 16)
                    radius: UuTheme.radiusSm
                    color: UuTheme.keycapBg

                    Text {
                        id: keyLabel
                        anchors.centerIn: parent
                        text: String(keycap.modelData)
                        color: UuTheme.keycapText
                        font.family: UuTheme.fontFamilyMono
                        font.pixelSize: UuTheme.fontSizeCaption
                        font.weight: Font.Medium
                    }
                }
            }

            // 未设置按键时的弱提示
            Text {
                visible: !root.keys || root.keys.length === 0
                height: 24
                verticalAlignment: Text.AlignVCenter
                text: root.emptyKeysText
                color: UuTheme.textMuted
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeCaption
            }
        }

        MouseArea {
            anchors.fill: parent
            enabled: root.enabled
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.keysClicked()
        }
    }

    // 可选铅笔编辑按钮
    Rectangle {
        visible: root.editable
        anchors.verticalCenter: parent.verticalCenter
        width: 28
        height: 28
        radius: UuTheme.radiusSm
        color: editMouse.pressed ? UuTheme.surfacePressed
             : (editMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

        UuIcon {
            anchors.centerIn: parent
            source: UuTheme.iconUrl("rename-edit")
            iconSize: UuTheme.iconSizeSm
            color: root.enabled ? UuTheme.textSecondary : UuTheme.textDisabled
        }

        MouseArea {
            id: editMouse
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.editClicked()
        }
    }
}
