pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// 设备三点操作浮层菜单（刷新、重命名、手动指定桌面、更换/刷新封面背景、删除设备）
Popup {
    id: root

    property bool canRefresh: true
    property bool canRename: true
    property bool canSpecifyDesktop: true
    property bool canChangeBackground: true
    property bool showRefreshWallpaper: false
    property bool canDelete: true

    signal refreshClicked()
    signal renameClicked()
    signal specifyDesktopClicked()
    signal changeBackgroundTriggered()
    signal refreshBackgroundTriggered()
    signal deleteClicked()

    function openBelow(anchorItem) {
        if (anchorItem && root.parent) {
            const pos = root.parent.mapFromItem(anchorItem, 0, anchorItem.height + 6)
            root.x = Math.max(8, Math.min(pos.x, root.parent.width - root.width - 8))
            root.y = Math.max(8, Math.min(pos.y, root.parent.height - root.height - 8))
        }
        root.open()
    }

    width: 184
    padding: 6
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        color: UuTheme.bgCard
        radius: UuTheme.radiusMd
        border.width: 1
        border.color: UuTheme.borderCard
    }

    contentItem: Column {
        id: menuCol
        spacing: 2
        width: root.availableWidth

        readonly property var menuEntries: [
            { key: "refresh", label: "刷新", icon: "refresh", danger: false, visible: root.canRefresh },
            { key: "rename", label: "重命名", icon: "rename-edit", danger: false, visible: root.canRename },
            { key: "specify", label: "手动指定桌面", icon: "display", danger: false, visible: root.canSpecifyDesktop },
            { key: "changeBg", label: "更换封面背景…", icon: "wallpaper", danger: false, visible: root.canChangeBackground },
            { key: "refreshBg", label: "刷新封面壁纸", icon: "refresh", danger: false, visible: root.showRefreshWallpaper },
            { key: "delete", label: "删除设备", icon: "delete-trash", danger: true, visible: root.canDelete }
        ]

        Repeater {
            model: menuCol.menuEntries

            Rectangle {
                id: menuRow
                required property var modelData

                visible: Boolean(modelData.visible)
                width: menuCol.width
                height: visible ? 36 : 0
                radius: UuTheme.radiusSm
                color: {
                    if (modelData.danger) {
                        if (rowMouse.pressed) return UuTheme.dangerPressedBg
                        if (rowMouse.containsMouse) return UuTheme.dangerHoverBg
                        return "transparent"
                    }
                    if (rowMouse.pressed) return UuTheme.surfacePressed
                    if (rowMouse.containsMouse) return UuTheme.surfaceHover
                    return "transparent"
                }

                Behavior on color {
                    ColorAnimation { duration: UuTheme.durationFastMs }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: UuTheme.spaceSm

                    UuIcon {
                        Layout.preferredWidth: UuTheme.iconSizeSm
                        Layout.preferredHeight: UuTheme.iconSizeSm
                        Layout.alignment: Qt.AlignVCenter
                        source: UuTheme.iconUrl(menuRow.modelData.icon)
                        iconSize: UuTheme.iconSizeSm
                        color: menuRow.modelData.danger ? UuTheme.textDanger : UuTheme.textPrimary
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        text: menuRow.modelData.label
                        color: menuRow.modelData.danger ? UuTheme.textDanger : UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeBody
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        const actionKey = menuRow.modelData.key
                        root.close()
                        if (actionKey === "refresh") root.refreshClicked()
                        else if (actionKey === "rename") root.renameClicked()
                        else if (actionKey === "specify") root.specifyDesktopClicked()
                        else if (actionKey === "changeBg") root.changeBackgroundTriggered()
                        else if (actionKey === "refreshBg") root.refreshBackgroundTriggered()
                        else if (actionKey === "delete") root.deleteClicked()
                    }
                }
            }
        }
    }
}
