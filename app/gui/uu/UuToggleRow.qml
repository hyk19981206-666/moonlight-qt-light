import QtQuick
import "../theme"

// 设置卡片开关行（左图标 + 中标题/副说明 + 右状态字样及蓝/灰胶囊开关）
UuSettingRowFrame {
    id: root

    property bool checked: false
    property bool showStateLabel: true
    property string onLabel: "开"
    property string offLabel: "关"

    signal toggled(bool checked)

    Text {
        visible: root.showStateLabel
        anchors.verticalCenter: parent.verticalCenter
        text: root.checked ? root.onLabel : root.offLabel
        color: root.enabled ? UuTheme.textSecondary : UuTheme.textDisabled
        font.family: UuTheme.fontFamilySans
        font.pixelSize: 13
    }

    // 40x22 dp 胶囊开关
    Rectangle {
        id: switchTrack
        anchors.verticalCenter: parent.verticalCenter
        width: UuTheme.switchWidth
        height: UuTheme.switchHeight
        radius: UuTheme.radiusPill
        color: {
            if (!root.enabled) {
                return root.checked ? UuTheme.accentDisabled : UuTheme.borderControl
            }
            if (root.checked) {
                if (switchMouse.pressed) return UuTheme.accentPressed
                if (switchMouse.containsMouse) return UuTheme.accentHover
                return UuTheme.accentPrimary
            }
            return UuTheme.switchOffTrack
        }

        Behavior on color {
            ColorAnimation { duration: UuTheme.durationFastMs }
        }

        Rectangle {
            id: switchThumb
            width: UuTheme.switchHeight - 4
            height: UuTheme.switchHeight - 4
            radius: (UuTheme.switchHeight - 4) / 2
            y: 2
            x: root.checked ? (switchTrack.width - width - 2) : 2
            color: UuTheme.switchThumb

            Behavior on x {
                NumberAnimation {
                    duration: UuTheme.durationNormalMs
                    easing.type: Easing.OutCubic
                }
            }
        }

        MouseArea {
            id: switchMouse
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: {
                root.checked = !root.checked
                root.toggled(root.checked)
            }
        }
    }
}
