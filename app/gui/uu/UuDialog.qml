import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// UU 浅色圆角白卡通用模态弹窗外壳
Popup {
    id: root

    property string title: ""
    property string primaryText: "确定"
    property string secondaryText: "取消"
    property bool showPrimaryButton: true
    property bool showSecondaryButton: true
    property bool primaryEnabled: true
    property bool primaryDanger: false
    property string extraActionText: ""
    property int dialogWidth: 440

    default property alias bodyContent: bodyColumn.data

    signal primaryClicked()
    signal secondaryClicked()
    signal extraActionClicked()

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(dialogWidth, Overlay.overlay ? Math.max(300, Overlay.overlay.width - 48) : dialogWidth)
    padding: 0
    closePolicy: Popup.CloseOnEscape

    Overlay.modal: Rectangle {
        color: Qt.rgba(0.098, 0.102, 0.110, 0.38)
    }

    background: Rectangle {
        color: UuTheme.bgCard
        radius: UuTheme.radiusMd
        border.width: 1
        border.color: UuTheme.borderCard
    }

    contentItem: ColumnLayout {
        spacing: 0

        // 标题栏
        Item {
            visible: root.title !== ""
            Layout.fillWidth: true
            Layout.preferredHeight: 50

            Text {
                anchors.left: parent.left
                anchors.right: closeIconBtn.left
                anchors.leftMargin: 20
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                text: root.title
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeSectionTitle
                font.weight: Font.Bold
                elide: Text.ElideRight
            }

            Rectangle {
                id: closeIconBtn
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                width: 28
                height: 28
                radius: UuTheme.radiusSm
                color: closeIconMouse.pressed ? UuTheme.surfacePressed
                     : (closeIconMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

                UuIcon {
                    anchors.centerIn: parent
                    source: UuTheme.iconUrl("window-close")
                    iconSize: 14
                    color: UuTheme.textSecondary
                }

                MouseArea {
                    id: closeIconMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.secondaryClicked()
                        root.close()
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

        // 内容区
        ColumnLayout {
            id: bodyColumn
            Layout.fillWidth: true
            Layout.margins: 20
            spacing: UuTheme.spaceMd
        }

        // 底部按钮栏
        Item {
            visible: root.showPrimaryButton || root.showSecondaryButton || root.extraActionText !== ""
            Layout.fillWidth: true
            Layout.preferredHeight: 56

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: UuTheme.borderDivider
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: UuTheme.spaceSm

                // 左侧附加按钮（例如刷新/重置）
                Rectangle {
                    visible: root.extraActionText !== ""
                    Layout.preferredWidth: Math.max(76, extraLabel.implicitWidth + 24)
                    Layout.preferredHeight: 34
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: UuTheme.secondaryButtonBg(true, extraMouse.pressed, extraMouse.containsMouse)
                    border.width: 1
                    border.color: UuTheme.borderControl

                    Text {
                        id: extraLabel
                        anchors.centerIn: parent
                        text: root.extraActionText
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                    }

                    MouseArea {
                        id: extraMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.extraActionClicked()
                    }
                }

                Item {
                    Layout.fillWidth: true
                }

                // 次按钮
                Rectangle {
                    visible: root.showSecondaryButton
                    Layout.preferredWidth: Math.max(76, secLabel.implicitWidth + 24)
                    Layout.preferredHeight: 34
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: UuTheme.secondaryButtonBg(true, secMouse.pressed, secMouse.containsMouse)
                    border.width: 1
                    border.color: UuTheme.borderControl

                    Text {
                        id: secLabel
                        anchors.centerIn: parent
                        text: root.secondaryText
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                    }

                    MouseArea {
                        id: secMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.secondaryClicked()
                            root.close()
                        }
                    }
                }

                // 主按钮
                Rectangle {
                    visible: root.showPrimaryButton
                    Layout.preferredWidth: Math.max(84, priLabel.implicitWidth + 28)
                    Layout.preferredHeight: 34
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: {
                        if (!root.primaryEnabled) {
                            return UuTheme.accentDisabled
                        }
                        if (root.primaryDanger) {
                            if (priMouse.pressed) return UuTheme.windowClosePressedBg
                            if (priMouse.containsMouse) return UuTheme.windowCloseHoverBg
                            return UuTheme.statusDanger
                        }
                        return UuTheme.accentStateColor(true, priMouse.pressed, priMouse.containsMouse)
                    }

                    Text {
                        id: priLabel
                        anchors.centerIn: parent
                        text: root.primaryText
                        color: UuTheme.textOnAccent
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        font.weight: Font.Medium
                    }

                    MouseArea {
                        id: priMouse
                        anchors.fill: parent
                        enabled: root.primaryEnabled
                        hoverEnabled: true
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: root.primaryClicked()
                    }
                }
            }
        }
    }
}
