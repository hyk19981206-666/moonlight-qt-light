import QtQuick
import "../theme"

// 主窗口自定义标题栏（48 dp 高，左侧品牌占位，右侧菜单/最小化/关闭，无独立最大化按钮）
Rectangle {
    id: root

    property string brandTitle: UuTheme.brandDisplayName
    property url brandIconSource: UuTheme.iconUrl("brand-placeholder")
    property bool tintBrandIcon: true
    property bool showMenuButton: true
    property bool showMinimizeButton: true
    property bool showCloseButton: true
    property bool splitBackground: true
    property real sidebarWidth: UuTheme.sidebarWidth
    property bool handleQmlDrag: false

    readonly property alias dragRegion: titleDragArea
    readonly property alias menuButtonItem: menuBtn

    signal menuClicked()
    signal minimizeClicked()
    signal closeClicked()
    signal titleDoubleClicked()
    signal systemMoveRequested()

    implicitHeight: UuTheme.titleBarHeight
    height: implicitHeight
    color: splitBackground ? UuTheme.bgContent : UuTheme.bgContent

    // 左侧与侧栏同色的背景拼接块，与 UU 主窗口左栏视觉贯通
    Rectangle {
        visible: root.splitBackground
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: root.sidebarWidth
        color: UuTheme.bgSidebar
    }

    // 窗口拖动区域（Windows 由 WindowsWindowChrome 原生处理，Linux 由 handleQmlDrag 接管）
    MouseArea {
        id: titleDragArea
        anchors.left: parent.left
        anchors.right: rightControls.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        acceptedButtons: Qt.LeftButton
        enabled: root.handleQmlDrag

        property point pressPosition: Qt.point(0, 0)
        property bool systemMoveStarted: false

        onPressed: function(mouse) {
            pressPosition = Qt.point(mouse.x, mouse.y)
            systemMoveStarted = false
        }
        onPositionChanged: function(mouse) {
            if (!pressed || systemMoveStarted) {
                return
            }
            const dx = Math.abs(mouse.x - pressPosition.x)
            const dy = Math.abs(mouse.y - pressPosition.y)
            if (Math.max(dx, dy) >= 10) {
                systemMoveStarted = true
                root.systemMoveRequested()
            }
        }
        onDoubleClicked: root.titleDoubleClicked()
    }

    // 左侧品牌占位区（Moonlight 图标 + 名称）
    Row {
        id: brandRow
        anchors.left: parent.left
        anchors.leftMargin: UuTheme.spaceLg
        anchors.verticalCenter: parent.verticalCenter
        spacing: UuTheme.spaceSm
        width: Math.max(0, root.sidebarWidth - UuTheme.spaceLg * 2)

        Item {
            width: 22
            height: 22
            anchors.verticalCenter: parent.verticalCenter

            UuIcon {
                anchors.centerIn: parent
                visible: root.tintBrandIcon
                source: root.brandIconSource
                iconSize: 20
                color: UuTheme.accentPrimary
            }

            Image {
                anchors.centerIn: parent
                visible: !root.tintBrandIcon && root.brandIconSource.toString() !== ""
                width: 20
                height: 20
                source: root.brandIconSource
                sourceSize: Qt.size(40, 40)
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
            }
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, brandRow.width - 30)
            text: root.brandTitle
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            font.weight: Font.Medium
            elide: Text.ElideRight
        }
    }

    // 右侧精简操作区：菜单按钮 + 分割线 + 最小化 + 关闭（不设独立最大化按钮）
    Row {
        id: rightControls
        anchors.right: parent.right
        anchors.rightMargin: UuTheme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        // 精简菜单按钮（≡）
        Rectangle {
            id: menuBtn
            visible: root.showMenuButton
            width: 36
            height: 32
            radius: UuTheme.radiusSm
            anchors.verticalCenter: parent.verticalCenter
            color: menuMouse.pressed ? UuTheme.surfacePressed
                 : (menuMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

            Behavior on color {
                ColorAnimation { duration: UuTheme.durationFastMs }
            }

            Column {
                anchors.centerIn: parent
                spacing: 3.5

                Repeater {
                    model: 3
                    Rectangle {
                        width: 14
                        height: 1.5
                        radius: 0.75
                        color: UuTheme.textPrimary
                    }
                }
            }

            MouseArea {
                id: menuMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.ArrowCursor
                onClicked: root.menuClicked()
            }
        }

        // 竖向分隔线
        Rectangle {
            visible: root.showMenuButton && (root.showMinimizeButton || root.showCloseButton)
            width: 1
            height: 14
            anchors.verticalCenter: parent.verticalCenter
            color: UuTheme.borderControl
        }

        // 最小化按钮
        Rectangle {
            id: minBtn
            visible: root.showMinimizeButton
            width: 36
            height: 32
            radius: UuTheme.radiusSm
            anchors.verticalCenter: parent.verticalCenter
            color: minMouse.pressed ? UuTheme.surfacePressed
                 : (minMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

            Behavior on color {
                ColorAnimation { duration: UuTheme.durationFastMs }
            }

            UuIcon {
                anchors.centerIn: parent
                source: UuTheme.iconUrl("window-minimize")
                iconSize: UuTheme.iconSizeSm
                color: UuTheme.textPrimary
            }

            MouseArea {
                id: minMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.ArrowCursor
                onClicked: root.minimizeClicked()
            }
        }

        // 关闭按钮
        Rectangle {
            id: closeBtn
            visible: root.showCloseButton
            width: 36
            height: 32
            radius: UuTheme.radiusSm
            anchors.verticalCenter: parent.verticalCenter
            color: closeMouse.pressed ? UuTheme.windowClosePressedBg
                 : (closeMouse.containsMouse ? UuTheme.windowCloseHoverBg : "transparent")

            Behavior on color {
                ColorAnimation { duration: UuTheme.durationFastMs }
            }

            UuIcon {
                anchors.centerIn: parent
                source: UuTheme.iconUrl("window-close")
                iconSize: UuTheme.iconSizeSm
                color: (closeMouse.containsMouse || closeMouse.pressed)
                       ? UuTheme.windowCloseHoverFg : UuTheme.textPrimary
            }

            MouseArea {
                id: closeMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.ArrowCursor
                onClicked: root.closeClicked()
            }
        }
    }
}
