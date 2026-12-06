import QtQuick
import "../theme"

// 白色设置卡片容器（#FFFFFF、细边框 #E6E7E9、圆角 4 dp）
Rectangle {
    id: root

    default property alias content: rowsColumn.data

    implicitHeight: rowsColumn.implicitHeight
    height: implicitHeight
    width: parent ? parent.width : 560
    radius: UuTheme.radiusSm
    color: UuTheme.bgCard
    border.width: 1
    border.color: UuTheme.borderCard
    clip: true

    Column {
        id: rowsColumn
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 0
    }
}
