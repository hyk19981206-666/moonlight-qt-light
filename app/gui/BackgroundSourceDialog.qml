pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import StreamingPreferences 1.0

import "theme"

// 封面/背景图片来源选择弹窗：覆盖 5 种原生背景来源，支持高亮当前来源与取消关闭。
NavigableDialog {
    id: dialog

    signal sourceChosen(int source)

    // 可选：调用方可传入当前生效的 StreamingPreferences.backgroundSource 以便高亮展示
    property int currentSource: -1

    title: qsTr("Choose a background style")
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: Math.max(360, Math.min(480, (Overlay.overlay ? Overlay.overlay.width : 560) - 48))

    readonly property var choices: [
        {
            label: qsTr("Photography"),
            subtitle: qsTr("Curated high-resolution photography wallpapers"),
            source: StreamingPreferences.BGS_PHOTOGRAPHY
        },
        {
            label: qsTr("Anime"),
            subtitle: qsTr("Curated anime illustration wallpapers"),
            source: StreamingPreferences.BGS_ANIME
        },
        {
            label: qsTr("Bing Daily / Custom API"),
            subtitle: qsTr("Fetch Bing daily wallpaper or a custom image API"),
            source: StreamingPreferences.BGS_API
        },
        {
            label: qsTr("Local image"),
            subtitle: qsTr("Use a local image file from this computer"),
            source: StreamingPreferences.BGS_LOCAL
        },
        {
            label: qsTr("No background"),
            subtitle: qsTr("Use the built-in clean gradient cover"),
            source: StreamingPreferences.BGS_NONE
        }
    ]

    function chooseSource(source) {
        sourceChosen(source)
        close()
    }

    function focusChoice(idx) {
        if (idx >= 0 && idx < choiceRepeater.count) {
            var item = choiceRepeater.itemAt(idx)
            if (item) {
                item.forceActiveFocus(Qt.TabFocusReason)
            }
        }
    }

    onOpened: {
        var targetIndex = 0
        for (var i = 0; i < choices.length; i++) {
            if (choices[i].source === currentSource) {
                targetIndex = i
                break
            }
        }
        focusChoice(targetIndex)
    }

    contentItem: ColumnLayout {
        spacing: UuTheme.spaceSm

        Text {
            Layout.fillWidth: true
            Layout.bottomMargin: 4
            text: qsTr("Choose the style of cover background shown on the device page. You can change this at any time in Settings.")
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: 13
            lineHeight: 1.4
            wrapMode: Text.Wrap
        }

        Repeater {
            id: choiceRepeater
            model: dialog.choices

            Button {
                id: choiceBtn
                required property int index
                required property var modelData

                readonly property Item __focusFrameTarget: null
                readonly property bool isCurrent: modelData.source === dialog.currentSource

                Layout.fillWidth: true
                Layout.preferredHeight: 54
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

                background: Rectangle {
                    radius: UuTheme.radiusDropdown
                    color: {
                        if (choiceBtn.down) {
                            return UuTheme.surfacePressed
                        }
                        if (choiceBtn.isCurrent) {
                            return UuTheme.surfaceSelected
                        }
                        if (choiceBtn.hovered) {
                            return UuTheme.surfaceHover
                        }
                        return UuTheme.bgCard
                    }
                    border.width: choiceBtn.visualFocus ? 2 : 1
                    border.color: (choiceBtn.visualFocus || choiceBtn.isCurrent)
                                  ? UuTheme.accentPrimary
                                  : UuTheme.borderMoreToolsRow

                    Rectangle {
                        anchors.left: parent.left
                        anchors.leftMargin: 5
                        anchors.verticalCenter: parent.verticalCenter
                        width: UuTheme.dropdownIndicatorWidth
                        height: 20
                        radius: 1.5
                        color: UuTheme.accentPrimary
                        visible: choiceBtn.isCurrent
                    }
                }

                contentItem: RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: choiceBtn.isCurrent ? 16 : 14
                    anchors.rightMargin: 14
                    spacing: UuTheme.spaceSm

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            text: choiceBtn.modelData.label
                            color: choiceBtn.isCurrent ? UuTheme.accentPrimary : UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeBody
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: choiceBtn.modelData.subtitle
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                            elide: Text.ElideRight
                        }
                    }

                    Text {
                        text: choiceBtn.isCurrent ? qsTr("Current") : "›"
                        color: choiceBtn.isCurrent ? UuTheme.accentPrimary : UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: choiceBtn.isCurrent ? UuTheme.fontSizeCaption : 18
                        font.weight: choiceBtn.isCurrent ? Font.Medium : Font.Normal
                    }
                }

                onClicked: dialog.chooseSource(modelData.source)
                Keys.onReturnPressed: dialog.chooseSource(modelData.source)
                Keys.onEnterPressed: dialog.chooseSource(modelData.source)
                Keys.onUpPressed: {
                    if (index > 0) {
                        dialog.focusChoice(index - 1)
                    }
                }
                Keys.onDownPressed: {
                    if (index + 1 < choiceRepeater.count) {
                        dialog.focusChoice(index + 1)
                    } else {
                        cancelButton.forceActiveFocus(Qt.TabFocusReason)
                    }
                }
            }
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
            id: cancelButton

            readonly property Item __focusFrameTarget: null

            text: qsTr("Cancel")
            implicitWidth: Math.max(88, cancelBtnText.implicitWidth + 32)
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
                id: cancelBtnText
                text: cancelButton.text
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 13
                color: UuTheme.textPrimary
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            background: Rectangle {
                radius: UuTheme.radiusSm
                color: UuTheme.secondaryButtonBg(cancelButton.enabled, cancelButton.down, cancelButton.hovered)
                border.width: cancelButton.visualFocus ? 2 : 1
                border.color: cancelButton.visualFocus ? UuTheme.focusRingColor : UuTheme.borderControl
            }

            Keys.onUpPressed: dialog.focusChoice(choiceRepeater.count - 1)
            Keys.onReturnPressed: dialog.close()
            Keys.onEnterPressed: dialog.close()
            onClicked: dialog.close()
        }
    }
}
