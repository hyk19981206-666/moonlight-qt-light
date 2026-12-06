pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import "../theme"

// 「更多工具」弹窗（496×600 dp 浅色卡片 + 前 4 项工具栏高亮底色 + 拖拽调整顺序）
Popup {
    id: root

    // 每项结构: { id: string, label: string, icon: string, enabled?: bool }
    property var toolsModel: []
    property string dialogTitle: "更多工具"
    property int toolbarSlotCount: 4

    readonly property bool editing: _editing
    readonly property bool hasOrderChanges: _computeOrderChanged(_slotOrder, _initialEditOrder)
    readonly property var currentWorkingOrder: _slotOrder.slice()

    signal toolTriggered(string toolId)
    signal orderSaved(var newOrder)

    // 内部稳定渲染集与实时槽位序列（拖拽期间不销毁 delegate，避免 MouseArea 丢抓）
    property var _displayItems: []
    property var _slotOrder: []
    property var _initialEditOrder: []
    property bool _editing: false
    property bool _animatePositions: false
    property string _activeDragId: ""

    readonly property int _rowHeight: 56
    readonly property int _rowSpacing: 4
    readonly property int _rowStride: _rowHeight + _rowSpacing

    function _extractNormalizedItems(sourceList) {
        var normalized = []
        if (!sourceList || sourceList.length === undefined) {
            return normalized
        }
        var seen = ({})
        for (var i = 0; i < sourceList.length; ++i) {
            var entry = sourceList[i]
            if (!entry || !entry.id) {
                continue
            }
            var itemId = String(entry.id)
            if (seen[itemId]) {
                continue
            }
            seen[itemId] = true
            normalized.push({
                id: itemId,
                label: entry.label !== undefined ? String(entry.label) : itemId,
                icon: entry.icon !== undefined ? String(entry.icon) : "",
                enabled: entry.enabled === undefined ? true : Boolean(entry.enabled)
            })
        }
        return normalized
    }

    function _syncFromToolsModel() {
        var items = _extractNormalizedItems(root.toolsModel)
        var order = []
        for (var i = 0; i < items.length; ++i) {
            order.push(items[i].id)
        }
        _animatePositions = false
        _activeDragId = ""
        _displayItems = items
        _slotOrder = order
        if (!_editing) {
            _initialEditOrder = order.slice()
        }
    }

    function _computeOrderChanged(currentList, baselineList) {
        if (!_editing) {
            return false
        }
        if (!currentList || !baselineList || currentList.length !== baselineList.length) {
            return false
        }
        for (var i = 0; i < currentList.length; ++i) {
            if (currentList[i] !== baselineList[i]) {
                return true
            }
        }
        return false
    }

    function indexOfSlot(toolId) {
        for (var i = 0; i < _slotOrder.length; ++i) {
            if (_slotOrder[i] === toolId) {
                return i
            }
        }
        return -1
    }

    function slotY(slotIdx) {
        return Math.max(0, slotIdx) * _rowStride
    }

    function _moveToolToSlot(toolId, targetSlot) {
        var fromIdx = indexOfSlot(toolId)
        if (fromIdx < 0) {
            return
        }
        var clamped = Math.max(0, Math.min(_slotOrder.length - 1, targetSlot))
        if (clamped === fromIdx) {
            return
        }
        var next = _slotOrder.slice()
        next.splice(fromIdx, 1)
        next.splice(clamped, 0, toolId)
        _animatePositions = true
        _slotOrder = next
    }

    function enterEditMode() {
        if (_editing) {
            return
        }
        _initialEditOrder = _slotOrder.slice()
        _activeDragId = ""
        _animatePositions = true
        _editing = true
    }

    function cancelEditMode() {
        if (!_editing) {
            return
        }
        _activeDragId = ""
        _animatePositions = true
        _slotOrder = _initialEditOrder.slice()
        _editing = false
    }

    function saveEditMode() {
        if (!_editing || !hasOrderChanges) {
            return
        }
        var saved = _slotOrder.slice()
        _activeDragId = ""
        _initialEditOrder = saved.slice()
        _editing = false
        root.orderSaved(saved)
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(496, Overlay.overlay ? Math.max(340, Overlay.overlay.width - 32) : 496)
    height: Math.min(600, Overlay.overlay ? Math.max(380, Overlay.overlay.height - 32) : 600)
    padding: 0
    leftInset: 0
    topInset: 0
    rightInset: 0
    bottomInset: 0
    closePolicy: Popup.CloseOnEscape

    Component.onCompleted: _syncFromToolsModel()

    onToolsModelChanged: {
        if (!_editing) {
            _syncFromToolsModel()
        }
    }

    onAboutToShow: {
        _editing = false
        _activeDragId = ""
        _syncFromToolsModel()
        listFlickable.contentY = 0
    }

    onClosed: {
        if (_editing) {
            cancelEditMode()
        }
        _activeDragId = ""
    }

    Overlay.modal: Rectangle {
        color: UuTheme.bgModalBackdrop
    }

    background: Item {
        objectName: "moreToolsCard"

        // 轻量多层柔和投影，避免高 DPI 下 MultiEffect 裁剪误差
        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: -10
            anchors.rightMargin: -10
            anchors.topMargin: -4
            anchors.bottomMargin: -14
            radius: UuTheme.radiusMd + 8
            color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.04)
        }
        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: -5
            anchors.rightMargin: -5
            anchors.topMargin: -2
            anchors.bottomMargin: -7
            radius: UuTheme.radiusMd + 4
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

    contentItem: ColumnLayout {
        spacing: 0

        // 头部：左上 20px Bold「更多工具」+ 右上白底描边「调整顺序」（编辑态隐藏）
        Item {
            id: headerBar
            Layout.fillWidth: true
            Layout.preferredHeight: 62

            Text {
                id: titleLabel
                anchors.left: parent.left
                anchors.leftMargin: 24
                anchors.right: editOrderBtn.visible ? editOrderBtn.left : parent.right
                anchors.rightMargin: 16
                anchors.verticalCenter: parent.verticalCenter
                text: root.dialogTitle
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: 20
                font.weight: Font.Bold
                elide: Text.ElideRight
            }

            Rectangle {
                id: editOrderBtn
                objectName: "editOrderButton"
                visible: !root.editing
                anchors.right: parent.right
                anchors.rightMargin: 24
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(82, editOrderText.implicitWidth + 24)
                height: 30
                radius: UuTheme.radiusSm
                color: UuTheme.secondaryButtonBg(true, editOrderMouse.pressed, editOrderMouse.containsMouse)
                border.width: 1
                border.color: UuTheme.borderControl

                Text {
                    id: editOrderText
                    anchors.centerIn: parent
                    text: "调整顺序"
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: 13
                    font.weight: Font.Normal
                }

                MouseArea {
                    id: editOrderMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.enterEditMode()
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: 1
                anchors.rightMargin: 1
                height: 1
                color: UuTheme.borderDivider
            }
        }

        // 主体工具列表区（左右内边距 24 dp，行尺寸 448×56 dp）
        Item {
            id: listWrapper
            Layout.fillWidth: true
            Layout.fillHeight: true

            Flickable {
                id: listFlickable
                objectName: "toolsFlickable"
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                anchors.topMargin: 10
                anchors.bottomMargin: 4
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: root._activeDragId === ""
                contentWidth: width
                contentHeight: Math.max(height, listContent.implicitHeight)
                ScrollBar.vertical: listScrollBar

                Item {
                    id: listContent
                    objectName: "toolsListContent"
                    width: listFlickable.width
                    implicitHeight: root._displayItems.length > 0
                                    ? (root._displayItems.length * root._rowStride - root._rowSpacing)
                                    : 0
                    height: Math.max(listFlickable.height, implicitHeight)

                    Repeater {
                        id: toolsRepeater
                        model: root._displayItems

                        delegate: Item {
                            id: rowItem

                            required property var modelData
                            required property int index

                            readonly property string toolId: String(modelData.id)
                            readonly property bool rowEnabled: modelData.enabled !== false
                            readonly property int currentSlotIndex: root.indexOfSlot(toolId)
                            readonly property bool isToolbarSlot: currentSlotIndex >= 0 && currentSlotIndex < root.toolbarSlotCount
                            readonly property bool isDragging: root._activeDragId === toolId

                            property real dragStartContentY: 0
                            property real dragStartRowY: 0
                            property real dragLiveY: 0

                            objectName: "toolRow_" + toolId
                            x: 0
                            y: isDragging ? dragLiveY : root.slotY(currentSlotIndex)
                            width: listContent.width
                            height: root._rowHeight
                            z: isDragging ? 100 : (rowMouse.pressed ? 2 : 1)

                            Behavior on y {
                                enabled: !rowItem.isDragging && root._animatePositions
                                NumberAnimation {
                                    duration: 150
                                    easing.type: Easing.OutCubic
                                }
                            }

                            // 拖拽时的轻投影抬升效果
                            Rectangle {
                                visible: rowItem.isDragging
                                anchors.fill: rowSurface
                                anchors.leftMargin: -4
                                anchors.rightMargin: -4
                                anchors.topMargin: -1
                                anchors.bottomMargin: -6
                                radius: UuTheme.radiusSm + 3
                                color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.08)
                            }
                            Rectangle {
                                visible: rowItem.isDragging
                                anchors.fill: rowSurface
                                anchors.leftMargin: -2
                                anchors.rightMargin: -2
                                anchors.topMargin: 0
                                anchors.bottomMargin: -3
                                radius: UuTheme.radiusSm + 1
                                color: UuTheme.withAlpha(UuTheme.shadowMenuColor, 0.08)
                            }

                            Rectangle {
                                id: rowSurface
                                objectName: "toolRowSurface_" + rowItem.toolId
                                anchors.fill: parent
                                radius: UuTheme.radiusSm
                                color: {
                                    var baseColor = rowItem.isToolbarSlot
                                                    ? UuTheme.bgMoreToolsActiveRow
                                                    : UuTheme.bgCard
                                    if (rowItem.isDragging) {
                                        return rowItem.isToolbarSlot ? "#E8F0F6" : "#FAFBFD"
                                    }
                                    if (!root.editing && rowItem.rowEnabled) {
                                        if (rowMouse.pressed) {
                                            return rowItem.isToolbarSlot ? "#E1EBF2" : UuTheme.surfacePressed
                                        }
                                        if (rowMouse.containsMouse) {
                                            return rowItem.isToolbarSlot ? "#E8F0F5" : UuTheme.bgDropdownHover
                                        }
                                    }
                                    return baseColor
                                }
                                border.width: 1
                                border.color: {
                                    if (rowItem.isDragging) {
                                        return UuTheme.withAlpha(UuTheme.accentPrimaryDialog, 0.65)
                                    }
                                    if (!rowItem.rowEnabled && !rowItem.isToolbarSlot) {
                                        return "#EAECEF"
                                    }
                                    return UuTheme.borderMoreToolsRow
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: root.editing ? 16 : 18
                                    anchors.rightMargin: 16
                                    spacing: 14

                                    // 拖拽手柄（编辑态显示，含禁用项同样深色可识别并可拖动）
                                    Item {
                                        id: handleBox
                                        objectName: "dragHandle_" + rowItem.toolId
                                        visible: root.editing
                                        Layout.preferredWidth: 16
                                        Layout.preferredHeight: 16
                                        Layout.alignment: Qt.AlignVCenter

                                        UuIcon {
                                            anchors.centerIn: parent
                                            source: UuTheme.iconUrl("drag-handle")
                                            iconSize: 16
                                            color: UuTheme.textPrimary
                                        }
                                    }

                                    // 工具图标
                                    UuIcon {
                                        Layout.alignment: Qt.AlignVCenter
                                        source: rowItem.modelData.icon !== "" ? UuTheme.iconUrl(String(rowItem.modelData.icon)) : ""
                                        iconSize: 20
                                        color: rowItem.rowEnabled ? UuTheme.textPrimary : UuTheme.textDisabled
                                    }

                                    // 工具名称
                                    Text {
                                        Layout.fillWidth: true
                                        Layout.alignment: Qt.AlignVCenter
                                        text: String(rowItem.modelData.label)
                                        color: rowItem.rowEnabled ? UuTheme.textPrimary : UuTheme.textDisabled
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: 14
                                        font.weight: Font.Normal
                                        elide: Text.ElideRight
                                    }

                                    // 右侧指示箭头
                                    UuIcon {
                                        Layout.alignment: Qt.AlignVCenter
                                        source: UuTheme.iconUrl("chevron-right")
                                        iconSize: 14
                                        color: rowItem.rowEnabled ? UuTheme.textSecondary : UuTheme.textDisabled
                                    }
                                }
                            }

                            MouseArea {
                                id: rowMouse
                                objectName: "toolRowMouse_" + rowItem.toolId
                                anchors.fill: parent
                                hoverEnabled: true
                                preventStealing: root.editing
                                enabled: root.editing || rowItem.rowEnabled
                                cursorShape: root.editing
                                             ? (rowItem.isDragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
                                             : (rowItem.rowEnabled ? Qt.PointingHandCursor : Qt.ArrowCursor)

                                onPressed: function(mouse) {
                                    if (!root.editing) {
                                        return
                                    }
                                    var pt = rowMouse.mapToItem(listContent, mouse.x, mouse.y)
                                    rowItem.dragStartContentY = pt.y
                                    rowItem.dragStartRowY = root.slotY(rowItem.currentSlotIndex)
                                    rowItem.dragLiveY = rowItem.dragStartRowY
                                    root._activeDragId = rowItem.toolId
                                }

                                onPositionChanged: function(mouse) {
                                    if (!root.editing || !rowItem.isDragging) {
                                        return
                                    }
                                    var pt = rowMouse.mapToItem(listContent, mouse.x, mouse.y)
                                    var deltaY = pt.y - rowItem.dragStartContentY
                                    var maxRowY = Math.max(0, (root._slotOrder.length - 1) * root._rowStride)
                                    var nextY = Math.max(0, Math.min(maxRowY, rowItem.dragStartRowY + deltaY))
                                    rowItem.dragLiveY = nextY

                                    var centerY = nextY + root._rowHeight / 2.0
                                    var targetSlot = Math.floor(centerY / root._rowStride)
                                    targetSlot = Math.max(0, Math.min(root._slotOrder.length - 1, targetSlot))
                                    if (targetSlot !== rowItem.currentSlotIndex) {
                                        root._moveToolToSlot(rowItem.toolId, targetSlot)
                                    }
                                }

                                onReleased: function(mouse) {
                                    if (root.editing && rowItem.isDragging) {
                                        root._animatePositions = true
                                        root._activeDragId = ""
                                    }
                                }

                                onClicked: {
                                    if (!root.editing && rowItem.rowEnabled) {
                                        root.toolTriggered(rowItem.toolId)
                                        root.close()
                                    }
                                }

                                onCanceled: {
                                    if (rowItem.isDragging) {
                                        root._animatePositions = true
                                        root._activeDragId = ""
                                    }
                                }
                            }
                        }
                    }
                }
            }

            ScrollBar {
                id: listScrollBar
                anchors.top: listFlickable.top
                anchors.bottom: listFlickable.bottom
                anchors.right: parent.right
                anchors.rightMargin: 6
                width: 6
                policy: listFlickable.contentHeight > listFlickable.height + 1
                        ? ScrollBar.AsNeeded
                        : ScrollBar.AlwaysOff
                contentItem: Rectangle {
                    implicitWidth: 4
                    radius: 2
                    color: UuTheme.withAlpha(UuTheme.textMuted, 0.38)
                }
                background: Item {}
            }
        }

        // 底部操作栏：高 64 dp，浅底 #F7FBFC + 顶 1 px 分割线
        Item {
            id: footerBar
            objectName: "moreToolsFooter"
            Layout.fillWidth: true
            Layout.preferredHeight: 64

            // 底部浅色背景与底部圆角贴合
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

            // 普通态：右侧 220×34 dp 白底描边「关闭」
            Rectangle {
                id: closeDialogBtn
                objectName: "closeDialogButton"
                visible: !root.editing
                anchors.right: parent.right
                anchors.rightMargin: 24
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(220, Math.max(120, Math.floor((parent.width - 60) / 2)))
                height: UuTheme.dialogButtonHeight
                radius: UuTheme.radiusSm
                color: UuTheme.secondaryButtonBg(true, closeDialogMouse.pressed, closeDialogMouse.containsMouse)
                border.width: 1
                border.color: UuTheme.borderControl

                Text {
                    anchors.centerIn: parent
                    text: "关闭"
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: 13
                    font.weight: Font.Normal
                }

                MouseArea {
                    id: closeDialogMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.close()
                }
            }

            // 编辑态：左「保存」（未改禁用灰 #C8CFD6，变更后主蓝 #3A7BFB）+ 右「取消」（白底描边）
            RowLayout {
                visible: root.editing
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                spacing: 12

                Rectangle {
                    id: saveOrderBtn
                    objectName: "saveOrderButton"
                    Layout.fillWidth: true
                    Layout.preferredHeight: UuTheme.dialogButtonHeight
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: UuTheme.dialogPrimaryButtonBg(
                               root.hasOrderChanges,
                               saveOrderMouse.pressed,
                               saveOrderMouse.containsMouse)

                    Text {
                        anchors.centerIn: parent
                        text: "保存"
                        color: UuTheme.textOnAccent
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }

                    MouseArea {
                        id: saveOrderMouse
                        anchors.fill: parent
                        enabled: root.hasOrderChanges
                        hoverEnabled: true
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: root.saveEditMode()
                    }
                }

                Rectangle {
                    id: cancelOrderBtn
                    objectName: "cancelOrderButton"
                    Layout.fillWidth: true
                    Layout.preferredHeight: UuTheme.dialogButtonHeight
                    Layout.alignment: Qt.AlignVCenter
                    radius: UuTheme.radiusSm
                    color: UuTheme.secondaryButtonBg(
                               true,
                               cancelOrderMouse.pressed,
                               cancelOrderMouse.containsMouse)
                    border.width: 1
                    border.color: UuTheme.borderControl

                    Text {
                        anchors.centerIn: parent
                        text: "取消"
                        color: UuTheme.textPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 13
                        font.weight: Font.Normal
                    }

                    MouseArea {
                        id: cancelOrderMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.cancelEditMode()
                    }
                }
            }
        }
    }
}
