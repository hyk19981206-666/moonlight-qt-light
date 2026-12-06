pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import "../theme"

// 设置页顶部导航：标题 + 四标签（常规/安全/键盘/网络，蓝短下划线）+ 可选 Ctrl+K 搜索过滤栏
Item {
    id: root

    property string pageTitle: "设置"
    property var tabs: ["常规", "安全", "键盘", "网络"]
    property int currentIndex: 0
    property bool showSearchBar: true
    property string searchText: ""
    property string searchPlaceholder: "搜索设置 (Ctrl+K)"

    signal tabSelected(int index)

    function openSearch() {
        searchInput.forceActiveFocus()
    }

    function clearSearch() {
        searchInput.text = ""
        root.searchText = ""
    }

    implicitHeight: headerCol.implicitHeight
    height: implicitHeight
    width: parent ? parent.width : 600

    ColumnLayout {
        id: headerCol
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: UuTheme.spaceLg

        // 标题 + 右侧搜索栏
        RowLayout {
            Layout.fillWidth: true
            spacing: UuTheme.spaceMd

            Text {
                Layout.fillWidth: true
                text: root.pageTitle
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilySans
                font.pixelSize: UuTheme.fontSizePageTitle
                font.weight: Font.Bold
                elide: Text.ElideRight
            }

            Rectangle {
                visible: root.showSearchBar
                Layout.preferredWidth: 210
                Layout.preferredHeight: 32
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: searchInput.activeFocus ? 1.5 : 1
                border.color: searchInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 8
                    spacing: 6

                    UuIcon {
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        Layout.alignment: Qt.AlignVCenter
                        source: UuTheme.iconUrl("search")
                        iconSize: 14
                        color: searchInput.activeFocus ? UuTheme.accentPrimary : UuTheme.textMuted
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.right: parent.right
                            visible: searchInput.text === "" && !searchInput.activeFocus
                            text: root.searchPlaceholder
                            color: UuTheme.textMuted
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                            elide: Text.ElideRight
                        }

                        TextInput {
                            id: searchInput
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.right: parent.right
                            text: root.searchText
                            color: UuTheme.textPrimary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                            clip: true
                            selectByMouse: true
                            onTextChanged: {
                                if (root.searchText !== text) {
                                    root.searchText = text
                                }
                            }
                            Keys.onEscapePressed: {
                                text = ""
                                focus = false
                            }
                        }
                    }

                    Rectangle {
                        visible: searchInput.text !== ""
                        Layout.preferredWidth: 18
                        Layout.preferredHeight: 18
                        Layout.alignment: Qt.AlignVCenter
                        radius: 9
                        color: clearMouse.containsMouse ? UuTheme.surfaceHover : "transparent"

                        UuIcon {
                            anchors.centerIn: parent
                            source: UuTheme.iconUrl("window-close")
                            iconSize: 11
                            color: UuTheme.textMuted
                        }

                        MouseArea {
                            id: clearMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.clearSearch()
                        }
                    }
                }
            }
        }

        // 四标签栏（常规 / 安全 / 键盘 / 网络）
        Row {
            id: tabRow
            Layout.preferredHeight: UuTheme.tabBarHeight
            spacing: 28

            Repeater {
                model: root.tabs

                Item {
                    id: tabItem
                    required property int index
                    required property var modelData

                    readonly property bool isCurrent: root.currentIndex === index

                    width: Math.max(36, tabText.implicitWidth + 4)
                    height: UuTheme.tabBarHeight

                    Text {
                        id: tabText
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.top: parent.top
                        anchors.topMargin: 4
                        text: String(tabItem.modelData)
                        color: tabItem.isCurrent
                               ? UuTheme.textPrimary
                               : (tabMouse.containsMouse ? UuTheme.textPrimary : UuTheme.textSecondary)
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: 15
                        font.weight: tabItem.isCurrent ? Font.Medium : Font.Normal
                    }

                    // 选中态底部蓝色短下划线 (20x2 dp)
                    Rectangle {
                        visible: tabItem.isCurrent
                        width: UuTheme.tabUnderlineWidth
                        height: UuTheme.tabUnderlineHeight
                        radius: UuTheme.tabUnderlineHeight / 2
                        color: UuTheme.accentPrimary
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 2
                    }

                    MouseArea {
                        id: tabMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.currentIndex = tabItem.index
                            root.tabSelected(tabItem.index)
                        }
                    }
                }
            }
        }
    }
}
