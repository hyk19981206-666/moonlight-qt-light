import QtQuick
import QtQuick.Layouts
import "../theme"

// 左侧导航栏单行条目（支持选中态浅灰底 + 左侧蓝色短竖线、在线绿点、状态徽章）
Item {
    id: root

    property string label: ""
    property url iconSource: ""
    property color iconColor: active ? UuTheme.accentPrimary : (online ? UuTheme.accentPrimary : UuTheme.textMuted)
    property bool useCustomIconColor: false
    property color customIconColor: UuTheme.textPrimary

    property bool selected: false
    property bool online: true
    property bool showStatusDot: false
    property bool streaming: false
    property string badgeText: ""
    property bool indentForDot: true

    readonly property bool hovered: itemMouse.containsMouse
    readonly property bool pressed: itemMouse.pressed
    readonly property bool active: selected

    signal clicked()

    implicitHeight: UuTheme.sidebarRowHeight
    height: implicitHeight
    width: parent ? parent.width : UuTheme.sidebarWidth

    // 选中 / 悬停 / 按下圆角底板
    Rectangle {
        id: rowBg
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 8
        anchors.topMargin: 1
        anchors.bottomMargin: 1
        radius: 6
        color: UuTheme.sidebarItemBg(root.enabled, root.selected, itemMouse.pressed, itemMouse.containsMouse)

        Behavior on color {
            ColorAnimation { duration: UuTheme.durationFastMs }
        }
    }

    // 选中态最左侧蓝色短竖线 (#3B7EEF, 3x16 dp)
    Rectangle {
        id: activeIndicator
        visible: root.selected
        width: UuTheme.sidebarIndicatorWidth
        height: UuTheme.sidebarIndicatorHeight
        radius: UuTheme.sidebarIndicatorWidth / 2
        color: UuTheme.accentPrimary
        anchors.left: parent.left
        anchors.leftMargin: 2
        anchors.verticalCenter: parent.verticalCenter
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: UuTheme.spaceSm

        // 左侧在线状态绿点占位槽（保持设备行与其他行图标对齐）
        Item {
            visible: root.indentForDot
            Layout.preferredWidth: 8
            Layout.preferredHeight: 8
            Layout.alignment: Qt.AlignVCenter

            Rectangle {
                visible: root.showStatusDot && root.online
                anchors.centerIn: parent
                width: 6
                height: 6
                radius: 3
                color: UuTheme.statusOnlineDot
            }
        }

        // 功能/设备图标
        UuIcon {
            visible: root.iconSource.toString() !== ""
            Layout.preferredWidth: UuTheme.iconSizeMd
            Layout.preferredHeight: UuTheme.iconSizeMd
            Layout.alignment: Qt.AlignVCenter
            source: root.iconSource
            iconSize: UuTheme.iconSizeMd
            color: !root.enabled
                   ? UuTheme.textDisabled
                   : (root.useCustomIconColor ? root.customIconColor : root.iconColor)
        }

        // 文本（超长省略）
        Text {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            text: root.label
            color: !root.enabled
                   ? UuTheme.textDisabled
                   : (root.showStatusDot && !root.online && !root.selected ? UuTheme.textMuted : UuTheme.textPrimary)
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            font.weight: root.selected ? Font.Medium : Font.Normal
            elide: Text.ElideRight
        }

        // 可选右侧状态角标（例如已连接设备提示“已连接”或“1”）
        Rectangle {
            visible: root.streaming || root.badgeText !== ""
            Layout.alignment: Qt.AlignVCenter
            implicitWidth: badgeLabel.implicitWidth + 10
            implicitHeight: 18
            radius: UuTheme.radiusSm
            color: UuTheme.bgConnectionBanner
            border.width: 1
            border.color: UuTheme.accentPrimary

            Text {
                id: badgeLabel
                anchors.centerIn: parent
                text: root.badgeText !== "" ? root.badgeText : "串流中"
                color: UuTheme.accentPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeMicro
                font.weight: Font.Medium
            }
        }
    }

    MouseArea {
        id: itemMouse
        anchors.fill: parent
        enabled: root.enabled
        hoverEnabled: true
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: root.clicked()
    }
}
