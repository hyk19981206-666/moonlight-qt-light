#pragma once

#include "cascademenulayout.h"
#include "overlayrasterwindow.h"
#include "overlaywindowpolicy.h"
#include "streaming/input/gamepadglyphs.h"
#include "streaming/streamruntimecontrollers.h"

#include <QElapsedTimer>
#include <QFont>
#include <QMouseEvent>
#include <QPainter>
#include <QPoint>
#include <QPropertyAnimation>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVariant>
#include <QWheelEvent>
#include <functional>
#include <optional>
#include <vector>

/**
 * OverlayMenuPanel - Modern light-style white rounded 2-level cascade overlay menu.
 *
 * Shared between the windowed 40 dp top control bar ("控制中心") and the
 * fullscreen top-left floating ball. Uses CascadeMenuLayout for anti-clipping
 * positioning (right/left auto-flip, vertical clamping, internal scrolling,
 * multi-monitor negative coordinate support, and hover bridge protection).
 */
class OverlayMenuPanel : public OverlayRasterWindow
{
    Q_OBJECT
public:
    // Keep exact 24-entry MenuAction enum contract for the 2-level stream menu.
    enum class MenuAction
    {
        Quit,
        QuitAndExit,
        ToggleFullScreen,
        ToggleStatsOverlay,
        ToggleMouseMode,
        ToggleCursorHide,
        ToggleHostCursor,
        ToggleMinimize,
        UngrabInput,
        PasteText,
        TogglePointerRegionLock,
        ShowHostFiles,
        SelectRemoteUsbDevice,
        ReleaseRemoteUsbDevice,
        ToggleMicrophone,
        ToggleGamepadMouse,
        SetBitrate,
        SetMenuPlacementTop,
        SetMenuPlacementRight,
        SetMenuPlacementLeft,
        SetMenuPlacementButton,
        SetMenuPlacementDisabled,
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        OpenStylusReplayPanel,
#endif
        MenuActionMax
    };

    enum class LocalAction
    {
        ToggleCompactNetworkOverlay,
        ToggleLocalAudioMute,
        ToggleSystemKeysCapture,
    };

    enum class FileMappingState {
        Unknown,
        Checking,
        Unavailable,
        Available,
        Mounting,
        Open,
        Error
    };

    enum class RemoteUsbState {
        Unavailable,
        Discovering,
        Available,
        Opening,
        Open,
        Stopping,
        Error
    };

    struct RemoteUsbDevice {
        QString id;
        QString label;
        QString detail;
        bool supported = true;
    };

    struct SessionMenuState {
        bool isFullscreen = false;
        bool compactNetworkOverlayVisible = true;
        bool detailedStatsOverlayVisible = false;
        bool localAudioMuted = false;
        bool pointerRegionLocked = false;
        bool systemKeysCaptured = false;
        bool pyrowaveActive = false;
        bool pyrowaveAvailable = false;
        bool sunshineAbrActive = false;

        QString selectedDisplayTarget; // "", "vdd", or physical target string
        QString activeResolution = QStringLiteral("1920x1080");
        bool ignoreAspectRatio = true;
        int activeFps = 60;
        QString activeVideoCodec = QStringLiteral("VCC_AUTO");
        bool enableHdr = false;
        bool enableYuv444 = false;
        QString activeWindowMode = QStringLiteral("WM_FULLSCREEN_DESKTOP");
        QString activeAudioConfig = QStringLiteral("AC_STEREO");
        bool playAudioOnHost = false;
        bool muteOnFocusLoss = false;
    };

    using ActionCallback = std::function<void(MenuAction)>;
    using LocalActionCallback = std::function<void(LocalAction)>;
    using PreferenceChangeCallback =
        std::function<void(const QString& key, const QVariant& value, const QString& label)>;
    using ReconnectCallback = std::function<void(bool confirmed)>;
    using CloseCallback = std::function<void()>;
    using RemoteUsbDeviceCallback = std::function<void(const QString&)>;
    using RemoteUsbReleaseCallback = std::function<void()>;
    using BitrateChangeCallback = std::function<void(int)>;

    explicit OverlayMenuPanel(QWindow* parent = nullptr,
                              OverlayWindowMode windowMode = OverlayWindowMode::Detached);
    ~OverlayMenuPanel() override;

    void setActionCallback(ActionCallback cb) { m_ActionCallback = std::move(cb); }
    void setLocalActionCallback(LocalActionCallback cb) { m_LocalActionCallback = std::move(cb); }
    void setPreferenceChangeCallback(PreferenceChangeCallback cb) { m_PreferenceChangeCallback = std::move(cb); }
    void setReconnectCallback(ReconnectCallback cb) { m_ReconnectCallback = std::move(cb); }
    void setCloseCallback(CloseCallback cb) { m_CloseCallback = std::move(cb); }
    void setImmediateDismissCallback(CloseCallback cb) { m_ImmediateDismissCallback = std::move(cb); }
    void setRemoteUsbDeviceCallback(RemoteUsbDeviceCallback cb) { m_RemoteUsbDeviceCallback = std::move(cb); }
    void setRemoteUsbReleaseCallback(RemoteUsbReleaseCallback cb) { m_RemoteUsbReleaseCallback = std::move(cb); }
    void setBitrateChangeCallback(BitrateChangeCallback cb) { m_BitrateChangeCallback = std::move(cb); }

    // Exposes the cascade secondary window so Session can attach its native owner
    // and treat it as part of the session focus group.
    QWindow* secondaryWindow() const;
    bool containsGlobalPoint(const QPoint& globalPoint) const;

    static QString formatBitrateKbps(int kbps);

    void showAtRightEdge(int parentX, int parentY, int parentW, int parentH,
                         std::optional<QPoint> pointerGlobalPosition = std::nullopt,
                         bool closeWhenPointerOutside = true);
    void showAtLeftEdge(int parentX, int parentY, int parentW, int parentH,
                        std::optional<QPoint> pointerGlobalPosition = std::nullopt,
                        bool closeWhenPointerOutside = true);
    void showAtTopEdge(int parentX, int parentY, int parentW, int parentH,
                       std::optional<QPoint> pointerGlobalPosition = std::nullopt,
                       bool closeWhenPointerOutside = true);
    void showAtCursor(int parentX, int parentY, int parentW, int parentH,
                      const QPoint& cursorPosition, bool pointerTriggered = true);
    void showAtAnchorPoint(int parentX, int parentY, int parentW, int parentH,
                           const QPoint& anchorTopLeft, bool closeWhenPointerOutside = false,
                           bool fullscreenBounds = false);

    void closeMenu();
    void closeMenuImmediately();
    void dismissOnOutsideClick(const QPoint& parentPosition);
    void dismissOnOutsidePointerMove(const QPoint& parentPosition);
    bool isMenuVisible() const { return m_Visible; }
    bool isClosing() const { return m_Closing; }
    bool needsEventProcessing() const { return m_Visible || m_Closing; }

    // Dynamic state synchronization from Session
    void updateSessionMenuState(const SessionMenuState& state);
    void updateMicrophoneState(bool enabled);
    void updateBitrateState(int bitrateKbps,
                            StreamRuntime::BitrateApplyStatus status = StreamRuntime::BitrateApplyStatus::Idle,
                            const QString& statusText = {});
    void updateReconnectPrompt(bool hasPendingChanges, bool confirmExpanded, const QString& summaryText);
    void updateMenuPositionState(MenuAction activePlacementAction);
    void updateGamepadMouseState(bool enabled);
    void updateMouseState(bool absolute, bool localCursor, bool sunshineHost, bool captured);
    void updateFileMappingState(FileMappingState state, const QString& detail);
    void updateRemoteUsbState(bool available,
                              RemoteUsbState state,
                              std::vector<RemoteUsbDevice> devices,
                              const QString& activeDeviceId,
                              const QString& detail);
    void setGamepadHints(bool has, GamepadUiStyle style, bool swapFaceButtons,
                         const QString& quitComboGlyphs);

    // Gamepad navigation
    void gamepadMoveUp();
    void gamepadMoveDown();
    void gamepadSelect();
    void gamepadBack();
    void gamepadAdjustSlider(int direction);

protected:
    void paintOverlay(QPainter& painter) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool event(QEvent* event) override;

private:
    class SubmenuWindow;
    friend class SubmenuWindow;
    friend class Rc3MenuNoShortcutsTest;

    enum class RowKind {
        SubmenuTrigger,
        Action,
        LocalAction,
        Preference,
        GroupHeader,
        Divider,
        BitrateSlider,
        UsbDevice,
        UsbRelease,
        ReconnectTrigger,
    };

    enum class CheckKind {
        None,
        Radio,
        Check,
    };

    struct CascadeRow {
        QString id;
        RowKind kind = RowKind::Action;
        QString iconName;
        QString label;
        QString sublabel;
        QString shortcut;
        QString timingBadge;
        QString timingKey; // "instant", "runtime_bitrate", "next_session"
        bool danger = false;
        bool enabled = true;
        CheckKind checkKind = CheckKind::None;
        bool checked = false;

        QString submenuId;
        MenuAction menuAction = MenuAction::MenuActionMax;
        LocalAction localAction = LocalAction::ToggleCompactNetworkOverlay;
        QString preferenceKey;
        QVariant preferenceValue;
        QString payload; // bitrate kbps or USB device id
        int rowHeight = CascadeMenuLayout::kRowHeightDp;
    };

    enum class SliderZone { None, Minus, Track, Plus };

    struct SliderRowRects {
        QRect value;
        QRect track;
        QRect minus;
        QRect plus;
    };

    enum class BannerButton { None, Primary, Secondary };

    void rebuildPrimaryRows();
    void rebuildActiveSubmenuRows();
    std::vector<CascadeRow> buildSubmenuRows(const QString& submenuId) const;
    int totalRowsHeight(const std::vector<CascadeRow>& rows) const;
    int primaryBannerHeight() const;

    void openSubmenu(const QString& submenuId);
    void closeSubmenu();
    void relayoutPanels();
    QRect resolveScreenBounds(const QPoint& referencePoint) const;
    void showInternal();
    void beginInteraction();
    void schedulePointerOutsideCheck();
    void forceRepaintBoth();
    void forceRepaintPrimary();
    void forceRepaintSubmenu();

    int rowAtPoint(const std::vector<CascadeRow>& rows, int scrollY, int contentWidth,
                   int contentTopPadding, int viewportHeight, const QPoint& localPos) const;
    int rowTopOffset(const std::vector<CascadeRow>& rows, int index) const;
    BannerButton bannerButtonAt(const QPoint& localPos) const;

    void activatePrimaryRow(int index);
    void activateSubmenuRow(int index);

    // Submenu event handlers forwarded from SubmenuWindow
    void paintSubmenuOverlay(QPainter& painter);
    void handleSubmenuMouseMove(QMouseEvent* event);
    void handleSubmenuMousePress(QMouseEvent* event);
    void handleSubmenuMouseRelease(QMouseEvent* event);
    void handleSubmenuWheel(QWheelEvent* event);
    void handleSubmenuLeave();

    // Bitrate slider helpers
    SliderRowRects sliderRowRects(int contentWidth, int itemY) const;
    SliderZone sliderZoneAt(const QPoint& localPos, int rowIdx) const;
    double bitrateFraction() const;
    void setBitrateFromFraction(double fraction);
    void setBitrateKbps(int bitrateKbps);
    void adjustBitrateStep(int direction, int multiplier);
    void commitBitrateNow();

    // Primary & active submenu rows
    std::vector<CascadeRow> m_PrimaryRows;
    std::vector<CascadeRow> m_SubmenuRows;
    QString m_ActiveSubmenuId;
    int m_PrimaryHoveredIndex = -1;
    int m_SubmenuHoveredIndex = -1;
    BannerButton m_HoveredBannerButton = BannerButton::None;
    int m_PrimaryScrollY = 0;
    int m_SubmenuScrollY = 0;
    bool m_GamepadInSubmenu = false;

    // Layout & windows
    OverlayWindowMode m_WindowMode;
    SubmenuWindow* m_SubmenuWindow = nullptr;
    CascadeMenuLayout::Result m_LastLayout;
    int m_ParentX = 0;
    int m_ParentY = 0;
    int m_ParentW = 0;
    int m_ParentH = 0;
    QPoint m_AnchorLogical;
    bool m_FullscreenBounds = false;
    bool m_Visible = false;
    bool m_Closing = false;
    bool m_CloseWhenPointerOutside = false;

    static constexpr int kShadowMargin = 8;
    static constexpr int kPanelVertPadding = 6;

    // Session state mirrored for rendering
    SessionMenuState m_SessionState;
    bool m_MicEnabled = false;
    bool m_AbsoluteMouse = true;
    bool m_LocalCursor = true;
    bool m_SunshineCursorShortcut = false;
    bool m_MouseCaptured = true;
    bool m_GamepadMouseEnabled = false;
    MenuAction m_ActivePlacementAction = MenuAction::SetMenuPlacementButton;
    bool m_HasGamepads = false;
    GamepadUiStyle m_GamepadUiStyle = GamepadUiStyleXbox;
    bool m_SwapFaceButtons = false;
    QString m_QuitComboGlyphs;
    FileMappingState m_FileMappingState = FileMappingState::Unknown;
    QString m_FileMappingDetail;
    bool m_RemoteUsbAvailable = false;
    RemoteUsbState m_RemoteUsbState = RemoteUsbState::Unavailable;
    std::vector<RemoteUsbDevice> m_RemoteUsbDevices;
    QString m_RemoteUsbActiveDeviceId;
    QString m_RemoteUsbDetail;

    // Bitrate slider & status state
    int m_BitrateKbps = 20000;
    int m_CommittedBitrateKbps = 20000;
    StreamRuntime::BitrateApplyStatus m_BitrateStatus = StreamRuntime::BitrateApplyStatus::Idle;
    QString m_BitrateStatusText;
    QTimer m_BitrateCommitTimer;
    bool m_SliderDragging = false;
    SliderZone m_SliderPressedZone = SliderZone::None;
    SliderZone m_SliderHotZone = SliderZone::None;
    qreal m_WheelAccum = 0.0;
    QElapsedTimer m_SliderAdjustClock;
    int m_SliderAdjustStreak = 0;

    // Non-hot-swap reconnect confirmation banner state
    bool m_HasPendingReconnectChanges = false;
    bool m_ReconnectConfirmExpanded = false;
    QString m_ReconnectSummaryText;

    // Callbacks
    ActionCallback m_ActionCallback;
    LocalActionCallback m_LocalActionCallback;
    PreferenceChangeCallback m_PreferenceChangeCallback;
    ReconnectCallback m_ReconnectCallback;
    CloseCallback m_CloseCallback;
    CloseCallback m_ImmediateDismissCallback;
    RemoteUsbDeviceCallback m_RemoteUsbDeviceCallback;
    RemoteUsbReleaseCallback m_RemoteUsbReleaseCallback;
    BitrateChangeCallback m_BitrateChangeCallback;

    // Typography
    QFont m_LabelFont;
    QFont m_SublabelFont;
    QFont m_DetailFont;
    QFont m_HeaderFont;
    QFont m_BadgeFont;

    // Timers & animations
    QElapsedTimer m_ShowTimer;
    QTimer m_LeaveTimer;
    QTimer m_HoverSwitchTimer;
    QString m_PendingHoverSubmenuId;
    QPropertyAnimation* m_OpacityAnim = nullptr;
};
