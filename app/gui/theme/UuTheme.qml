pragma Singleton
import QtQuick

QtObject {
    id: root

    // =========================================================================
    // 1. Measured Tokens (Terra 实测色值与逻辑尺寸)
    // =========================================================================

    // Measured Colors
    readonly property color bgContent: "#F7FBFE"
    readonly property color bgSidebar: "#F0F5F8"
    readonly property color bgSidebarSelected: "#E4E9EC"
    readonly property color bgCard: "#FFFFFF"
    readonly property color borderDivider: "#E5E5E5"
    readonly property color accentPrimary: "#3B7EEF"
    readonly property color textPrimary: "#191A1C"
    readonly property color bgConnectionBanner: "#DEEFFF"
    readonly property color bgControlMenu: "#F6F8F7"

    // Measured Logical Dimensions (dp; 1 dp = 1 QML logical px)
    readonly property int windowWidth: 920
    readonly property int windowHeight: 680
    readonly property int titleBarHeight: 48
    readonly property int sidebarWidth: 240
    readonly property int contentStartX: 280
    readonly property int contentPaddingX: 40
    readonly property int streamWindowWidth: 1536
    readonly property int streamWindowHeight: 904
    readonly property int streamTitleBarHeight: 40
    readonly property int floatingBallCollapsedWidth: 12
    readonly property int floatingBallCollapsedHeight: 44
    readonly property int floatingBallExpandedSize: 44
    readonly property int floatingMenuAnchorX: 52
    readonly property int floatingMenuAnchorY: 4
    readonly property int menuWidth: 256
    readonly property int menuMaxHeight: 361
    readonly property int menuRowHeight: 32
    readonly property int networkOverlayWidth: 96
    readonly property int networkOverlayHeight: 136

    // =========================================================================
    // 2. Estimated Tokens (基于实测截图推导的次级色、状态色、圆角、阴影、字号)
    // =========================================================================

    // Estimated Semantic Colors
    readonly property color textSecondary: "#5A6068"
    readonly property color textMuted: "#8A9099"
    readonly property color textDisabled: "#B2B7BF"
    readonly property color textOnAccent: "#FFFFFF"
    readonly property color textDanger: "#C94A52"
    readonly property color borderCard: "#E6E7E9"
    readonly property color borderControl: "#D5D9DF"
    readonly property color borderDashed: "#DCE1E6"
    readonly property color statusOnlineBg: "#191919"
    readonly property color statusOnlineDot: "#16E294"
    readonly property color statusOfflineBg: "#E4E7EB"
    readonly property color statusOfflineText: "#757A82"
    readonly property color statusWarning: "#E69B24"
    readonly property color statusDanger: "#D9434E"
    readonly property color statusSuccess: "#16A34A"
    readonly property color switchOffTrack: "#8E9299"
    readonly property color switchThumb: "#FFFFFF"
    readonly property color keycapBg: "#E0F0FF"
    readonly property color keycapText: "#3B7EEF"
    readonly property color networkOverlayBg: "#1B1F26"
    readonly property color networkOverlayText: "#FFFFFF"

    // Dialog / Dropdown / More-Tools Semantic Light Tokens (RC3)
    readonly property color accentPrimaryDialog: "#3A7BFB"
    readonly property color accentDialogDisabled: "#C8CFD6"
    readonly property color bgDialogFooter: "#F7FBFC"
    readonly property color bgModalBackdrop: Qt.rgba(0.098, 0.102, 0.110, 0.38)
    readonly property color bgDropdownHover: "#F7F8FA"
    readonly property color bgMoreToolsActiveRow: "#F0F5F8"
    readonly property color borderMoreToolsRow: "#DFE4E7"
    readonly property color warningBg: "#FFF8EB"
    readonly property color warningBorder: "#F3D19E"
    readonly property color dangerBg: "#FEF2F2"
    readonly property color dangerBorder: "#F5C2C7"
    readonly property color bgInput: "#FFFFFF"
    readonly property color bgInputHover: "#F7F8FA"

    // Estimated Interactive State Colors (Normal / Hover / Pressed / Disabled / Selected / Focus)
    readonly property color accentHover: "#2F6FE0"
    readonly property color accentPressed: "#245EC7"
    readonly property color accentDisabled: "#A9C5F7"
    readonly property color sidebarItemHover: "#E9EEF2"
    readonly property color sidebarItemPressed: "#DDE4E9"
    readonly property color sidebarItemDisabled: "#F0F5F8"
    readonly property color surfaceHover: "#F1F5F9"
    readonly property color surfacePressed: "#E6ECF2"
    readonly property color surfaceSelected: "#EBF2FA"
    readonly property color surfaceDisabled: "#F7F9FB"
    readonly property color buttonSecondaryNormal: "#FFFFFF"
    readonly property color buttonSecondaryHover: "#F4F7FA"
    readonly property color buttonSecondaryPressed: "#E9EEF3"
    readonly property color buttonSecondaryDisabled: "#F6F8FA"
    readonly property color dangerHoverBg: "#FDECEC"
    readonly property color dangerPressedBg: "#FAD9D9"
    readonly property color windowCloseHoverBg: "#E81123"
    readonly property color windowClosePressedBg: "#C50F1F"
    readonly property color windowCloseHoverFg: "#FFFFFF"
    readonly property color focusRingColor: "#3B7EEF"
    readonly property int focusRingWidth: 2
    readonly property int focusRingOffset: 2

    // Radii (dp)
    readonly property int radiusSm: 4
    readonly property int radiusDropdown: 6
    readonly property int radiusMd: 8
    readonly property int radiusLg: 12
    readonly property int radiusPill: 999

    // Shadows
    readonly property color shadowCardColor: "#191A1C"
    readonly property real shadowCardOpacity: 0.04
    readonly property int shadowCardBlur: 8
    readonly property int shadowCardOffsetY: 2
    readonly property color shadowMenuColor: "#191A1C"
    readonly property real shadowMenuOpacity: 0.12
    readonly property int shadowMenuBlur: 16
    readonly property int shadowMenuOffsetY: 4

    // Typography (始终配合 font.pixelSize 使用，避免 4K 200% DPI 下双重放大)
    readonly property string fontFamilySans: "Microsoft YaHei UI"
    readonly property string fontFamilyMono: "Consolas"
    readonly property int fontSizePageTitle: 24
    readonly property int fontSizeSectionTitle: 16
    readonly property int fontSizeBody: 14
    readonly property int fontSizeCaption: 12
    readonly property int fontSizeMicro: 11

    // Spacing & Layout Metrics (dp)
    readonly property int spaceXs: 4
    readonly property int spaceSm: 8
    readonly property int spaceMd: 12
    readonly property int spaceLg: 16
    readonly property int spaceXl: 24
    readonly property int cardRowMinHeight: 56
    readonly property int sidebarRowHeight: 38
    readonly property int sidebarIndicatorWidth: 3
    readonly property int sidebarIndicatorHeight: 16
    readonly property int tabBarHeight: 36
    readonly property int tabUnderlineWidth: 20
    readonly property int tabUnderlineHeight: 2
    readonly property int switchWidth: 40
    readonly property int switchHeight: 22
    readonly property int dialogButtonHeight: 34
    readonly property int dialogFooterHeight: 62
    readonly property int dropdownIndicatorWidth: 3
    readonly property int dropdownIndicatorHeight: 16

    // Icon Metrics
    readonly property int iconSizeSm: 16
    readonly property int iconSizeMd: 18
    readonly property int iconSizeLg: 20
    readonly property int iconSizeXl: 24
    readonly property real iconStrokeWidth: 1.5

    // Brand Placeholder Interface (禁止任何 UU 品牌图标或 VIP 标识)
    readonly property string brandIconPlaceholderPath: "qrc:/res/moonlight.svg"
    readonly property string brandDisplayName: "Moonlight V+"

    // =========================================================================
    // 3. Tunable Tokens (动画时长、悬停延时与半透明毛玻璃可调常量)
    // =========================================================================

    readonly property int durationFastMs: 120
    readonly property int durationNormalMs: 180
    readonly property int durationSlowMs: 260
    readonly property int menuHoverOpenDelayMs: 180
    readonly property int menuAutoHideDelayMs: 350
    readonly property int floatingBallAutoHideDelayMs: 2000
    readonly property real floatingBallOpacityIdle: 0.65
    readonly property real floatingBallOpacityActive: 0.92
    readonly property real menuSurfaceAlpha: 0.96
    readonly property int menuBlurRadius: 16
    readonly property real networkOverlayBgAlpha: 0.72
    readonly property int streamBannerBlurRadius: 12

    // =========================================================================
    // 4. Helper Functions (状态色解析与半透明工具)
    // =========================================================================

    function withAlpha(baseColor, alpha) {
        return Qt.rgba(baseColor.r, baseColor.g, baseColor.b, alpha)
    }

    function iconUrl(iconName) {
        return Qt.resolvedUrl("qrc:/res/uu/icons/" + iconName + ".svg")
    }

    function accentStateColor(enabled, pressed, hovered) {
        if (!enabled) {
            return accentDisabled
        }
        if (pressed) {
            return accentPressed
        }
        if (hovered) {
            return accentHover
        }
        return accentPrimary
    }

    function sidebarItemBg(enabled, selected, pressed, hovered) {
        if (!enabled) {
            return sidebarItemDisabled
        }
        if (selected) {
            return bgSidebarSelected
        }
        if (pressed) {
            return sidebarItemPressed
        }
        if (hovered) {
            return sidebarItemHover
        }
        return "transparent"
    }

    function surfaceItemBg(enabled, selected, pressed, hovered) {
        if (!enabled) {
            return surfaceDisabled
        }
        if (pressed) {
            return surfacePressed
        }
        if (hovered) {
            return surfaceHover
        }
        if (selected) {
            return surfaceSelected
        }
        return bgCard
    }

    function secondaryButtonBg(enabled, pressed, hovered) {
        if (!enabled) {
            return buttonSecondaryDisabled
        }
        if (pressed) {
            return buttonSecondaryPressed
        }
        if (hovered) {
            return buttonSecondaryHover
        }
        return buttonSecondaryNormal
    }

    function dialogPrimaryButtonBg(enabled, pressed, hovered) {
        if (!enabled) {
            return accentDialogDisabled
        }
        if (pressed) {
            return accentPressed
        }
        if (hovered) {
            return accentHover
        }
        return accentPrimaryDialog
    }

    function dangerButtonBg(enabled, pressed, hovered) {
        if (!enabled) {
            return accentDialogDisabled
        }
        if (pressed) {
            return windowClosePressedBg
        }
        if (hovered) {
            return windowCloseHoverBg
        }
        return statusDanger
    }
}
