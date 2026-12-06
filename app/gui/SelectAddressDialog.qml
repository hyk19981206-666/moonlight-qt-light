import QtQuick
import QtQuick.Controls

import "theme"

// 连接 IP 选择框。UuMainWorkspace / PcView / AppView 共用同一弹窗，
// 完整保留 addresses / promptText / addressSelected / activeIndex / currentAddress / hasAutoEntry API。
NavigableDialog {
    id: control

    // 条目数组。约定每项含 address / port / display / type / isActive；
    // isTested 缺省视为已验证，isAuto 标记「自动选择」这种没有具体地址的伪条目。
    property var addresses: []

    // 列表上方那句提示，调用方自己填（需带主机名）
    property string promptText: ""

    signal addressSelected(var address)

    // 打开时预选哪一项：model 已经用 isActive 标好了当前生效的条目
    readonly property int activeIndex: {
        for (var i = 0; i < addresses.length; i++) {
            if (addresses[i].isActive) {
                return i
            }
        }
        return 0
    }

    readonly property var currentAddress:
        addressCombo.currentIndex >= 0 && addressCombo.currentIndex < addresses.length
            ? addresses[addressCombo.currentIndex]
            : null

    readonly property bool hasAutoEntry: {
        for (var i = 0; i < addresses.length; i++) {
            if (addresses[i].isAuto) {
                return true
            }
        }
        return false
    }

    title: qsTr("Select Connection IP")
    standardButtons: DialogButtonBox.Ok | DialogButtonBox.Cancel
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    width: Math.max(360, Math.min(500, parent ? parent.width - 80 : 460))

    onOpened: {
        addressCombo.currentIndex = activeIndex

        // 地址下拉是内容区唯一可聚焦控件，方向键下移直达确认按钮
        addressCombo.navDownItem = standardButton(DialogButtonBox.Ok)
        addressCombo.forceActiveFocus(Qt.TabFocusReason)
    }

    onAccepted: {
        if (control.currentAddress) {
            control.addressSelected(control.currentAddress)
        }
    }

    contentItem: Column {
        spacing: UuTheme.spaceMd

        Text {
            width: parent.width
            text: control.promptText
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            font.weight: Font.Medium
            wrapMode: Text.Wrap
        }

        AutoResizingComboBox {
            id: addressCombo
            objectName: "addressCombo"
            width: parent.width
            maximumWidth: parent.width
            popup.width: width
            model: control.addresses
            textRole: "display"
        }

        // 地址类型信息条
        Text {
            width: parent.width
            visible: control.currentAddress !== null
            text: control.currentAddress ? qsTr("Type: %1").arg(control.currentAddress.type) : ""
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilyMono
            font.pixelSize: UuTheme.fontSizeCaption
            wrapMode: Text.Wrap
        }

        // 未经轮询验证地址告警
        Rectangle {
            width: parent.width
            visible: control.currentAddress !== null
                     && !control.currentAddress.isAuto
                     && control.currentAddress.isTested === false
            height: visible ? unverifiedText.implicitHeight + 16 : 0
            radius: UuTheme.radiusSm
            color: UuTheme.dangerBg
            border.width: 1
            border.color: UuTheme.dangerBorder

            Text {
                id: unverifiedText
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: 10
                    rightMargin: 10
                }
                text: qsTr("Warning: This address has not been verified by polling yet.")
                color: UuTheme.statusDanger
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizeCaption
                wrapMode: Text.Wrap
            }
        }

        Text {
            width: parent.width
            visible: control.hasAutoEntry
            text: qsTr("\"Auto\" uses the default address selection with automatic fallback. Selecting a specific IP will pin the connection to that address.")
            color: UuTheme.textMuted
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
            lineHeight: 1.4
            wrapMode: Text.Wrap
        }
    }
}
