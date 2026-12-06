pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// 设置卡片下拉选择/弹窗触发行（左图标 + 中标题/副说明 + 右下拉按钮）
UuSettingRowFrame {
    id: root

    // 选项数组：字符串或 { label, value } 对象
    property var options: []
    property int currentIndex: 0
    property string customText: ""
    property bool useExternalPopup: false
    property int selectorMinWidth: 120

    readonly property string currentText: {
        if (customText !== "") return customText
        if (!options || currentIndex < 0 || currentIndex >= options.length) return "请选择"
        const item = options[currentIndex]
        if (item !== null && typeof item === "object" && item.label !== undefined) {
            return String(item.label)
        }
        return String(item)
    }

    signal clicked()
    signal optionSelected(int index, var option)

    Rectangle {
        id: comboButton
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(root.selectorMinWidth, comboRow.implicitWidth + 20)
        height: 32
        radius: UuTheme.radiusSm
        color: UuTheme.secondaryButtonBg(root.enabled, comboMouse.pressed, comboMouse.containsMouse)
        border.width: 1
        border.color: dropdownPopup.opened ? UuTheme.accentPrimary : UuTheme.borderControl

        Behavior on color {
            ColorAnimation { duration: UuTheme.durationFastMs }
        }

        RowLayout {
            id: comboRow
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 8
            spacing: 6

            Text {
                Layout.fillWidth: true
                text: root.currentText
                color: root.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeCaption
                elide: Text.ElideRight
            }

            UuIcon {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                source: dropdownPopup.opened ? UuTheme.iconUrl("chevron-up") : UuTheme.iconUrl("chevron-down")
                iconSize: 14
                color: root.enabled ? UuTheme.textSecondary : UuTheme.textDisabled
            }
        }

        MouseArea {
            id: comboMouse
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: {
                root.clicked()
                if (!root.useExternalPopup && root.options && root.options.length > 0) {
                    if (dropdownPopup.opened) dropdownPopup.close()
                    else dropdownPopup.open()
                }
            }
        }

        Popup {
            id: dropdownPopup
            x: 0
            y: comboButton.height + 4
            width: Math.max(comboButton.width, 150)
            padding: 4
            modal: false
            focus: true
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

            // 浅色圆角浮层 + 柔和轻投影（现代浅色风格下拉菜单）
            background: Item {
                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: -4
                    anchors.rightMargin: -4
                    anchors.topMargin: -1
                    anchors.bottomMargin: -7
                    radius: UuTheme.radiusDropdown + 3
                    color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.05)
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: -1
                    anchors.rightMargin: -1
                    anchors.topMargin: 0
                    anchors.bottomMargin: -3
                    radius: UuTheme.radiusDropdown + 1
                    color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.07)
                }
                Rectangle {
                    anchors.fill: parent
                    color: UuTheme.bgCard
                    radius: UuTheme.radiusDropdown
                    border.width: 1
                    border.color: UuTheme.borderCard
                }
            }

            contentItem: Column {
                id: optCol
                width: dropdownPopup.availableWidth
                spacing: 2

                Repeater {
                    model: root.options

                    Rectangle {
                        id: optRow
                        required property int index
                        required property var modelData

                        readonly property bool isSelected: index === root.currentIndex
                        readonly property string optionLabel: (modelData !== null && typeof modelData === "object" && modelData.label !== undefined)
                                                            ? String(modelData.label) : String(modelData)

                        width: optCol.width
                        height: 32
                        radius: UuTheme.radiusSm
                        color: {
                            if (optMouse.pressed) return UuTheme.surfacePressed
                            if (optMouse.containsMouse) return UuTheme.surfaceHover
                            if (isSelected) return UuTheme.surfaceSelected
                            return "transparent"
                        }

                        // 当前选中项左侧 3 dp × 16 dp 主蓝竖条
                        Rectangle {
                            anchors.left: parent.left
                            anchors.leftMargin: 4
                            anchors.verticalCenter: parent.verticalCenter
                            width: UuTheme.dropdownIndicatorWidth
                            height: UuTheme.dropdownIndicatorHeight
                            radius: 1.5
                            color: UuTheme.accentPrimary
                            visible: optRow.isSelected
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 13
                            anchors.rightMargin: 8
                            spacing: 6

                            Text {
                                Layout.fillWidth: true
                                text: optRow.optionLabel
                                color: optRow.isSelected ? UuTheme.accentPrimary : UuTheme.textPrimary
                                font.family: UuTheme.fontFamilySans
                                font.pixelSize: UuTheme.fontSizeCaption
                                font.weight: optRow.isSelected ? Font.Medium : Font.Normal
                                elide: Text.ElideRight
                            }

                            UuIcon {
                                visible: optRow.isSelected
                                Layout.preferredWidth: 14
                                Layout.preferredHeight: 14
                                source: UuTheme.iconUrl("check")
                                iconSize: 14
                                color: UuTheme.accentPrimary
                            }
                        }

                        MouseArea {
                            id: optMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.currentIndex = optRow.index
                                dropdownPopup.close()
                                root.optionSelected(optRow.index, optRow.modelData)
                            }
                        }
                    }
                }
            }
        }
    }
}
