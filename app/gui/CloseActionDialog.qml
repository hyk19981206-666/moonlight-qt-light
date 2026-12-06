import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import "theme"

NavigableDialog {
    id: dialog

    signal minimizeRequested(bool remember, Item previousFocus)
    signal exitRequested(bool remember)
    signal cancelRequested(Item previousFocus)

    property Item previousFocus: null
    property string selectedAction: ""
    property bool rememberSelection: false

    property Item lastFocusedAction: cancelCloseButton

    title: qsTranslate("main", "Close Moonlight")
    closePolicy: Popup.CloseOnEscape
    width: Math.max(360, Math.min(480, (Overlay.overlay ? Overlay.overlay.width : 560) - 48))

    function focusAction(button) {
        lastFocusedAction = button
        button.forceActiveFocus(Qt.TabFocusReason)
    }

    function openWithFocus(item) {
        previousFocus = item
        selectedAction = ""
        rememberSelection = false
        open()
    }

    // Wait for the popup to finish closing before its inherited focus reset
    // and the requested window action can run.
    onClosed: {
        var item = previousFocus
        previousFocus = null
        if (selectedAction === "minimize") {
            minimizeRequested(rememberSelection, item)
        }
        else if (selectedAction === "exit") {
            exitRequested(rememberSelection)
        }
        else {
            cancelRequested(item)
        }
        selectedAction = ""
    }

    onOpened: {
        rememberCloseAction.checked = false
        focusAction(cancelCloseButton)
    }

    contentItem: ColumnLayout {
        spacing: UuTheme.spaceMd

        Text {
            Layout.fillWidth: true
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            lineHeight: 1.45
            wrapMode: Text.Wrap
            text: qsTranslate("main", "Do you want to minimize Moonlight to the system tray or exit the application?")
        }

        CheckBox {
            id: rememberCloseAction
            objectName: "rememberCloseAction"
            Layout.fillWidth: true
            text: qsTranslate("main", "Remember my choice")
            font.family: UuTheme.fontFamilySans
            font.pixelSize: 13
            padding: 0
            spacing: 8
            hoverEnabled: true

            readonly property Item __focusFrameTarget: null

            function commitPointerToggle() {
                if (!rememberCloseAction.enabled) {
                    return
                }
                var previousChecked = rememberCloseAction.checked
                rememberCloseAction.toggle()
                if (rememberCloseAction.checked !== previousChecked) {
                    rememberCloseAction.toggled()
                }
                rememberCloseAction.clicked()
            }

            indicator: Rectangle {
                implicitWidth: 18
                implicitHeight: 18
                x: rememberCloseAction.leftPadding
                y: rememberCloseAction.topPadding + (rememberCloseAction.availableHeight - height) / 2
                radius: UuTheme.radiusSm
                color: rememberCloseAction.checked ? UuTheme.accentPrimary : UuTheme.bgCard
                border.width: rememberCloseAction.visualFocus ? 2 : 1
                border.color: !rememberCloseAction.enabled
                              ? UuTheme.borderDivider
                              : (rememberCloseAction.checked || rememberCloseAction.hovered || rememberCloseAction.visualFocus
                                 ? UuTheme.accentPrimary
                                 : UuTheme.borderControl)

                // 键盘/手柄外围焦点框
                Rectangle {
                    visible: rememberCloseAction.visualFocus && rememberCloseAction.checked
                    anchors.fill: parent
                    anchors.margins: -3
                    radius: UuTheme.radiusSm + 2
                    color: "transparent"
                    border.width: 2
                    border.color: UuTheme.focusRingColor
                }

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -6
                    enabled: rememberCloseAction.enabled
                    acceptedButtons: Qt.LeftButton
                    cursorShape: Qt.PointingHandCursor
                    onPressed: rememberCloseAction.forceActiveFocus(Qt.MouseFocusReason)
                    onClicked: rememberCloseAction.commitPointerToggle()
                }

                Item {
                    anchors.fill: parent
                    opacity: rememberCloseAction.checked ? 1 : 0

                    Rectangle {
                        x: parent.width * 0.24
                        y: parent.height * 0.50
                        width: parent.width * 0.28
                        height: 2
                        radius: 1
                        color: UuTheme.textOnAccent
                        transformOrigin: Item.Left
                        rotation: 45
                    }

                    Rectangle {
                        x: parent.width * 0.36
                        y: parent.height * 0.68
                        width: parent.width * 0.48
                        height: 2
                        radius: 1
                        color: UuTheme.textOnAccent
                        transformOrigin: Item.Left
                        rotation: -50
                    }
                }
            }

            contentItem: Text {
                leftPadding: rememberCloseAction.indicator.width + rememberCloseAction.spacing
                text: rememberCloseAction.text
                font: rememberCloseAction.font
                color: rememberCloseAction.enabled ? UuTheme.textSecondary : UuTheme.textDisabled
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
            }

            Keys.onReturnPressed: commitPointerToggle()
            Keys.onEnterPressed: commitPointerToggle()
            Keys.onDownPressed: dialog.focusAction(dialog.lastFocusedAction)
        }
    }

    footer: DialogButtonBox {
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

        Button {
            id: cancelCloseButton
            objectName: "cancelCloseButton"

            readonly property Item __focusFrameTarget: null

            text: qsTranslate("main", "Cancel")
            implicitWidth: Math.max(82, cancelLabel.implicitWidth + 28)
            implicitHeight: UuTheme.dialogButtonHeight
            leftInset: 0
            topInset: 0
            rightInset: 0
            bottomInset: 0
            padding: 0
            spacing: 0
            hoverEnabled: true

            HoverHandler {
                cursorShape: Qt.PointingHandCursor
            }

            contentItem: Text {
                id: cancelLabel
                text: cancelCloseButton.text
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
                color: UuTheme.textPrimary
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            background: Rectangle {
                radius: UuTheme.radiusSm
                color: UuTheme.secondaryButtonBg(cancelCloseButton.enabled, cancelCloseButton.down, cancelCloseButton.hovered)
                border.width: cancelCloseButton.visualFocus ? 2 : 1
                border.color: cancelCloseButton.visualFocus ? UuTheme.focusRingColor : UuTheme.borderControl
            }

            onActiveFocusChanged: if (activeFocus) dialog.lastFocusedAction = cancelCloseButton
            Keys.onLeftPressed: dialog.focusAction(exitCloseButton)
            Keys.onRightPressed: dialog.focusAction(minimizeCloseButton)
            Keys.onUpPressed: rememberCloseAction.forceActiveFocus(Qt.TabFocusReason)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: dialog.close()
        }

        Button {
            id: minimizeCloseButton
            objectName: "minimizeCloseButton"

            readonly property Item __focusFrameTarget: null

            text: qsTranslate("main", "Minimize to tray")
            implicitWidth: Math.max(116, minimizeLabel.implicitWidth + 28)
            implicitHeight: UuTheme.dialogButtonHeight
            leftInset: 0
            topInset: 0
            rightInset: 0
            bottomInset: 0
            padding: 0
            spacing: 0
            hoverEnabled: true

            HoverHandler {
                cursorShape: Qt.PointingHandCursor
            }

            contentItem: Text {
                id: minimizeLabel
                text: minimizeCloseButton.text
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
                font.weight: Font.Medium
                color: UuTheme.textOnAccent
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            background: Rectangle {
                radius: UuTheme.radiusSm
                color: UuTheme.dialogPrimaryButtonBg(minimizeCloseButton.enabled, minimizeCloseButton.down, minimizeCloseButton.hovered)
                border.width: minimizeCloseButton.visualFocus ? 2 : 0
                border.color: UuTheme.accentPressed
            }

            onActiveFocusChanged: if (activeFocus) dialog.lastFocusedAction = minimizeCloseButton
            Keys.onLeftPressed: dialog.focusAction(cancelCloseButton)
            Keys.onRightPressed: dialog.focusAction(exitCloseButton)
            Keys.onUpPressed: rememberCloseAction.forceActiveFocus(Qt.TabFocusReason)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: {
                dialog.selectedAction = "minimize"
                dialog.rememberSelection = rememberCloseAction.checked
                dialog.close()
            }
        }

        Button {
            id: exitCloseButton
            objectName: "exitCloseButton"

            readonly property Item __focusFrameTarget: null

            text: qsTranslate("main", "Exit")
            implicitWidth: Math.max(82, exitLabel.implicitWidth + 28)
            implicitHeight: UuTheme.dialogButtonHeight
            leftInset: 0
            topInset: 0
            rightInset: 0
            bottomInset: 0
            padding: 0
            spacing: 0
            hoverEnabled: true

            HoverHandler {
                cursorShape: Qt.PointingHandCursor
            }

            contentItem: Text {
                id: exitLabel
                text: exitCloseButton.text
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
                font.weight: Font.Medium
                color: UuTheme.statusDanger
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            background: Rectangle {
                radius: UuTheme.radiusSm
                color: exitCloseButton.down
                       ? UuTheme.dangerPressedBg
                       : (exitCloseButton.hovered ? UuTheme.dangerHoverBg : UuTheme.bgCard)
                border.width: exitCloseButton.visualFocus ? 2 : 1
                border.color: exitCloseButton.visualFocus ? UuTheme.statusDanger : UuTheme.dangerBorder
            }

            onActiveFocusChanged: if (activeFocus) dialog.lastFocusedAction = exitCloseButton
            Keys.onLeftPressed: dialog.focusAction(minimizeCloseButton)
            Keys.onRightPressed: dialog.focusAction(cancelCloseButton)
            Keys.onUpPressed: rememberCloseAction.forceActiveFocus(Qt.TabFocusReason)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: {
                dialog.selectedAction = "exit"
                dialog.rememberSelection = rememberCloseAction.checked
                dialog.close()
            }
        }
    }
}
