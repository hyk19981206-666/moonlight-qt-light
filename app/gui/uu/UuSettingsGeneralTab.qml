pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Qt.labs.platform as Platform

import AutoUpdateChecker 1.0
import ImageUtils 1.0
import StreamingPreferences 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0

import "../theme"

// 设置 · 常规标签页：画质/编解码/显示/HDR/音频/主机多屏/窗口与语言/背景/关于与版本信息
Column {
    id: root

    property bool trayIntegrationAvailable: true

    readonly property string bingDailyWallpaperApiUrl:
        "https://www.bing.com/HPImageArchive.aspx?format=js&idx=0&n=1&mkt=zh-CN"
    readonly property bool isNetworkBackgroundSource:
        StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_LOCAL &&
        StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_NONE
    readonly property bool isBingDailyPresetActive:
        StreamingPreferences.backgroundSource === StreamingPreferences.BGS_API &&
        StreamingPreferences.backgroundImageApi.trim() === bingDailyWallpaperApiUrl

    signal languageChanged()
    signal openBackgroundSourceDialogRequested()
    signal refreshBackgroundRequested()

    width: parent ? parent.width : 560
    spacing: UuTheme.spaceLg

    readonly property bool pyrowaveSelected: StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE
    readonly property bool pyrowavePreferred: pyrowaveSelected ||
        (StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_AUTO && StreamingPreferences.pyrowaveForcedByEnvironment)
    readonly property bool pyrowaveCompatible: StreamingPreferences.pyrowaveAvailable &&
        !StreamingPreferences.enableYUV444 && StreamingPreferences.pyrowaveColorOverridesCompatible

    readonly property bool hdrManualValid: StreamingPreferences.hdrMaxBrightness > 0 &&
        StreamingPreferences.hdrMinBrightness >= 0 &&
        StreamingPreferences.hdrMaxAverageBrightness > 0 &&
        StreamingPreferences.hdrMinBrightness <= StreamingPreferences.hdrMaxAverageBrightness &&
        StreamingPreferences.hdrMaxAverageBrightness <= StreamingPreferences.hdrMaxBrightness

    readonly property bool enhancementCapable: SystemProperties.isVideoEnhancementCapable()
    readonly property bool softwareDecoderForced: StreamingPreferences.videoDecoderSelection === StreamingPreferences.VDS_FORCE_SOFTWARE

    property var resolutionOptions: []
    property int resolutionIndex: 0
    property var fpsOptions: []
    property int fpsIndex: 0
    property var windowModeOptions: []
    property int windowModeIndex: 0

    readonly property var codecOptions: [
        { label: "自动（推荐）", value: StreamingPreferences.VCC_AUTO },
        { label: "H.264", value: StreamingPreferences.VCC_FORCE_H264 },
        { label: "HEVC (H.265)", value: StreamingPreferences.VCC_FORCE_HEVC },
        { label: "AV1", value: StreamingPreferences.VCC_FORCE_AV1 },
        { label: "PyroWave（实验性）", value: StreamingPreferences.VCC_FORCE_PYROWAVE }
    ]

    readonly property var decoderOptions: [
        { label: "自动（推荐）", value: StreamingPreferences.VDS_AUTO },
        { label: "强制软件解码", value: StreamingPreferences.VDS_FORCE_SOFTWARE },
        { label: "强制硬件解码", value: StreamingPreferences.VDS_FORCE_HARDWARE }
    ]

    readonly property var rendererOptions: [
        { label: "自动（推荐）", value: StreamingPreferences.RS_AUTO },
        { label: "Vulkan", value: StreamingPreferences.RS_VULKAN },
        { label: "Metal", value: StreamingPreferences.RS_METAL },
        { label: "AVSampleBufferDisplayLayer", value: StreamingPreferences.RS_AVSBDL }
    ]

    readonly property var audioOptions: [
        { label: "立体声 (2.0)", value: StreamingPreferences.AC_STEREO },
        { label: "5.1 环绕声", value: StreamingPreferences.AC_51_SURROUND },
        { label: "7.1 环绕声", value: StreamingPreferences.AC_71_SURROUND },
        { label: "7.1.4 环绕声", value: StreamingPreferences.AC_714_SURROUND }
    ]

    readonly property var uiDisplayOptions: [
        { label: "窗口模式", value: StreamingPreferences.UI_WINDOWED },
        { label: "最大化", value: StreamingPreferences.UI_MAXIMIZED },
        { label: "全屏", value: StreamingPreferences.UI_FULLSCREEN }
    ]

    readonly property var closeActionOptions: [
        { label: "每次询问", value: StreamingPreferences.CA_ASK },
        { label: "最小化到托盘", value: StreamingPreferences.CA_MINIMIZE_TO_TRAY },
        { label: "直接退出", value: StreamingPreferences.CA_EXIT }
    ]

    readonly property var overlayMenuOptions: [
        { label: "悬浮按钮（默认）", value: StreamingPreferences.OMP_BUTTON },
        { label: "顶部边缘", value: StreamingPreferences.OMP_TOP_EDGE },
        { label: "右侧边缘", value: StreamingPreferences.OMP_RIGHT_EDGE },
        { label: "左侧边缘", value: StreamingPreferences.OMP_LEFT_EDGE },
        { label: "禁用菜单", value: StreamingPreferences.OMP_DISABLED }
    ]

    readonly property var backgroundSourceOptions: [
        { label: "摄影图库 (Lorem Picsum)", value: StreamingPreferences.BGS_PHOTOGRAPHY },
        { label: "动漫图库 (Pipw)", value: StreamingPreferences.BGS_ANIME },
        { label: "Bing 每日壁纸 / 自定义 API", value: StreamingPreferences.BGS_API },
        { label: "本地图片", value: StreamingPreferences.BGS_LOCAL },
        { label: "无背景（纯矢量）", value: StreamingPreferences.BGS_NONE }
    ]

    readonly property var languageOptions: [
        { label: "跟随系统（自动）", value: StreamingPreferences.LANG_AUTO },
        { label: "简体中文", value: StreamingPreferences.LANG_ZH_CN },
        { label: "繁體中文", value: StreamingPreferences.LANG_ZH_TW },
        { label: "English", value: StreamingPreferences.LANG_EN },
        { label: "日本語", value: StreamingPreferences.LANG_JA },
        { label: "한국어", value: StreamingPreferences.LANG_KO },
        { label: "Deutsch", value: StreamingPreferences.LANG_DE },
        { label: "Français", value: StreamingPreferences.LANG_FR },
        { label: "Español", value: StreamingPreferences.LANG_ES },
        { label: "русский", value: StreamingPreferences.LANG_RU },
        { label: "Português", value: StreamingPreferences.LANG_PT },
        { label: "Português do Brasil", value: StreamingPreferences.LANG_PT_BR },
        { label: "Italiano", value: StreamingPreferences.LANG_IT },
        { label: "Nederlands", value: StreamingPreferences.LANG_NL },
        { label: "Język polski", value: StreamingPreferences.LANG_PL },
        { label: "Türkçe", value: StreamingPreferences.LANG_TR },
        { label: "Tiếng Việt", value: StreamingPreferences.LANG_VI },
        { label: "ภาษาไทย", value: StreamingPreferences.LANG_TH },
        { label: "Norwegian Bokmål", value: StreamingPreferences.LANG_NB_NO },
        { label: "Svenska", value: StreamingPreferences.LANG_SV },
        { label: "Magyar", value: StreamingPreferences.LANG_HU },
        { label: "Ελληνικά", value: StreamingPreferences.LANG_EL },
        { label: "Čeština", value: StreamingPreferences.LANG_CS },
        { label: "Български", value: StreamingPreferences.LANG_BG },
        { label: "தமிழ்", value: StreamingPreferences.LANG_TA }
    ]

    readonly property var screenComboOptions: [
        { label: "跟随主机", value: StreamingPreferences.SCM_FOLLOW_HOST },
        { label: "无操作", value: StreamingPreferences.SCM_NO_OPERATION },
        { label: "激活所选屏", value: StreamingPreferences.SCM_ENSURE_ACTIVE },
        { label: "设为主屏", value: StreamingPreferences.SCM_ENSURE_PRIMARY },
        { label: "设为副屏", value: StreamingPreferences.SCM_ENSURE_SECONDARY },
        { label: "独占显示", value: StreamingPreferences.SCM_ENSURE_ONLY_DISPLAY }
    ]

    function indexForValue(list, val) {
        for (var i = 0; i < list.length; ++i) {
            if (list[i].value === val) {
                return i
            }
        }
        return 0
    }

    function openExternal(url) {
        if (!Qt.openUrlExternally(url)) {
            ToolTip.show("当前环境未检测到可用浏览器。", 3000)
        }
    }

    function rebuildDisplayModels() {
        SystemProperties.refreshDisplays()

        // 1. 分辨率列表
        var resList = [
            { label: "720p (1280×720)", w: 1280, h: 720, custom: false },
            { label: "1080p (1920×1080)", w: 1920, h: 1080, custom: false },
            { label: "1440p (2560×1440)", w: 2560, h: 1440, custom: false },
            { label: "4K (3840×2160)", w: 3840, h: 2160, custom: false }
        ]

        function insertRes(prefix, rect) {
            if (!rect || rect.width <= 0 || rect.height <= 0) {
                return
            }
            for (var k = 0; k < resList.length; ++k) {
                if (resList[k].w === rect.width && resList[k].h === rect.height) {
                    return
                }
            }
            resList.push({
                label: prefix + " (" + rect.width + "×" + rect.height + ")",
                w: rect.width,
                h: rect.height,
                custom: false
            })
        }

        for (var d = 0; d < 16; ++d) {
            var nativeRect = SystemProperties.getNativeResolution(d)
            if (nativeRect.width === 0) {
                break
            }
            insertRes("本机原生", nativeRect)
            var safeRect = SystemProperties.getSafeAreaResolution(d)
            insertRes("本机安全区", safeRect)
        }

        resList.sort(function(a, b) { return (a.w * a.h) - (b.w * b.h) })

        var maxPixels = SystemProperties.maximumResolution.width * SystemProperties.maximumResolution.height
        if (maxPixels > 0) {
            resList = resList.filter(function(r) { return (r.w * r.h) <= maxPixels })
        }

        var foundRes = -1
        for (var i = 0; i < resList.length; ++i) {
            if (resList[i].w === StreamingPreferences.width && resList[i].h === StreamingPreferences.height) {
                foundRes = i
                break
            }
        }
        if (foundRes < 0) {
            resList.push({
                label: "自定义 (" + StreamingPreferences.width + "×" + StreamingPreferences.height + ")",
                w: StreamingPreferences.width,
                h: StreamingPreferences.height,
                custom: true
            })
            foundRes = resList.length - 1
        } else {
            resList.push({ label: "自定义分辨率…", w: 0, h: 0, custom: true })
        }
        resolutionOptions = resList
        resolutionIndex = foundRes

        // 2. 帧率列表
        var rates = [30, 60]
        for (var rIdx = 0; rIdx < 16; ++rIdx) {
            var rr = SystemProperties.getRefreshRate(rIdx)
            if (rr === 0) {
                break
            }
            if (rates.indexOf(rr) < 0) {
                rates.push(rr)
            }
        }
        rates.sort(function(a, b) { return a - b })
        var fList = []
        var foundFps = -1
        for (var j = 0; j < rates.length; ++j) {
            fList.push({ label: rates[j] + " FPS", fps: rates[j], custom: false })
            if (rates[j] === StreamingPreferences.fps) {
                foundFps = j
            }
        }
        if (foundFps < 0) {
            fList.push({ label: "自定义 (" + StreamingPreferences.fps + " FPS)", fps: StreamingPreferences.fps, custom: true })
            foundFps = fList.length - 1
        } else {
            fList.push({ label: "自定义帧率…", fps: 0, custom: true })
        }
        fpsOptions = fList
        fpsIndex = foundFps

        // 3. 窗口模式列表（将推荐全屏模式置顶标注）
        var wm = [
            { label: "独占全屏", value: StreamingPreferences.WM_FULLSCREEN },
            { label: "无边框窗口", value: StreamingPreferences.WM_FULLSCREEN_DESKTOP },
            { label: "窗口化", value: StreamingPreferences.WM_WINDOWED }
        ]
        for (var w = 0; w < wm.length; ++w) {
            if (wm[w].value === StreamingPreferences.recommendedFullScreenMode) {
                wm[w].label += "（推荐）"
                var rec = wm.splice(w, 1)[0]
                wm.unshift(rec)
                break
            }
        }
        windowModeOptions = wm
        windowModeIndex = indexForValue(wm, StreamingPreferences.windowMode)
    }

    function applyLocalBackground(fileUrl) {
        var err = localBgUtils.validateLocalBackgroundImage(fileUrl)
        if (err !== "") {
            bgErrDialog.messageText = err
            bgErrDialog.open()
            return
        }
        StreamingPreferences.backgroundImageLocalPath = fileUrl
        StreamingPreferences.backgroundSetupCompleted = true
        StreamingPreferences.save()
    }

    function applyBingDailyWallpaperPreset() {
        // The URL setter selects the API source and completes background setup.
        StreamingPreferences.backgroundImageApi = root.bingDailyWallpaperApiUrl
        StreamingPreferences.save()
    }

    Component.onCompleted: rebuildDisplayModels()

    // ================= 卡片 1：画面与视频管线 =================
    UuSettingsCard {
        width: parent.width

        UuChoiceRow {
            objectName: "setting_resolution"
            iconSource: UuTheme.iconUrl("display")
            title: "串流分辨率"
            subtitle: "设置过高的分辨率可能导致弱网或低性能设备出现卡顿。"
            selectorMinWidth: 180
            options: root.resolutionOptions
            currentIndex: root.resolutionIndex
            onOptionSelected: function(idx, opt) {
                if (opt.custom) {
                    customResDialog.open()
                } else {
                    StreamingPreferences.width = opt.w
                    StreamingPreferences.height = opt.h
                    root.resolutionIndex = idx
                }
            }
        }

        UuChoiceRow {
            objectName: "setting_fps"
            showTopDivider: true
            title: "目标帧率 (FPS)"
            subtitle: "匹配本机显示器刷新率可获得最佳流畅度。"
            selectorMinWidth: 150
            options: root.fpsOptions
            currentIndex: root.fpsIndex
            onOptionSelected: function(idx, opt) {
                if (opt.custom) {
                    customFpsDialog.open()
                } else {
                    StreamingPreferences.fps = opt.fps
                    root.fpsIndex = idx
                }
            }
        }

        UuChoiceRow {
            objectName: "setting_videoCodecConfig"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("quality")
            title: "视频编解码器"
            subtitle: !root.pyrowavePreferred
                      ? "切换传统编码器与 PyroWave 时，双方码率档独立保存互不串写。"
                      : (!StreamingPreferences.pyrowaveAvailable
                         ? "当前构建未包含 PyroWave 支持。"
                         : ("PyroWave 适用于高带宽局域网，自动选择硬件解码与 Vulkan 渲染。" +
                            (root.pyrowaveCompatible ? "" : " 当前需 4:2:0 色彩配置才能启用 PyroWave。") +
                            (!root.pyrowaveSelected && StreamingPreferences.pyrowaveForcedByEnvironment
                             ? "（环境变量已强制在自动模式启用）" : "")))
            selectorMinWidth: 180
            options: root.codecOptions
            currentIndex: root.indexForValue(root.codecOptions, StreamingPreferences.videoCodecConfig)
            onOptionSelected: function(idx, opt) { StreamingPreferences.videoCodecConfig = opt.value }
        }

        UuToggleRow {
            objectName: "setting_enableYUV444"
            showTopDivider: true
            title: "启用 YUV 4:4:4 无损色度采样"
            subtitle: "显著提升远程桌面与小字清晰度（PyroWave 要求 4:2:0）。"
            checked: StreamingPreferences.enableYUV444
            onToggled: function(val) { StreamingPreferences.enableYUV444 = val }
        }

        UuChoiceRow {
            objectName: "setting_videoDecoderSelection"
            showTopDivider: true
            title: "视频解码器"
            subtitle: root.pyrowavePreferred ? "仅对回退传统编码器生效；PyroWave 自动选择管线。" : "推荐使用自动硬件解码以降低 CPU 占用和延迟。"
            selectorMinWidth: 160
            options: root.decoderOptions
            currentIndex: root.indexForValue(root.decoderOptions, StreamingPreferences.videoDecoderSelection)
            onOptionSelected: function(idx, opt) { StreamingPreferences.videoDecoderSelection = opt.value }
        }

        UuChoiceRow {
            objectName: "setting_rendererSelection"
            visible: SystemProperties.isDarwin
            showTopDivider: true
            title: "渲染后端 (macOS)"
            selectorMinWidth: 180
            options: root.rendererOptions
            currentIndex: root.indexForValue(root.rendererOptions, StreamingPreferences.rendererSelection)
            onOptionSelected: function(idx, opt) { StreamingPreferences.rendererSelection = opt.value }
        }

        UuToggleRow {
            objectName: "setting_videoEnhancement"
            showTopDivider: true
            title: !root.enhancementCapable
                   ? "GPU AI 视频增强（当前显卡不支持）"
                   : (SystemProperties.isVideoEnhancementExperimental() ? "GPU AI 视频增强（实验性）" : "GPU AI 视频增强")
            subtitle: "利用显卡超分/去伪影能力提升串流清晰度（软解模式下不可用）。"
            enabled: root.enhancementCapable && !root.softwareDecoderForced
            checked: enabled && StreamingPreferences.videoEnhancement
            onToggled: function(val) { StreamingPreferences.videoEnhancement = val }
        }

        UuSettingRowFrame {
            objectName: "setting_streamResolutionScale"
            showTopDivider: true
            title: "串流分辨率缩放"
            subtitle: "以较低比例渲染传输并在客户端缩放至目标分辨率（20%–100%）。"

            SpinBox {
                visible: StreamingPreferences.streamResolutionScale
                width: 96
                height: 30
                from: 20
                to: 100
                editable: true
                value: StreamingPreferences.streamResolutionScaleRatio
                onValueModified: StreamingPreferences.streamResolutionScaleRatio = value
            }

            Text {
                visible: StreamingPreferences.streamResolutionScale
                anchors.verticalCenter: parent.verticalCenter
                text: "%"
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
            }

            UuToggleRow {
                width: 72
                reserveIconSpace: false
                showStateLabel: false
                checked: StreamingPreferences.streamResolutionScale
                onToggled: function(val) { StreamingPreferences.streamResolutionScale = val }
            }
        }

        UuSettingRowFrame {
            objectName: "setting_remoteResolution"
            showTopDivider: true
            title: "远端独立分辨率覆盖"
            subtitle: "请求支持的主机使用指定虚拟/远端分辨率（256–8192）。"

            SpinBox {
                visible: StreamingPreferences.remoteResolution
                width: 90
                height: 30
                from: 256
                to: 8192
                editable: true
                value: StreamingPreferences.remoteResolutionWidth
                onValueModified: StreamingPreferences.remoteResolutionWidth = value
            }

            Text {
                visible: StreamingPreferences.remoteResolution
                anchors.verticalCenter: parent.verticalCenter
                text: "×"
                color: UuTheme.textSecondary
            }

            SpinBox {
                visible: StreamingPreferences.remoteResolution
                width: 90
                height: 30
                from: 256
                to: 8192
                editable: true
                value: StreamingPreferences.remoteResolutionHeight
                onValueModified: StreamingPreferences.remoteResolutionHeight = value
            }

            UuToggleRow {
                width: 72
                reserveIconSpace: false
                showStateLabel: false
                checked: StreamingPreferences.remoteResolution
                onToggled: function(val) { StreamingPreferences.remoteResolution = val }
            }
        }

        UuSettingRowFrame {
            objectName: "setting_remoteFps"
            showTopDivider: true
            title: "远端独立帧率覆盖"
            subtitle: "向主机发送独立刷新率请求（1–512 FPS）。"

            SpinBox {
                visible: StreamingPreferences.remoteFps
                width: 92
                height: 30
                from: 1
                to: 512
                editable: true
                value: StreamingPreferences.remoteFpsRate
                onValueModified: StreamingPreferences.remoteFpsRate = value
            }

            Text {
                visible: StreamingPreferences.remoteFps
                anchors.verticalCenter: parent.verticalCenter
                text: "FPS"
                color: UuTheme.textSecondary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
            }

            UuToggleRow {
                width: 72
                reserveIconSpace: false
                showStateLabel: false
                checked: StreamingPreferences.remoteFps
                onToggled: function(val) { StreamingPreferences.remoteFps = val }
            }
        }
    }

    // ================= 卡片 2：显示、同步与 HDR =================
    UuSettingsCard {
        width: parent.width

        UuChoiceRow {
            objectName: "setting_windowMode"
            visible: SystemProperties.hasDesktopEnvironment
            iconSource: UuTheme.iconUrl("window-mode")
            title: "串流显示模式"
            subtitle: "全屏性能最佳，无边框窗口更适合 Alt+Tab 与多任务切换。"
            enabled: !SystemProperties.rendererAlwaysFullScreen
            selectorMinWidth: 170
            options: root.windowModeOptions
            currentIndex: root.windowModeIndex
            onOptionSelected: function(idx, opt) {
                StreamingPreferences.windowMode = opt.value
                root.windowModeIndex = idx
            }
        }

        UuToggleRow {
            objectName: "setting_ignoreAspectRatio"
            showTopDivider: true
            title: "拉伸画面（忽略宽高比）"
            subtitle: "铺满串流窗口，常用于 AR/XR 设备 Full-SBS 或特殊比例适配。"
            checked: StreamingPreferences.ignoreAspectRatio
            onToggled: function(val) { StreamingPreferences.ignoreAspectRatio = val }
        }

        UuToggleRow {
            objectName: "setting_enableVsync"
            showTopDivider: true
            title: "垂直同步 (V-Sync)"
            subtitle: "开启可消除画面撕裂；关闭可进一步降低亚帧级渲染延迟。"
            checked: StreamingPreferences.enableVsync
            onToggled: function(val) { StreamingPreferences.enableVsync = val }
        }

        UuToggleRow {
            objectName: "setting_framePacing"
            showTopDivider: true
            title: "帧同步平滑 (Frame Pacing)"
            subtitle: StreamingPreferences.enableVsync
                      ? "平滑微卡顿，略微增加极少量延迟。"
                      : "需先开启垂直同步才能启用帧同步。"
            enabled: StreamingPreferences.enableVsync
            checked: StreamingPreferences.enableVsync && StreamingPreferences.framePacing
            onToggled: function(val) { StreamingPreferences.framePacing = val }
        }

        UuToggleRow {
            objectName: "setting_enableHdr"
            showTopDivider: true
            title: "启用 HDR 高动态范围串流"
            subtitle: SystemProperties.supportsHdr
                      ? "支持 10-bit HDR 输出（部分游戏需主机连接或开启 HDR 显示器）。"
                      : "当前设备或显示器不支持 HDR 串流。"
            enabled: SystemProperties.supportsHdr
            checked: SystemProperties.supportsHdr && StreamingPreferences.enableHdr
            onToggled: function(val) { StreamingPreferences.enableHdr = val }
        }

        UuChoiceRow {
            objectName: "setting_hdrMode"
            showTopDivider: true
            title: "HDR 格式"
            subtitle: "HDR10 (PQ) 为标准格式；HLG 在主机未启用 HDR 时对 SDR 兼容性更好。"
            enabled: SystemProperties.supportsHdr && StreamingPreferences.enableHdr
            selectorMinWidth: 140
            options: [
                { label: "HDR10 (PQ)", value: StreamingPreferences.HDR_PQ },
                { label: "HLG", value: StreamingPreferences.HDR_HLG }
            ]
            currentIndex: StreamingPreferences.hdrMode === StreamingPreferences.HDR_HLG ? 1 : 0
            onOptionSelected: function(idx, opt) { StreamingPreferences.hdrMode = opt.value }
        }

        UuChoiceRow {
            objectName: "setting_hdrBrightnessMode"
            showTopDivider: true
            title: "HDR 亮度元数据模式"
            subtitle: "控制发送给 Foundation Sunshine 虚拟显示器的亮度范围。"
            selectorMinWidth: 180
            options: [
                { label: "使用主机默认值", value: StreamingPreferences.HBM_HOST_DEFAULT },
                { label: "自动检测本机屏幕", value: StreamingPreferences.HBM_AUTO },
                { label: "手动校准 nits", value: StreamingPreferences.HBM_MANUAL }
            ]
            currentIndex: StreamingPreferences.hdrBrightnessMode
            onOptionSelected: function(idx, opt) { StreamingPreferences.hdrBrightnessMode = opt.value }
        }

        // 手动 HDR 亮度三项 nits 输入（保留 min ≤ avg ≤ max 校验）
        Item {
            objectName: "setting_hdrManualValues"
            visible: StreamingPreferences.hdrBrightnessMode === StreamingPreferences.HBM_MANUAL
            width: parent.width
            height: hdrManualCol.implicitHeight + 20

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: UuTheme.borderDivider
            }

            ColumnLayout {
                id: hdrManualCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 52
                anchors.rightMargin: 20
                anchors.topMargin: 10
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            text: "峰值亮度 (1–10000 nits)"
                            color: UuTheme.textSecondary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 32
                            radius: UuTheme.radiusSm
                            color: UuTheme.bgCard
                            border.width: 1
                            border.color: root.hdrManualValid ? UuTheme.borderControl : UuTheme.statusDanger
                            TextInput {
                                anchors.fill: parent
                                anchors.margins: 6
                                verticalAlignment: TextInput.AlignVCenter
                                color: UuTheme.textPrimary
                                font.family: UuTheme.fontFamilyMono
                                font.pixelSize: UuTheme.fontSizeCaption
                                text: Number(StreamingPreferences.hdrMaxBrightness.toFixed(3)).toString()
                                validator: DoubleValidator { bottom: 1; top: 10000; decimals: 3; notation: DoubleValidator.StandardNotation }
                                onEditingFinished: {
                                    var v = Number(text)
                                    if (acceptableInput && !isNaN(v)) StreamingPreferences.hdrMaxBrightness = v
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            text: "全屏平均亮度 (1–10000 nits)"
                            color: UuTheme.textSecondary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 32
                            radius: UuTheme.radiusSm
                            color: UuTheme.bgCard
                            border.width: 1
                            border.color: root.hdrManualValid ? UuTheme.borderControl : UuTheme.statusDanger
                            TextInput {
                                anchors.fill: parent
                                anchors.margins: 6
                                verticalAlignment: TextInput.AlignVCenter
                                color: UuTheme.textPrimary
                                font.family: UuTheme.fontFamilyMono
                                font.pixelSize: UuTheme.fontSizeCaption
                                text: Number(StreamingPreferences.hdrMaxAverageBrightness.toFixed(3)).toString()
                                validator: DoubleValidator { bottom: 1; top: 10000; decimals: 3; notation: DoubleValidator.StandardNotation }
                                onEditingFinished: {
                                    var v = Number(text)
                                    if (acceptableInput && !isNaN(v)) StreamingPreferences.hdrMaxAverageBrightness = v
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            text: "最小亮度 (0–10 nits)"
                            color: UuTheme.textSecondary
                            font.family: UuTheme.fontFamilySans
                            font.pixelSize: UuTheme.fontSizeCaption
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 32
                            radius: UuTheme.radiusSm
                            color: UuTheme.bgCard
                            border.width: 1
                            border.color: root.hdrManualValid ? UuTheme.borderControl : UuTheme.statusDanger
                            TextInput {
                                anchors.fill: parent
                                anchors.margins: 6
                                verticalAlignment: TextInput.AlignVCenter
                                color: UuTheme.textPrimary
                                font.family: UuTheme.fontFamilyMono
                                font.pixelSize: UuTheme.fontSizeCaption
                                text: Number(StreamingPreferences.hdrMinBrightness.toFixed(6)).toString()
                                validator: DoubleValidator { bottom: 0; top: 10; decimals: 6; notation: DoubleValidator.StandardNotation }
                                onEditingFinished: {
                                    var v = Number(text)
                                    if (acceptableInput && !isNaN(v)) StreamingPreferences.hdrMinBrightness = v
                                }
                            }
                        }
                    }
                }

                Text {
                    visible: !root.hdrManualValid
                    Layout.fillWidth: true
                    text: "请满足顺序：最小亮度 ≤ 全屏平均亮度 ≤ 峰值亮度（启动时非法手动值将被忽略）。"
                    color: UuTheme.statusDanger
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    // ================= 卡片 3：音频与主机多屏行为 =================
    UuSettingsCard {
        width: parent.width

        UuChoiceRow {
            objectName: "setting_audioConfig"
            iconSource: UuTheme.iconUrl("sound-on")
            title: "音频声道配置"
            selectorMinWidth: 160
            options: root.audioOptions
            currentIndex: root.indexForValue(root.audioOptions, StreamingPreferences.audioConfig)
            onOptionSelected: function(idx, opt) { StreamingPreferences.audioConfig = opt.value }
        }

        UuToggleRow {
            objectName: "setting_playAudioOnHost"
            showTopDivider: true
            title: "串流时静音主机扬声器"
            subtitle: "避免被控端扬声器同时外放声音（运行中修改需重连应用生效）。"
            checked: !StreamingPreferences.playAudioOnHost
            onToggled: function(val) { StreamingPreferences.playAudioOnHost = !val }
        }

        UuToggleRow {
            objectName: "setting_muteOnFocusLoss"
            visible: SystemProperties.hasDesktopEnvironment
            showTopDivider: true
            title: "串流窗口失去焦点时自动静音"
            checked: StreamingPreferences.muteOnFocusLoss
            onToggled: function(val) { StreamingPreferences.muteOnFocusLoss = val }
        }

        UuChoiceRow {
            objectName: "setting_screenCombinationMode"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("switch-screen")
            title: "Sunshine 多屏组合策略"
            subtitle: "控制主机端显示器激活、主副屏或独占方式（修改立即保存；每主机物理屏防窥优先于此项）。"
            selectorMinWidth: 170
            options: root.screenComboOptions
            currentIndex: root.indexForValue(root.screenComboOptions, StreamingPreferences.screenCombinationMode)
            onOptionSelected: function(idx, opt) {
                StreamingPreferences.screenCombinationMode = opt.value
                StreamingPreferences.save()
            }
        }

        UuToggleRow {
            objectName: "setting_gameOptimizations"
            showTopDivider: true
            title: "针对串流优化主机游戏设置"
            checked: StreamingPreferences.gameOptimizations
            onToggled: function(val) { StreamingPreferences.gameOptimizations = val }
        }

        UuToggleRow {
            objectName: "setting_quitAppAfter"
            showTopDivider: true
            title: "结束串流后退出主机运行的应用"
            subtitle: "注意：断开桌面或游戏串流时将向主机请求终止当前会话应用。"
            checked: StreamingPreferences.quitAppAfter
            onToggled: function(val) { StreamingPreferences.quitAppAfter = val }
        }
    }

    // ================= 卡片 4：软件窗口、菜单与语言 =================
    UuSettingsCard {
        width: parent.width

        UuToggleRow {
            objectName: "setting_keepAwake"
            iconSource: UuTheme.iconUrl("wake-power")
            title: "串流期间防止电脑休眠或息屏"
            checked: StreamingPreferences.keepAwake
            onToggled: function(val) { StreamingPreferences.keepAwake = val }
        }

        UuChoiceRow {
            objectName: "setting_closeAction"
            visible: root.trayIntegrationAvailable
            showTopDivider: true
            iconSource: UuTheme.iconUrl("window-close")
            title: "关闭主窗口时"
            subtitle: "选择点击右上角关闭按钮后的默认行为（修改立即保存）。"
            selectorMinWidth: 160
            options: root.closeActionOptions
            currentIndex: root.indexForValue(root.closeActionOptions, StreamingPreferences.closeAction)
            onOptionSelected: function(idx, opt) {
                StreamingPreferences.closeAction = opt.value
                StreamingPreferences.save()
            }
        }

        UuChoiceRow {
            objectName: "setting_uiDisplayMode"
            visible: SystemProperties.hasDesktopEnvironment
            showTopDivider: true
            title: "客户端启动窗口形态"
            selectorMinWidth: 150
            options: root.uiDisplayOptions
            currentIndex: root.indexForValue(root.uiDisplayOptions, StreamingPreferences.uiDisplayMode)
            onOptionSelected: function(idx, opt) { StreamingPreferences.uiDisplayMode = opt.value }
        }

        UuToggleRow {
            objectName: "setting_rememberWindowPosition"
            visible: SystemProperties.hasDesktopEnvironment && (!SystemProperties.isRunningWayland || SystemProperties.isRunningXWayland)
            showTopDivider: true
            title: "记住窗口位置与大小"
            subtitle: "下次启动时恢复上次主窗口位置和尺寸。"
            checked: StreamingPreferences.rememberWindowPosition
            onToggled: function(val) { StreamingPreferences.rememberWindowPosition = val }
        }

        UuChoiceRow {
            objectName: "setting_overlayMenuPosition"
            showTopDivider: true
            iconSource: UuTheme.iconUrl("control-center")
            title: "串流悬浮控制菜单位置"
            subtitle: "在串流画面中打开快捷菜单的方式（也可随时按 Ctrl+Alt+Shift+O）。"
            selectorMinWidth: 170
            options: root.overlayMenuOptions
            currentIndex: root.indexForValue(root.overlayMenuOptions, StreamingPreferences.overlayMenuPosition)
            onOptionSelected: function(idx, opt) { StreamingPreferences.overlayMenuPosition = opt.value }
        }

        UuChoiceRow {
            objectName: "setting_language"
            showTopDivider: true
            title: "界面语言"
            selectorMinWidth: 180
            options: root.languageOptions
            currentIndex: root.indexForValue(root.languageOptions, StreamingPreferences.language)
            onOptionSelected: function(idx, opt) {
                if (StreamingPreferences.language === opt.value) {
                    return
                }
                StreamingPreferences.language = opt.value
                if (!StreamingPreferences.retranslate()) {
                    ToolTip.show("语言更改将在重启客户端后生效。", 4000)
                } else {
                    root.languageChanged()
                }
            }
        }

        UuToggleRow {
            objectName: "setting_configurationWarnings"
            showTopDivider: true
            title: "显示启动配置警告"
            subtitle: "启动串流前对潜在的编解码或分辨率配置风险进行提醒。"
            checked: StreamingPreferences.configurationWarnings
            onToggled: function(val) { StreamingPreferences.configurationWarnings = val }
        }

        UuToggleRow {
            objectName: "setting_richPresence"
            visible: SystemProperties.hasDiscordIntegration
            showTopDivider: true
            title: "Discord Rich Presence 状态同步"
            checked: StreamingPreferences.richPresence
            onToggled: function(val) { StreamingPreferences.richPresence = val }
        }
    }

    // ================= 卡片 5：封面背景偏好 =================
    UuSettingsCard {
        width: parent.width

        UuChoiceRow {
            objectName: "setting_backgroundSource"
            iconSource: UuTheme.iconUrl("wallpaper")
            title: "设备封面背景来源"
            subtitle: "支持摄影图库、动漫图库、Bing 每日壁纸、自定义 API 与本地图片（无网时优雅回退纯矢量渐变）。"
            selectorMinWidth: 200
            options: root.backgroundSourceOptions
            currentIndex: root.indexForValue(root.backgroundSourceOptions, StreamingPreferences.backgroundSource)
            onOptionSelected: function(idx, opt) {
                if (opt.value === StreamingPreferences.BGS_LOCAL && StreamingPreferences.backgroundImageLocalPath === "") {
                    localBgFileDialog.open()
                    return
                }
                StreamingPreferences.backgroundSource = opt.value
                StreamingPreferences.backgroundSetupCompleted = true
                StreamingPreferences.save()
            }
        }

        UuSettingRowFrame {
            objectName: "setting_backgroundQuickActions"
            showTopDivider: true
            title: "壁纸向导与一键预设"
            subtitle: root.isBingDailyPresetActive
                      ? "当前已启用 Bing 官方每日壁纸预设，可随时手动刷新或切换其他来源。"
                      : "通过背景向导快速切换风格，或一键设为 Bing 官方每日壁纸。"

            Rectangle {
                id: openWizardBtn
                objectName: "btn_openBackgroundWizard"
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(96, wizardBtnText.implicitWidth + 20)
                height: 30
                radius: UuTheme.radiusSm
                color: UuTheme.secondaryButtonBg(true, wizardBtnMouse.pressed, wizardBtnMouse.containsMouse)
                border.width: 1
                border.color: UuTheme.borderControl

                Text {
                    id: wizardBtnText
                    anchors.centerIn: parent
                    text: "选择背景向导…"
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                }

                MouseArea {
                    id: wizardBtnMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.openBackgroundSourceDialogRequested()
                }
            }

            Rectangle {
                id: bingPresetBtn
                objectName: "btn_setBingDailyWallpaper"
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(108, bingPresetText.implicitWidth + 20)
                height: 30
                radius: UuTheme.radiusSm
                color: root.isBingDailyPresetActive
                       ? UuTheme.surfaceSelected
                       : UuTheme.secondaryButtonBg(true, bingPresetMouse.pressed, bingPresetMouse.containsMouse)
                border.width: 1
                border.color: root.isBingDailyPresetActive ? UuTheme.accentPrimary : UuTheme.borderControl

                Text {
                    id: bingPresetText
                    anchors.centerIn: parent
                    text: "设为 Bing 每日壁纸"
                    color: root.isBingDailyPresetActive ? UuTheme.accentPrimary : UuTheme.textPrimary
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                    font.weight: root.isBingDailyPresetActive ? Font.Medium : Font.Normal
                }

                MouseArea {
                    id: bingPresetMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.applyBingDailyWallpaperPreset()
                }
            }

            Rectangle {
                id: refreshBgBtn
                objectName: "btn_refreshBackgroundNow"
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(88, refreshBgText.implicitWidth + 20)
                height: 30
                radius: UuTheme.radiusSm
                color: UuTheme.secondaryButtonBg(root.isNetworkBackgroundSource,
                                                 refreshBgMouse.pressed,
                                                 refreshBgMouse.containsMouse)
                border.width: 1
                border.color: UuTheme.borderControl

                Text {
                    id: refreshBgText
                    anchors.centerIn: parent
                    text: "立即刷新壁纸"
                    color: root.isNetworkBackgroundSource ? UuTheme.textPrimary : UuTheme.textDisabled
                    font.family: UuTheme.fontFamilySans
                    font.pixelSize: UuTheme.fontSizeCaption
                }

                MouseArea {
                    id: refreshBgMouse
                    anchors.fill: parent
                    enabled: root.isNetworkBackgroundSource
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: root.refreshBackgroundRequested()
                }
            }
        }

        UuSettingRowFrame {
            objectName: "setting_backgroundOverlayOpacity"
            showTopDivider: true
            title: "背景遮罩透明度"
            subtitle: "调整背景叠加暗度（0% 为原图，100% 全暗）。"

            Slider {
                id: bgOpacitySlider
                width: 140
                from: 0
                to: 100
                stepSize: 1
                snapMode: Slider.SnapAlways
                value: StreamingPreferences.backgroundOverlayOpacity
                onMoved: StreamingPreferences.backgroundOverlayOpacity = Math.round(value)
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: 40
                horizontalAlignment: Text.AlignRight
                text: Math.round(bgOpacitySlider.value) + "%"
                color: UuTheme.accentPrimary
                font.family: UuTheme.fontFamilyMono
                font.pixelSize: UuTheme.fontSizeCaption
            }
        }

        UuSettingRowFrame {
            objectName: "setting_backgroundImageApi"
            visible: StreamingPreferences.backgroundSource === StreamingPreferences.BGS_API
            showTopDivider: true
            title: "自定义背景图片 API"
            subtitle: "支持图片直链或 Bing 每日壁纸 JSON 接口，留空将回退默认摄影图库。"

            Rectangle {
                width: 220
                height: 32
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: bgApiInput.activeFocus ? 1.5 : 1
                border.color: bgApiInput.activeFocus ? UuTheme.accentPrimary : UuTheme.borderControl

                TextInput {
                    id: bgApiInput
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilyMono
                    font.pixelSize: UuTheme.fontSizeCaption
                    text: StreamingPreferences.backgroundImageApi
                    clip: true
                    selectByMouse: true
                    onEditingFinished: {
                        if (text.trim() !== StreamingPreferences.backgroundImageApi) {
                            StreamingPreferences.backgroundImageApi = text
                            StreamingPreferences.save()
                        }
                    }
                }
            }
        }

        UuActionRow {
            objectName: "setting_backgroundImageLocalPath"
            showTopDivider: true
            title: "本地自定义背景图"
            subtitle: StreamingPreferences.backgroundImageLocalPath !== ""
                      ? StreamingPreferences.backgroundImageLocalPath
                      : "未选择本地图片（支持 JPG / PNG / WebP / BMP）"
            showBrowseButton: true
            actionText: "恢复默认"
            onBrowseClicked: localBgFileDialog.open()
            onActionClicked: {
                StreamingPreferences.resetBackgroundConfiguration()
                StreamingPreferences.save()
            }
        }
    }

    // ================= 卡片 6：关于、版本信息与开源协议 =================
    UuSettingsCard {
        width: parent.width

        UuActionRow {
            objectName: "setting_aboutVersion"
            iconSource: UuTheme.iconUrl("info")
            title: "Moonlight V+ · 版本 " + SystemProperties.versionString
            subtitle: AutoUpdateChecker.customPortableUpdatesDisabled
                      ? "定制便携版已禁用官方覆盖更新，保护当前界面与 _rollback 回滚槽安全。基于 GNU GPL v3.0 开源。"
                      : "基于 AlkaidLab Moonlight V+ 开源项目（GNU GPL v3.0）。"
            statusText: "定制便携版"
        }

        Item {
            width: parent.width
            height: linksFlow.implicitHeight + 24

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: UuTheme.borderDivider
            }

            Flow {
                id: linksFlow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 52
                anchors.rightMargin: 20
                anchors.topMargin: 12
                spacing: 14

                Repeater {
                    model: [
                        { label: "AlkaidLab 官网", url: "https://www.alkaidlab.cn/" },
                        { label: "Bilibili", url: "https://space.bilibili.com/3690974838524514" },
                        { label: "问题反馈 (GitHub)", url: "https://github.com/qiin2333/moonlight-qt/issues/new/choose" },
                        { label: "GPL v3.0 许可证", url: "https://github.com/AlkaidLab/foundation-sunshine/blob/master/LICENSE" },
                        { label: "第三方声明 (NOTICE)", url: "https://github.com/AlkaidLab/foundation-sunshine/blob/master/NOTICE" },
                        { label: "usbipdcpp (LGPL-3.0)", url: "https://github.com/yunsmall/usbipdcpp" }
                    ]

                    Text {
                        id: linkItem
                        required property var modelData
                        text: modelData.label
                        color: UuTheme.accentPrimary
                        font.family: UuTheme.fontFamilySans
                        font.pixelSize: UuTheme.fontSizeCaption
                        font.underline: linkHover.containsMouse

                        MouseArea {
                            id: linkHover
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.openExternal(linkItem.modelData.url)
                        }
                    }
                }
            }
        }
    }

    // ==================== 辅助弹窗（自定义分辨率 / 自定义帧率 / 本地背景图） ====================

    UuDialog {
        id: customResDialog
        title: "自定义串流分辨率"
        primaryText: "确定"
        secondaryText: "取消"
        primaryEnabled: customWInput.acceptableInput && customHInput.acceptableInput

        onOpened: {
            customWInput.text = String(StreamingPreferences.width)
            customHInput.text = String(StreamingPreferences.height)
            customWInput.forceActiveFocus()
        }

        onPrimaryClicked: {
            var w = parseInt(customWInput.text, 10)
            var h = parseInt(customHInput.text, 10)
            if (!isNaN(w) && !isNaN(h) && w >= 256 && w <= 8192 && h >= 256 && h <= 8192) {
                StreamingPreferences.width = w
                StreamingPreferences.height = h
                root.rebuildDisplayModels()
            }
            customResDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "输入自定义宽高（范围 256 – 8192）："
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: 1
                border.color: UuTheme.borderControl
                TextInput {
                    id: customWInput
                    anchors.fill: parent
                    anchors.margins: 8
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilyMono
                    validator: IntValidator { bottom: 256; top: 8192 }
                    inputMethodHints: Qt.ImhDigitsOnly
                }
            }

            Text { text: "×"; color: UuTheme.textSecondary }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                radius: UuTheme.radiusSm
                color: UuTheme.bgCard
                border.width: 1
                border.color: UuTheme.borderControl
                TextInput {
                    id: customHInput
                    anchors.fill: parent
                    anchors.margins: 8
                    verticalAlignment: TextInput.AlignVCenter
                    color: UuTheme.textPrimary
                    font.family: UuTheme.fontFamilyMono
                    validator: IntValidator { bottom: 256; top: 8192 }
                    inputMethodHints: Qt.ImhDigitsOnly
                }
            }
        }
    }

    UuDialog {
        id: customFpsDialog
        title: "自定义目标帧率"
        primaryText: "确定"
        secondaryText: "取消"
        primaryEnabled: customFpsInput.acceptableInput

        onOpened: {
            customFpsInput.text = String(StreamingPreferences.fps)
            customFpsInput.forceActiveFocus()
        }

        onPrimaryClicked: {
            var f = parseInt(customFpsInput.text, 10)
            if (!isNaN(f) && f >= 10 && f <= 9999) {
                StreamingPreferences.fps = f
                root.rebuildDisplayModels()
            }
            customFpsDialog.close()
        }

        Text {
            Layout.fillWidth: true
            text: "输入目标帧率（范围 10 – 9999 FPS）："
            color: UuTheme.textSecondary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeCaption
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            radius: UuTheme.radiusSm
            color: UuTheme.bgCard
            border.width: 1
            border.color: UuTheme.borderControl
            TextInput {
                id: customFpsInput
                anchors.fill: parent
                anchors.margins: 8
                verticalAlignment: TextInput.AlignVCenter
                color: UuTheme.textPrimary
                font.family: UuTheme.fontFamilyMono
                validator: IntValidator { bottom: 10; top: 9999 }
                inputMethodHints: Qt.ImhDigitsOnly
            }
        }
    }

    Platform.FileDialog {
        id: localBgFileDialog
        title: "选择本地背景图片"
        fileMode: Platform.FileDialog.OpenFile
        nameFilters: ["图片文件 (*.jpg *.jpeg *.png *.webp *.bmp)"]
        onAccepted: root.applyLocalBackground(file.toString())
    }

    ImageUtils {
        id: localBgUtils
    }

    UuDialog {
        id: bgErrDialog
        property string messageText: ""
        title: "背景图片无效"
        showSecondaryButton: false
        onPrimaryClicked: bgErrDialog.close()

        Text {
            Layout.fillWidth: true
            text: bgErrDialog.messageText
            color: UuTheme.textPrimary
            font.family: UuTheme.fontFamilySans
            font.pixelSize: UuTheme.fontSizeBody
            wrapMode: Text.WordWrap
        }
    }
}
