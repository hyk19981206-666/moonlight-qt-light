pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts

import "theme"

NavigableDialog {
    id: dialog

    property alias text: dialogLabel.dialogText
    property alias showSpinner: dialogSpinner.visible
    property alias imageSrc: dialogImage.source

    property string helpText
    property string helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Troubleshooting"
    property string helpTextSeparator: " "

    readonly property color resolvedIconColor: {
        var src = dialogImage.source.toString().toLowerCase()
        if (src.indexOf("error") !== -1) {
            return UuTheme.statusDanger
        }
        if (src.indexOf("warning") !== -1) {
            return UuTheme.statusWarning
        }
        if (src.indexOf("check") !== -1) {
            return UuTheme.statusSuccess
        }
        return UuTheme.accentPrimary
    }

    onOpened: {
        // Focus a safe default so a single gamepad A press (Return) can't
        // confirm a destructive action: DialogButtonBox orders buttons per
        // platform layout (affirmative leftmost on Windows, rightmost on
        // macOS), so target an explicit No/Cancel by role, not by position.
        if (dialogButtonBox.count > 0) {
            var safeIndex = dialogButtonBox.count - 1
            for (var i = 0; i < dialogButtonBox.count; i++) {
                var btn = dialogButtonBox.itemAt(i)
                if (btn) {
                    var role = btn.DialogButtonBox.buttonRole
                    if (role === DialogButtonBox.NoRole || role === DialogButtonBox.RejectRole) {
                        safeIndex = i
                    }
                }
            }
            var targetBtn = dialogButtonBox.itemAt(safeIndex)
            if (targetBtn) {
                targetBtn.forceActiveFocus(Qt.TabFocusReason)
            }
        }
    }

    contentItem: RowLayout {
        spacing: UuTheme.spaceLg

        Row {
            id: dialogSpinner

            spacing: 6
            visible: false
            Layout.alignment: Qt.AlignVCenter

            Repeater {
                model: 3

                Rectangle {
                    id: spinnerDot
                    required property int index

                    width: 8
                    height: 8
                    radius: 4
                    color: UuTheme.accentPrimary

                    SequentialAnimation on opacity {
                        running: dialogSpinner.visible
                        loops: Animation.Infinite
                        PauseAnimation { duration: spinnerDot.index * 160 }
                        NumberAnimation { to: 1.0; duration: 160 }
                        NumberAnimation { to: 0.25; duration: 160 }
                        PauseAnimation { duration: (2 - spinnerDot.index) * 160 }
                    }
                }
            }
        }

        // 原暗底白色 SVG 图标在浅色白底上必须经 MultiEffect 按语义着色，避免白底白图标
        Item {
            id: iconContainer
            visible: !dialog.showSpinner && dialogImage.source.toString() !== ""
            Layout.preferredWidth: 36
            Layout.preferredHeight: 36
            Layout.alignment: Qt.AlignTop

            Image {
                id: dialogImage
                anchors.fill: parent
                source: (dialog.standardButtons & Dialog.Yes)
                        ? "qrc:/res/baseline-help_outline-24px.svg"
                        : "qrc:/res/baseline-error_outline-24px.svg"
                sourceSize: Qt.size(72, 72)
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
                visible: false
            }

            MultiEffect {
                id: dialogIconEffect
                anchors.fill: dialogImage
                source: dialogImage
                // baseline-*.svg 原图为纯白 (#FFFFFF)，brightness 保持 0.0 才能精确还原目标语义色而不被洗淡
                brightness: 0.0
                colorization: 1.0
                colorizationColor: dialog.resolvedIconColor
                visible: dialogImage.source.toString() !== ""
            }
        }

        Text {
            property string dialogText

            id: dialogLabel
            text: dialogText + ((dialog.helpText && (dialog.standardButtons & Dialog.Help)) ? (dialog.helpTextSeparator + dialog.helpText) : "")
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            lineHeight: 1.4
            wrapMode: Text.Wrap
            elide: Text.ElideRight

            Layout.alignment: Qt.AlignVCenter
            Layout.maximumWidth: 420
            Layout.maximumHeight: 400
        }
    }

    footer: DialogButtonBox {
        id: dialogButtonBox
        visible: count > 0
        standardButtons: dialog.standardButtons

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
            id: msgBtn

            readonly property Item __focusFrameTarget: null
            readonly property bool isPrimaryRole:
                DialogButtonBox.buttonRole === DialogButtonBox.AcceptRole
                || DialogButtonBox.buttonRole === DialogButtonBox.YesRole
                || DialogButtonBox.buttonRole === DialogButtonBox.ApplyRole

            implicitWidth: Math.max(84, msgBtnText.implicitWidth + 32)
            implicitHeight: UuTheme.dialogButtonHeight
            leftInset: 0
            topInset: 0
            rightInset: 0
            bottomInset: 0
            padding: 0
            spacing: 0
            hoverEnabled: true

            HoverHandler {
                cursorShape: msgBtn.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            }

            contentItem: Text {
                id: msgBtnText
                text: msgBtn.text
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
                font.weight: msgBtn.isPrimaryRole ? Font.Medium : Font.Normal
                color: msgBtn.isPrimaryRole
                       ? UuTheme.textOnAccent
                       : (msgBtn.enabled ? UuTheme.textPrimary : UuTheme.textDisabled)
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }

            background: Rectangle {
                radius: UuTheme.radiusSm
                color: msgBtn.isPrimaryRole
                       ? UuTheme.dialogPrimaryButtonBg(msgBtn.enabled, msgBtn.down, msgBtn.hovered)
                       : UuTheme.secondaryButtonBg(msgBtn.enabled, msgBtn.down, msgBtn.hovered)
                border.width: msgBtn.visualFocus ? 2 : (msgBtn.isPrimaryRole ? 0 : 1)
                border.color: msgBtn.visualFocus
                              ? (msgBtn.isPrimaryRole ? UuTheme.accentPressed : UuTheme.focusRingColor)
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
        }

        onHelpRequested: {
            Qt.openUrlExternally(dialog.helpUrl)
            dialog.close()
        }
    }
}
