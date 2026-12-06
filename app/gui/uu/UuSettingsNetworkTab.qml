pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import ComputerManager 1.0
import StreamingPreferences 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0

import "../theme"

// 设置 · 网络标签页：传统/PyroWave 独立码率档、Sunshine ABR、FEC、mDNS 与网络诊断
Column {
    id: root

    property bool pollingActive: false

    width: parent ? parent.width : 560
    spacing: UuTheme.spaceLg

    readonly property bool pyrowaveSelected: StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE
    readonly property bool pyrowavePreferred: pyrowaveSelected ||
        (StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_AUTO && StreamingPreferences.pyrowaveForcedByEnvironment)
    readonly property bool pyrowaveCompatible: StreamingPreferences.pyrowaveAvailable &&
        !StreamingPreferences.enableYUV444 && StreamingPreferences.pyrowaveColorOverridesCompatible

    // 与 BasicSettingsPage 完全一致的分段非线性码率标尺（500 kbps – 800,000 kbps）
    readonly property int bitrateMinKbps: 500
    readonly property int bitrateMaxKbps: 800000
    readonly property var bitrateSegments: [
        { maxKbps:   5000, stepKbps:    500 },
        { maxKbps:  20000, stepKbps:   1000 },
        { maxKbps:  50000, stepKbps:   2000 },
        { maxKbps: 100000, stepKbps:   5000 },
        { maxKbps: 200000, stepKbps:  10000 },
        { maxKbps: 400000, stepKbps:  50000 },
        { maxKbps: 800000, stepKbps: 100000 }
    ]
    readonly property int bitrateSliderMax: bitrateToSliderValue(bitrateMaxKbps)

    function bitrateToSliderValue(bitrateKbps) {
        var bitrate = Math.max(bitrateMinKbps, Math.min(bitrateMaxKbps, bitrateKbps))
        var position = 0
        var segmentMinKbps = bitrateMinKbps
        for (var i = 0; i < bitrateSegments.length; ++i) {
            var segment = bitrateSegments[i]
            if (bitrate <= segment.maxKbps) {
                return position + (bitrate - segmentMinKbps) / segment.stepKbps
            }
            position += (segment.maxKbps - segmentMinKbps) / segment.stepKbps
            segmentMinKbps = segment.maxKbps
        }
        return position
    }

    function sliderValueToBitrate(sliderValue) {
        var position = Math.max(0, Math.min(bitrateSliderMax, Math.round(sliderValue)))
        var segmentStart = 0
        var segmentMinKbps = bitrateMinKbps
        for (var i = 0; i < bitrateSegments.length; ++i) {
            var segment = bitrateSegments[i]
            var segmentSteps = (segment.maxKbps - segmentMinKbps) / segment.stepKbps
            if (position <= segmentStart + segmentSteps) {
                return segmentMinKbps + (position - segmentStart) * segment.stepKbps
            }
            segmentStart += segmentSteps
            segmentMinKbps = segment.maxKbps
        }
        return bitrateMaxKbps
    }

    function formatMbps(kbps) {
        var decimals = kbps % 1000 === 0 ? 0 : (kbps % 100 === 0 ? 1 : (kbps % 10 === 0 ? 2 : 3))
        return Number(kbps / 1000).toFixed(decimals)
    }

    // 卡片 1：视频码率与档位隔离（传统 H.264/HEVC/AV1 档 vs PyroWave 独立档）
    UuSettingsCard {
        width: parent.width

        UuSettingRowFrame {
            objectName: "setting_bitrateKbps"
            iconSource: UuTheme.iconUrl("quality")
            title: StreamingPreferences.enableSunshineAbr ? "视频码率上限" : "视频码率"
            subtitle: {
                var profileTag = root.pyrowaveSelected ? "【PyroWave 独立档】" : "【传统编解码器档】"
                var modeNote = StreamingPreferences.autoAdjustBitrate
                               ? "当前跟随分辨率与帧率自动推荐，手动调整将固定当前档位码率。"
                               : "当前为固定码率，切换分辨率或帧率时保持不变。"
                if (root.pyrowaveSelected) {
                    var estBw = Math.ceil(StreamingPreferences.bitrateKbps * 17 / 16000)
                    return profileTag + "预估带宽约 " + estBw + " Mbps（含块级 FEC）。" + modeNote
                }
                return profileTag + modeNote
            }

            SpinBox {
                id: bitrateSpinBox
                width: 128
                height: 32
                from: root.bitrateMinKbps
                to: root.bitrateMaxKbps
                stepSize: 500
                editable: true
                value: StreamingPreferences.bitrateKbps
                validator: DoubleValidator {
                    bottom: bitrateSpinBox.from / 1000
                    top: bitrateSpinBox.to / 1000
                    decimals: 3
                    notation: DoubleValidator.StandardNotation
                    locale: bitrateSpinBox.locale.name
                }
                textFromValue: function(val, locale) {
                    var decimals = val % 1000 === 0 ? 0 : val % 100 === 0 ? 1 : val % 10 === 0 ? 2 : 3
                    return Number(val / 1000).toLocaleString(locale, "f", decimals)
                }
                valueFromText: function(text, locale) {
                    return Math.round(Number.fromLocaleString(locale, text) * 1000)
                }
                onValueModified: {
                    StreamingPreferences.autoAdjustBitrate = false
                    StreamingPreferences.bitrateKbps = value
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "Mbps"
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
            }
        }

        // 码率滑块与恢复推荐按钮
        Item {
            objectName: "setting_autoAdjustBitrate"
            width: parent.width
            height: bitrateControlCol.implicitHeight + 20

            ColumnLayout {
                id: bitrateControlCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 52
                anchors.rightMargin: 20
                anchors.topMargin: 4
                spacing: 8

                Slider {
                    id: bitrateSlider
                    Layout.fillWidth: true
                    from: 0
                    to: root.bitrateSliderMax
                    stepSize: 1
                    snapMode: Slider.SnapOnRelease
                    value: root.bitrateToSliderValue(StreamingPreferences.bitrateKbps)
                    onMoved: {
                        StreamingPreferences.autoAdjustBitrate = false
                        StreamingPreferences.bitrateKbps = root.sliderValueToBitrate(value)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: UuTheme.spaceSm

                    Text {
                        Layout.fillWidth: true
                        text: {
                            var recText = "当前档推荐码率：" + root.formatMbps(StreamingPreferences.recommendedBitrateKbps) + " Mbps"
                            if (root.pyrowaveSelected && StreamingPreferences.bitrateKbps < StreamingPreferences.recommendedBitrateKbps) {
                                return recText + "（低于 PyroWave 推荐值可能损失细节）"
                            }
                            if (root.pyrowavePreferred && !root.pyrowaveSelected && StreamingPreferences.pyrowaveForcedByEnvironment) {
                                return recText + "（环境变量在自动模式启用了 PyroWave）"
                            }
                            return recText + " · 传统与 PyroWave 码率独立保存"
                        }
                        color: UuTheme.textMuted
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        id: resetBitrateBtn
                        readonly property int recKbps: StreamingPreferences.recommendedBitrateKbps
                        readonly property bool canReset: !StreamingPreferences.autoAdjustBitrate || StreamingPreferences.bitrateKbps !== recKbps

                        Layout.preferredWidth: resetBitrateLabel.implicitWidth + 20
                        Layout.preferredHeight: 28
                        radius: UuTheme.radiusSm
                        color: UuTheme.secondaryButtonBg(canReset, resetBitrateMouse.pressed, resetBitrateMouse.containsMouse)
                        border.width: 1
                        border.color: UuTheme.borderControl

                        Text {
                            id: resetBitrateLabel
                            anchors.centerIn: parent
                            text: "恢复推荐 (" + root.formatMbps(resetBitrateBtn.recKbps) + " Mbps)"
                            color: resetBitrateBtn.canReset ? UuTheme.textPrimary : UuTheme.textDisabled
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }

                        MouseArea {
                            id: resetBitrateMouse
                            anchors.fill: parent
                            enabled: resetBitrateBtn.canReset
                            hoverEnabled: true
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: {
                                StreamingPreferences.autoAdjustBitrate = true
                                StreamingPreferences.bitrateKbps = resetBitrateBtn.recKbps
                            }
                        }
                    }
                }
            }
        }
    }

    // 卡片 2：自适应码率 ABR 与前向纠错 FEC
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_enableSunshineAbr"
            iconSource: UuTheme.iconUrl("network-signal")
            title: "动态自适应码率 (Sunshine ABR)"
            subtitle: "允许兼容的 Sunshine 主机在网络拥塞时自动下调码率（不超过设定上限），网络恢复后回升。"
            checked: StreamingPreferences.enableSunshineAbr
            onToggled: function(val) { StreamingPreferences.enableSunshineAbr = val }
        }

        // PyroWave 兼容分支只展示内置块级 FEC 说明，绝不覆盖传统 FEC 持久化值
        UuActionRow {
            objectName: "setting_pyrowaveFecNotice"
            visible: root.pyrowavePreferred && root.pyrowaveCompatible
            showTopDivider: true
            iconSource: UuTheme.iconUrl("security-shield")
            title: "丢包保护 (FEC)"
            subtitle: "PyroWave 使用内置块级 FEC；原有的传统编解码器 FEC 配置已保留，回退时自动生效。"
            statusText: "内置 FEC"
        }

        UuChoiceRow {
            objectName: "setting_fecPercentage"
            visible: !root.pyrowavePreferred || !root.pyrowaveCompatible
            showTopDivider: true
            iconSource: UuTheme.iconUrl("security-shield")
            title: "丢包保护模式 (FEC)"
            subtitle: StreamingPreferences.fecPercentage === -2
                      ? "遵循主机端默认 FEC 策略。"
                      : (StreamingPreferences.fecPercentage === -1
                         ? "请求主机根据网络反馈自适应选择冗余比例。"
                         : "优先使用自定义固定冗余比例（0% 表示关闭 FEC）。")
            options: [
                { label: "跟随主机默认", value: -2 },
                { label: "自适应冗余", value: -1 },
                { label: "固定百分比", value: 0 }
            ]
            currentIndex: StreamingPreferences.fecPercentage >= 0 ? 2 : (StreamingPreferences.fecPercentage === -1 ? 1 : 0)
            onOptionSelected: function(idx, opt) {
                if (StreamingPreferences.fecPercentage >= 0) {
                    StreamingPreferences.fixedFecPercentage = StreamingPreferences.fecPercentage
                }
                StreamingPreferences.fecPercentage = idx === 0 ? -2 : (idx === 1 ? -1 : StreamingPreferences.fixedFecPercentage)
                StreamingPreferences.save()
            }
        }

        UuSettingRowFrame {
            objectName: "setting_fixedFecPercentage"
            visible: (!root.pyrowavePreferred || !root.pyrowaveCompatible) && StreamingPreferences.fecPercentage >= 0
            showTopDivider: true
            title: "固定 FEC 冗余比例"
            subtitle: "范围 0% – 100%，值越高抗丢包越强但额外占用带宽。"

            SpinBox {
                width: 112
                height: 32
                from: 0
                to: 100
                editable: true
                value: StreamingPreferences.fixedFecPercentage
                onValueModified: {
                    StreamingPreferences.fixedFecPercentage = value
                    StreamingPreferences.fecPercentage = value
                    StreamingPreferences.save()
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "%"
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
            }
        }
    }

    // 卡片 3：局域网发现与网络诊断
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_enableMdns"
            iconSource: UuTheme.iconUrl("search")
            title: "自动发现局域网主机 (mDNS)"
            subtitle: "开启后自动搜索同一局域网内的 Sunshine / GameStream 主机。"
            checked: StreamingPreferences.enableMdns
            onToggled: function(val) {
                if (StreamingPreferences.enableMdns === val) {
                    return
                }
                StreamingPreferences.enableMdns = val
                if (root.pollingActive) {
                    ComputerManager.stopPollingAsync()
                    ComputerManager.startPolling()
                }
            }
        }

        UuToggleRow {
            objectName: "setting_detectNetworkBlocking"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("diagnostics")
            title: "自动检测网络端口阻断"
            subtitle: "连接失败或添加远程主机时诊断当前网络是否屏蔽了串流端口。"
            checked: StreamingPreferences.detectNetworkBlocking
            onToggled: function(val) { StreamingPreferences.detectNetworkBlocking = val }
        }

        UuToggleRow {
            objectName: "setting_connectionWarnings"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("info")
            title: "显示连接质量警告"
            subtitle: "串流期间网络抖动或丢包过高时给出提示。"
            checked: StreamingPreferences.connectionWarnings
            onToggled: function(val) { StreamingPreferences.connectionWarnings = val }
        }

        UuToggleRow {
            objectName: "setting_showPerformanceOverlay"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("control-center")
            title: "串流时默认显示性能统计浮层"
            subtitle: "展示延迟、帧率与网络丢帧等指标（串流中可随时按 Ctrl+Alt+Shift+S 切换）。"
            checked: StreamingPreferences.showPerformanceOverlay
            onToggled: function(val) { StreamingPreferences.showPerformanceOverlay = val }
        }
    }
}
