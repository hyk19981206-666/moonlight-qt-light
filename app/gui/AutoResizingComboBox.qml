pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects

import SdlGamepadKeyNavigation 1.0

import "theme"

// https://stackoverflow.com/questions/45029968/how-do-i-set-the-combobox-width-to-fit-the-largest-item
ComboBox {
    id: control

    // 关掉 FluentWinUI3 那圈默认焦点框，焦点由背景的 2px accentPrimary 边框表达。
    readonly property Item __focusFrameTarget: null

    property int textWidth

    font.family: UuTheme.fontFamilySans
    font.pixelSize: 13

    leftInset: 0
    topInset: 0
    rightInset: 0
    bottomInset: 0
    leftPadding: 12
    rightPadding: 32
    topPadding: 0
    bottomPadding: 0

    // 每一项文字之外还要留出：控件自身的左右 padding、下拉箭头，以及 contentItem 自身 padding。
    property int desiredWidth: textWidth + leftPadding + rightPadding + (indicator ? indicator.width : 16)
                               + (contentItem ? contentItem.leftPadding + contentItem.rightPadding : 0) + 12
    property int maximumWidth: parent ? parent.width : 480

    implicitWidth: desiredWidth < maximumWidth ? desiredWidth : maximumWidth
    implicitHeight: 34

    onCountChanged: recalculateWidth()
    onFontChanged: recalculateWidth()

    TextMetrics {
        id: popupMetrics
    }

    TextMetrics {
        id: textMetrics
    }

    function recalculateWidth() {
        textMetrics.font = font
        popupMetrics.font = popup.font
        textWidth = 0
        for (var i = 0; i < count; i++) {
            textMetrics.text = textAt(i)
            popupMetrics.text = textAt(i)
            textWidth = Math.max(textMetrics.width, textWidth)
            textWidth = Math.max(popupMetrics.width, textWidth)
        }
    }

    onActivated: recalculateWidth()

    // 收起状态下上下键的去向，避免弹窗中的下拉框成为焦点陷阱
    property Item navUpItem: null
    property Item navDownItem: null

    readonly property bool arrowNavigation: navUpItem !== null || navDownItem !== null

    Keys.onUpPressed: function(event) {
        if (popup.opened || !arrowNavigation) {
            event.accepted = false
            return
        }
        if (navUpItem) {
            navUpItem.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    Keys.onDownPressed: function(event) {
        if (popup.opened || !arrowNavigation) {
            event.accepted = false
            return
        }
        if (navDownItem) {
            navDownItem.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    Keys.onLeftPressed: function(event) {
        event.accepted = popup.opened
    }

    Keys.onRightPressed: function(event) {
        event.accepted = popup.opened
    }

    HoverHandler {
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    // 显式浅色文本渲染，彻底根治与全局浅色调色板冲突导致的黑底黑字
    contentItem: Text {
        leftPadding: 0
        rightPadding: 4
        text: control.displayText
        font: control.font
        color: control.enabled ? UuTheme.textPrimary : UuTheme.textDisabled
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    indicator: Item {
        x: control.width - width - 10
        y: (control.height - height) / 2
        width: 14
        height: 14

        Image {
            id: chevronImg
            anchors.fill: parent
            source: control.popup.opened ? UuTheme.iconUrl("chevron-up") : UuTheme.iconUrl("chevron-down")
            sourceSize: Qt.size(28, 28)
            fillMode: Image.PreserveAspectFit
            smooth: true
            mipmap: true
            visible: false
        }

        MultiEffect {
            anchors.fill: chevronImg
            source: chevronImg
            brightness: 1.0
            colorization: 1.0
            colorizationColor: control.enabled ? UuTheme.textSecondary : UuTheme.textDisabled
        }
    }

    background: Rectangle {
        implicitWidth: 120
        implicitHeight: 34

        radius: UuTheme.radiusSm
        color: !control.enabled
               ? UuTheme.surfaceDisabled
               : (control.pressed
                  ? UuTheme.surfacePressed
                  : (control.hovered ? UuTheme.bgDropdownHover : UuTheme.bgCard))
        border.width: control.visualFocus ? 2 : 1
        border.color: (control.visualFocus || control.popup.opened)
                      ? UuTheme.accentPrimary
                      : UuTheme.borderControl

        Behavior on border.color {
            ColorAnimation { duration: UuTheme.durationFastMs }
        }
    }

    // 下拉项的行高
    readonly property int popupItemHeight: 34

    delegate: ItemDelegate {
        id: comboItem

        required property int index

        readonly property bool isSelected: control.currentIndex === index
        readonly property string itemText: control.textAt(index)

        width: ListView.view ? ListView.view.width : control.width
        height: control.popupItemHeight
        leftInset: 0
        topInset: 0
        rightInset: 0
        bottomInset: 0
        padding: 0
        highlighted: control.highlightedIndex === index
        hoverEnabled: true

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }

        contentItem: Text {
            leftPadding: 14
            rightPadding: 10
            text: comboItem.itemText
            font.family: control.font.family
            font.pixelSize: control.font.pixelSize
            font.weight: comboItem.isSelected ? Font.Medium : Font.Normal
            color: comboItem.isSelected ? UuTheme.accentPrimary : UuTheme.textPrimary
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: UuTheme.radiusSm
            color: {
                if (comboItem.down) {
                    return UuTheme.surfacePressed
                }
                if (comboItem.isSelected) {
                    return UuTheme.surfaceSelected
                }
                if (comboItem.hovered || comboItem.highlighted) {
                    return UuTheme.surfaceHover
                }
                return "transparent"
            }

            // 当前选中项左侧 3 dp × 16 dp 主蓝竖条（浅色桌面风格下拉规范）
            Rectangle {
                anchors.left: parent.left
                anchors.leftMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                width: UuTheme.dropdownIndicatorWidth
                height: UuTheme.dropdownIndicatorHeight
                radius: 1.5
                color: UuTheme.accentPrimary
                visible: comboItem.isSelected
            }
        }
    }

    popup: Popup {
        id: comboPopup

        property real maxHeight: 320
        readonly property real wantedHeight:
            Math.max(control.count * control.popupItemHeight,
                     comboListView.contentHeight) + topPadding + bottomPadding

        y: control.height + 4
        width: control.width
        implicitHeight: Math.min(wantedHeight, maxHeight)
        font: control.font

        topPadding: 4
        bottomPadding: 4
        leftPadding: 4
        rightPadding: 4
        topInset: 0
        bottomInset: 0
        leftInset: 0
        rightInset: 0

        onAboutToShow: {
            SdlGamepadKeyNavigation.suspendUiNavMode()

            var overlay = Overlay.overlay
            var winHeight = overlay ? overlay.height : 720
            var scenePos = control.mapToItem(overlay, 0, 0)

            var below = winHeight - scenePos.y - control.height - UuTheme.spaceSm - 4
            var above = scenePos.y - UuTheme.spaceSm - 4

            if (wantedHeight <= below || below >= above) {
                maxHeight = Math.max(below, control.popupItemHeight * 3 + topPadding + bottomPadding)
                y = control.height + 4
            }
            else {
                maxHeight = Math.max(above, control.popupItemHeight * 3 + topPadding + bottomPadding)
                y = -Math.min(wantedHeight, maxHeight) - 4
            }
        }

        onAboutToHide: {
            SdlGamepadKeyNavigation.resumeUiNavMode()
        }

        // 浅色圆角浮层 + 柔和轻投影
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
                radius: UuTheme.radiusDropdown
                color: UuTheme.bgCard
                border.width: 1
                border.color: UuTheme.borderCard
            }
        }

        contentItem: ListView {
            id: comboListView
            clip: true
            implicitHeight: contentHeight
            model: control.delegateModel
            currentIndex: control.highlightedIndex

            ScrollIndicator.vertical: ScrollIndicator {}
        }
    }
}
