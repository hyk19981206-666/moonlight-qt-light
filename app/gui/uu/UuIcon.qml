import QtQuick
import QtQuick.Effects
import "../theme"

// 统一渲染 2A 线性 SVG 图标并着色，支持 200% DPI 清晰采样且不拦截鼠标事件
Item {
    id: root

    property url source: ""
    property color color: UuTheme.textPrimary
    property int iconSize: UuTheme.iconSizeMd
    property real iconOpacity: 1.0

    implicitWidth: iconSize
    implicitHeight: iconSize
    width: implicitWidth
    height: implicitHeight
    opacity: iconOpacity

    Image {
        id: rawIcon
        anchors.centerIn: parent
        width: root.iconSize
        height: root.iconSize
        source: root.source
        sourceSize: Qt.size(Math.max(24, Math.ceil(root.iconSize * 2)), Math.max(24, Math.ceil(root.iconSize * 2)))
        fillMode: Image.PreserveAspectFit
        smooth: true
        mipmap: true
        visible: false
    }

    MultiEffect {
        anchors.fill: rawIcon
        source: rawIcon
        brightness: 1.0
        colorization: 1.0
        colorizationColor: root.color
        visible: root.source.toString() !== ""
    }
}
