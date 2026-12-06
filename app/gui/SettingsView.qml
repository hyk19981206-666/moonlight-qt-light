pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import StreamingPreferences 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0

import "theme"
import "uu"

// 固定四标签设置页（常规 / 安全 / 键盘 / 网络）+ Ctrl+K 跨标签全量搜索 + 独立滚动白卡
FocusScope {
    id: settingsPage

    property bool pollingActive: false
    property bool trayIntegrationAvailable: true
    property int currentTab: 0 // 0=常规, 1=安全, 2=键盘, 3=网络
    property var searchIndex: []
    property var searchResults: []

    readonly property var tabLabels: ["常规", "安全", "键盘", "网络"]

    signal languageChanged()
    signal openBackgroundSourceDialogRequested()
    signal refreshBackgroundRequested()

    function setTabIndex(idx) {
        if (idx >= 0 && idx < tabLabels.length) {
            currentTab = idx
            settingsTabs.currentIndex = idx
            settingsFlick.contentY = 0
        }
    }

    function openSearch() {
        settingsTabs.openSearch()
    }

    function clearSearch() {
        settingsTabs.clearSearch()
    }

    function fuzzyMatch(query, text) {
        var q = query.toLocaleLowerCase()
        var t = text.toLocaleLowerCase()
        if (t.indexOf(q) >= 0) {
            return true
        }
        var c = 0
        for (var i = 0; i < t.length && c < q.length; ++i) {
            if (t[i] === q[c]) {
                ++c
            }
        }
        return c === q.length
    }

    function rebuildSearchIndex() {
        var entries = []
        function walk(node, tabIdx) {
            if (!node) {
                return
            }
            if (node.title !== undefined && String(node.title) !== "" &&
                    node.objectName !== undefined && String(node.objectName).indexOf("setting_") === 0) {
                entries.push({
                    title: String(node.title),
                    subtitle: node.subtitle !== undefined ? String(node.subtitle) : "",
                    tabIndex: tabIdx,
                    tabLabel: tabLabels[tabIdx],
                    item: node
                })
            }
            if (node.children) {
                for (var i = 0; i < node.children.length; ++i) {
                    walk(node.children[i], tabIdx)
                }
            }
        }
        walk(generalTab, 0)
        walk(securityTab, 1)
        walk(keyboardTab, 2)
        walk(networkTab, 3)
        searchIndex = entries
        updateSearchResults()
    }

    function updateSearchResults() {
        var q = settingsTabs.searchText.trim()
        if (q === "") {
            searchResults = []
            return
        }
        var out = []
        for (var i = 0; i < searchIndex.length && out.length < 24; ++i) {
            var e = searchIndex[i]
            var hay = e.title + " " + e.subtitle + " " + e.tabLabel + " " + (e.item ? e.item.objectName : "")
            if (fuzzyMatch(q, hay)) {
                out.push(e)
            }
        }
        searchResults = out
    }

    function jumpToResult(entry) {
        if (!entry) {
            return
        }
        setTabIndex(entry.tabIndex)
        settingsTabs.clearSearch()
        Qt.callLater(function() {
            if (entry.item && entry.item.visible) {
                var mapped = entry.item.mapToItem(scrollContent, 0, 0)
                var maxY = Math.max(0, settingsFlick.contentHeight - settingsFlick.height)
                settingsFlick.contentY = Math.max(0, Math.min(maxY, mapped.y - 24))
            }
        })
    }

    Connections {
        target: StreamingPreferences
        function onEnableGamepadUiNavigationChanged() {
            if (settingsPage.visible) {
                SdlGamepadKeyNavigation.setUiNavMode(StreamingPreferences.enableGamepadUiNavigation)
            }
        }
    }

    // 手柄 LB/RB 映射为 PageUp/PageDown 切换四标签
    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_PageUp) {
            setTabIndex((currentTab + tabLabels.length - 1) % tabLabels.length)
            event.accepted = true
        } else if (event.key === Qt.Key_PageDown) {
            setTabIndex((currentTab + 1) % tabLabels.length)
            event.accepted = true
        }
    }

    Component.onCompleted: Qt.callLater(rebuildSearchIndex)

    Component.onDestruction: StreamingPreferences.save()

    Rectangle {
        anchors.fill: parent
        color: UuTheme.bgContent
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: UuTheme.contentPaddingX
        anchors.rightMargin: UuTheme.contentPaddingX
        anchors.topMargin: UuTheme.spaceLg
        spacing: UuTheme.spaceMd

        // 顶部固定四标签 + Ctrl+K 搜索框
        UuSettingsTabs {
            id: settingsTabs
            Layout.fillWidth: true
            pageTitle: "设置"
            tabs: settingsPage.tabLabels
            currentIndex: settingsPage.currentTab
            showSearchBar: true
            searchPlaceholder: Qt.platform.os === "osx" ? "搜索全部设置 (Cmd+K)" : "搜索全部设置 (Ctrl+K)"

            onTabSelected: function(idx) {
                settingsPage.currentTab = idx
                settingsFlick.contentY = 0
            }
            onSearchTextChanged: settingsPage.updateSearchResults()
        }

        // 顶部细分割线
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: UuTheme.borderDivider
        }

        // 跨四标签搜索结果弹层面板（有搜索词时显示）
        Rectangle {
            visible: settingsTabs.searchText.trim() !== ""
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(260, searchResultCol.implicitHeight + 16)
            radius: UuTheme.radiusMd
            color: UuTheme.bgCard
            border.width: 1
            border.color: UuTheme.accentPrimary
            clip: true

            Flickable {
                anchors.fill: parent
                anchors.margins: 8
                contentWidth: width
                contentHeight: searchResultCol.implicitHeight
                clip: true

                Column {
                    id: searchResultCol
                    width: parent.width
                    spacing: 4

                    Text {
                        visible: settingsPage.searchResults.length === 0
                        width: parent.width
                        padding: 12
                        horizontalAlignment: Text.AlignHCenter
                        text: "未找到匹配的设置项，请尝试其他关键词（如 码率 / PyroWave / HDR / FEC / 手柄 / USB）。"
                        color: UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        wrapMode: Text.WordWrap
                    }

                    Repeater {
                        model: settingsPage.searchResults

                        Rectangle {
                            id: resRow
                            required property var modelData
                            width: searchResultCol.width
                            height: 44
                            radius: UuTheme.radiusSm
                            color: resMouse.pressed ? UuTheme.surfacePressed
                                 : (resMouse.containsMouse ? UuTheme.surfaceHover : "transparent")

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                spacing: 10

                                Rectangle {
                                    Layout.preferredWidth: 44
                                    Layout.preferredHeight: 22
                                    radius: UuTheme.radiusSm
                                    color: UuTheme.bgConnectionBanner

                                    Text {
                                        anchors.centerIn: parent
                                        text: resRow.modelData.tabLabel
                                        color: UuTheme.accentPrimary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeMicro
                                        font.weight: Font.Medium
                                    }
                                }

                                Column {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Text {
                                        width: parent.width
                                        text: resRow.modelData.title
                                        color: UuTheme.textPrimary
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeCaption
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                    }

                                    Text {
                                        visible: resRow.modelData.subtitle !== ""
                                        width: parent.width
                                        text: resRow.modelData.subtitle
                                        color: UuTheme.textMuted
                                        font.family: UuTheme.fontFamilySans
                                        font.pixelSize: UuTheme.fontSizeMicro
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            MouseArea {
                                id: resMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: settingsPage.jumpToResult(resRow.modelData)
                            }
                        }
                    }
                }
            }
        }

        // 下方独立滚动白卡内容区
        Flickable {
            id: settingsFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: scrollContent.implicitHeight + UuTheme.spaceXl
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            Item {
                id: scrollContent
                width: settingsFlick.width
                implicitHeight: {
                    if (settingsPage.currentTab === 0) return generalTab.implicitHeight
                    if (settingsPage.currentTab === 1) return securityTab.implicitHeight
                    if (settingsPage.currentTab === 2) return keyboardTab.implicitHeight
                    return networkTab.implicitHeight
                }
                height: implicitHeight

                UuSettingsGeneralTab {
                    id: generalTab
                    width: parent.width
                    visible: settingsPage.currentTab === 0
                    trayIntegrationAvailable: settingsPage.trayIntegrationAvailable
                    onLanguageChanged: {
                        settingsPage.languageChanged()
                        Qt.callLater(settingsPage.rebuildSearchIndex)
                    }
                    onOpenBackgroundSourceDialogRequested: settingsPage.openBackgroundSourceDialogRequested()
                    onRefreshBackgroundRequested: settingsPage.refreshBackgroundRequested()
                }

                UuSettingsSecurityTab {
                    id: securityTab
                    width: parent.width
                    visible: settingsPage.currentTab === 1
                }

                UuSettingsKeyboardTab {
                    id: keyboardTab
                    width: parent.width
                    visible: settingsPage.currentTab === 2
                }

                UuSettingsNetworkTab {
                    id: networkTab
                    width: parent.width
                    visible: settingsPage.currentTab === 3
                    pollingActive: settingsPage.pollingActive
                }
            }
        }
    }
}
