import QtQuick
import QtQuick.Layouts
import "../theme"

// 设置卡片行公共骨架：左侧图标占位槽 + 中间标题/副说明/链接 + 右侧控件插槽 + 顶部可选分割线
Item {
    id: root

    property url iconSource: ""
    property bool reserveIconSpace: true
    property string title: ""
    property string subtitle: ""
    property string linkText: ""
    property int subtitleElideMode: Text.ElideRight
    property bool showTopDivider: false
    property real dividerInset: 0
    property bool highlightOnHover: false

    default property alias rightContent: rightSlot.data

    signal linkClicked()

    implicitHeight: Math.max(UuTheme.cardRowMinHeight, contentRow.implicitHeight + 24)
    height: implicitHeight
    width: parent ? parent.width : 560

    // 悬停浅灰底（可选）
    Rectangle {
        anchors.fill: parent
        color: (root.highlightOnHover && rowHover.containsMouse) ? UuTheme.surfaceHover : "transparent"
        Behavior on color {
            ColorAnimation { duration: UuTheme.durationFastMs }
        }
    }

    MouseArea {
        id: rowHover
        anchors.fill: parent
        enabled: root.highlightOnHover
        hoverEnabled: root.highlightOnHover
        acceptedButtons: Qt.NoButton
    }

    // 顶部分割线 (#E5E5E5)
    Rectangle {
        visible: root.showTopDivider
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: root.dividerInset
        anchors.rightMargin: root.dividerInset
        height: 1
        color: UuTheme.borderDivider
    }

    RowLayout {
        id: contentRow
        anchors.fill: parent
        anchors.leftMargin: 20
        anchors.rightMargin: 20
        anchors.topMargin: 12
        anchors.bottomMargin: 12
        spacing: UuTheme.spaceMd

        // 左侧固定图标占位槽（使无图标子行文字与主行完美左对齐）
        Item {
            visible: root.reserveIconSpace || root.iconSource.toString() !== ""
            Layout.preferredWidth: UuTheme.iconSizeLg
            Layout.preferredHeight: UuTheme.iconSizeLg
            Layout.alignment: Qt.AlignVCenter

            UuIcon {
                anchors.centerIn: parent
                visible: root.iconSource.toString() !== ""
                source: root.iconSource
                iconSize: UuTheme.iconSizeLg
                color: root.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
            }
        }

        // 中间标题与副说明区
        Column {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 4

            Text {
                width: parent.width
                text: root.title
                color: root.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeBody
                elide: Text.ElideRight
            }

            RowLayout {
                visible: root.subtitle !== "" || root.linkText !== ""
                width: parent.width
                spacing: 6

                Text {
                    visible: root.subtitle !== ""
                    Layout.fillWidth: root.linkText === ""
                    Layout.maximumWidth: Math.max(40, parent.width - (root.linkText !== "" ? linkLabel.implicitWidth + 10 : 0))
                    text: root.subtitle
                    color: root.enabled ? UuTheme.textMuted : UuTheme.textDisabled
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    elide: root.subtitleElideMode
                }

                Text {
                    id: linkLabel
                    visible: root.linkText !== ""
                    text: root.linkText
                    color: root.enabled ? UuTheme.accentPrimary : UuTheme.textDisabled
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    font.underline: linkMouse.containsMouse

                    MouseArea {
                        id: linkMouse
                        anchors.fill: parent
                        enabled: root.enabled && root.linkText !== ""
                        hoverEnabled: true
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: root.linkClicked()
                    }
                }

                Item {
                    visible: root.linkText !== ""
                    Layout.fillWidth: true
                }
            }
        }

        // 右侧控件插槽
        Row {
            id: rightSlot
            Layout.alignment: Qt.AlignVCenter
            spacing: UuTheme.spaceSm
        }
    }
}
