pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls

import "theme"

// 全应用的 UU 浅色圆角对话框外壳：白底卡片 + 柔和投影 + 半透明暗幕 + 浅底页脚。
// 完整保留 Dialog 继承、standardButtons、standardButton(...)、DialogButtonBox 按钮角色、
// 方向键导航与 stackView 判空焦点恢复。
Dialog {
    id: control

    modal: true
    anchors.centerIn: Overlay.overlay

    leftInset: 0
    topInset: 0
    rightInset: 0
    bottomInset: 0

    topPadding: 20
    bottomPadding: 20
    leftPadding: 24
    rightPadding: 24

    background: Item {
        // 轻量多层柔和投影，避免 MultiEffect 在动态弹窗尺寸变化时产生裁剪误差
        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: -8
            anchors.rightMargin: -8
            anchors.topMargin: -4
            anchors.bottomMargin: -12
            radius: UuTheme.radiusMd + 6
            color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.04)
        }
        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: -4
            anchors.rightMargin: -4
            anchors.topMargin: -2
            anchors.bottomMargin: -6
            radius: UuTheme.radiusMd + 3
            color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.06)
        }
        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: -1
            anchors.rightMargin: -1
            anchors.topMargin: 0
            anchors.bottomMargin: -3
            radius: UuTheme.radiusMd + 1
            color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.06)
        }
        Rectangle {
            anchors.fill: parent
            radius: UuTheme.radiusMd
            color: UuTheme.bgCard
            border.width: 1
            border.color: UuTheme.borderCard
        }
    }

    Overlay.modal: Rectangle {
        color: UuTheme.bgModalBackdrop
    }

    header: Item {
        visible: control.title !== ""
        implicitHeight: visible ? Math.max(52, titleText.implicitHeight + 32) : 0

        Text {
            id: titleText

            anchors {
                left: parent.left
                right: parent.right
                verticalCenter: parent.verticalCenter
                leftMargin: 24
                rightMargin: 24
            }
            text: control.title
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeSectionTitle
            font.weight: Font.Bold
            elide: Text.ElideRight
        }

        Rectangle {
            anchors {
                left: parent.left
                right: parent.right
                bottom: parent.bottom
                leftMargin: 1
                rightMargin: 1
            }
            height: 1
            color: UuTheme.borderDivider
            visible: parent.visible
        }
    }

    // 底部浅色按钮栏（#F7FBFC + 顶部分割线 + 右对齐 34 dp 圆角按钮）
    // NavigableMessageDialog 有自己的 footer（处理 helpRequested），会覆盖这一份并保持同款视觉。
    footer: DialogButtonBox {
        visible: count > 0
        standardButtons: control.standardButtons

        leftInset: 0
        topInset: 0
        rightInset: 0
        bottomInset: 0
        topPadding: 14
        bottomPadding: 14
        leftPadding: 24
        rightPadding: 24
        spacing: UuTheme.spaceSm
        alignment: Qt.AlignRight

        background: Item {
            implicitHeight: UuTheme.dialogFooterHeight
            Rectangle {
                anchors.fill: parent
                anchors.leftMargin: 1
                anchors.rightMargin: 1
                anchors.bottomMargin: 1
                radius: UuTheme.radiusMd - 1
                color: UuTheme.bgDialogFooter
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 1
                anchors.rightMargin: 1
                height: UuTheme.radiusMd
                color: UuTheme.bgDialogFooter
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 1
                anchors.rightMargin: 1
                height: 1
                color: UuTheme.borderDivider
            }
        }

        delegate: Button {
            id: footerBtn

            readonly property Item __focusFrameTarget: null
            readonly property bool isPrimaryRole:
                DialogButtonBox.buttonRole === DialogButtonBox.AcceptRole
                || DialogButtonBox.buttonRole === DialogButtonBox.YesRole
                || DialogButtonBox.buttonRole === DialogButtonBox.ApplyRole

            implicitWidth: Math.max(84, btnText.implicitWidth + 32)
            implicitHeight: UuTheme.dialogButtonHeight
            leftInset: 0
            topInset: 0
            rightInset: 0
            bottomInset: 0
            padding: 0
            spacing: 0
            hoverEnabled: true

            HoverHandler {
                cursorShape: footerBtn.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            }

            contentItem: Text {
                id: btnText
                text: footerBtn.text
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
                font.weight: footerBtn.isPrimaryRole ? Font.Medium : Font.Normal
                color: footerBtn.isPrimaryRole
                       ? UuTheme.textOnAccent
                       : (footerBtn.enabled ? UuTheme.textPrimary : UuTheme.textDisabled)
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }

            background: Rectangle {
                radius: UuTheme.radiusSm
                color: footerBtn.isPrimaryRole
                       ? UuTheme.dialogPrimaryButtonBg(footerBtn.enabled, footerBtn.down, footerBtn.hovered)
                       : UuTheme.secondaryButtonBg(footerBtn.enabled, footerBtn.down, footerBtn.hovered)
                border.width: footerBtn.visualFocus ? 2 : (footerBtn.isPrimaryRole ? 0 : 1)
                border.color: footerBtn.visualFocus
                              ? (footerBtn.isPrimaryRole ? UuTheme.accentPressed : UuTheme.focusRingColor)
                              : UuTheme.borderControl
            }

            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            Keys.onRightPressed: {
                var next = nextItemInFocusChain(true)
                if (next) {
                    next.forceActiveFocus(Qt.TabFocusReason)
                }
            }
            Keys.onLeftPressed: {
                var prev = nextItemInFocusChain(false)
                if (prev) {
                    prev.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            // 向上退回内容区；确认目标在 contentItem 之内，避免绕出模态遮罩
            Keys.onUpPressed: {
                var prev = nextItemInFocusChain(false)
                for (var item = prev; item; item = item.parent) {
                    if (item === control.contentItem) {
                        prev.forceActiveFocus(Qt.TabFocusReason)
                        return
                    }
                }
            }
        }
    }

    onClosed: {
        // We must force focus back to the last item. If we don't,
        // gamepad and keyboard navigation will break after a
        // dialog appears.
        if (typeof stackView !== "undefined" && stackView) {
            stackView.forceActiveFocus()
        }
    }
}
