import QtQuick
import "../theme"

// 路径选择 / 按钮操作行（左图标 + 中标题/路径说明 + 右侧描边按钮及编辑/文件夹图标按钮）
UuSettingRowFrame {
    id: root

    property string actionText: ""
    property bool showEditButton: false
    property bool showBrowseButton: false
    property string statusText: ""

    signal actionClicked()
    signal editClicked()
    signal browseClicked()

    subtitleElideMode: Text.ElideMiddle

    // 弱状态胶囊（可选）
    Rectangle {
        visible: root.statusText !== ""
        anchors.verticalCenter: parent.verticalCenter
        width: statusLabel.implicitWidth + 18
        height: 28
        radius: UuTheme.radiusSm
        color: UuTheme.surfaceDisabled
        border.width: 1
        border.color: UuTheme.borderCard

        Text {
            id: statusLabel
            anchors.centerIn: parent
            text: root.statusText
            color: UuTheme.textMuted
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
        }
    }

    // 铅笔编辑按钮
    Rectangle {
        visible: root.showEditButton
        anchors.verticalCenter: parent.verticalCenter
        width: 30
        height: 30
        radius: UuTheme.radiusSm
        color: editBtnMouse.pressed ? UuTheme.surfacePressed
             : (editBtnMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

        UuIcon {
            anchors.centerIn: parent
            source: UuTheme.iconUrl("rename-edit")
            iconSize: UuTheme.iconSizeMd
            color: root.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
        }

        MouseArea {
            id: editBtnMouse
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.editClicked()
        }
    }

    // 文件夹浏览按钮
    Rectangle {
        visible: root.showBrowseButton
        anchors.verticalCenter: parent.verticalCenter
        width: 30
        height: 30
        radius: UuTheme.radiusSm
        color: browseBtnMouse.pressed ? UuTheme.surfacePressed
             : (browseBtnMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

        UuIcon {
            anchors.centerIn: parent
            source: UuTheme.iconUrl("folder")
            iconSize: UuTheme.iconSizeMd
            color: root.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
        }

        MouseArea {
            id: browseBtnMouse
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.browseClicked()
        }
    }

    // 文本描边操作按钮（例如“添加”“还原默认按键”“浏览...”）
    Rectangle {
        visible: root.actionText !== ""
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(72, actionBtnLabel.implicitWidth + 24)
        height: 30
        radius: UuTheme.radiusSm
        color: UuTheme.secondaryButtonBg(root.enabled, actionBtnMouse.pressed, actionBtnMouse.containsMouse)
        border.width: 1
        border.color: UuTheme.borderControl

        Text {
            id: actionBtnLabel
            anchors.centerIn: parent
            text: root.actionText
            color: root.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
        }

        MouseArea {
            id: actionBtnMouse
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.actionClicked()
        }
    }
}
