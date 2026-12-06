#pragma once

#include "streaming/video/streamviewportgeometry.h"

#include <QSet>
#include <QtGlobal>

#include <atomic>
#include <cstdint>
#include <optional>

namespace StreamOverlayInput {

inline constexpr uint32_t kDefaultRelativeHotzoneDwellMs = 250;
inline constexpr uint32_t kDefaultEdgeReopenCooldownMs = 500;
inline constexpr uint32_t kLeftMouseButtonMask = 1u;

enum class OverlayInputState {
    StreamingRemote,
    LocalHotzoneHover,
    OverlayMenuOpen,
    ClosingAndSettling,
    BackgroundOrInvalidated,
};

enum class MouseInputMode {
    Relative,
    AbsoluteVideo,
    AbsoluteLocal,
};

enum class SysKeysCaptureMode {
    Off,
    Fullscreen,
    Always,
};

enum class FocusTarget {
    StreamWindow,
    ControlBar,
    FloatingBall,
    OverlayMenuPrimary,
    OverlayMenuSecondary,
    ExternalApp,
};

enum class CloseTrigger {
    ActionItem,
    OutsideClickPress,
    OutsideClickRelease,
    EscapeKey,
    ShortcutToggle,
    FocusLost,
    SessionInvalidated,
};

enum class InvalidationReason {
    Reconnect,
    WindowDestroyed,
    SessionEnded,
};

struct CaptureSnapshot {
    bool wasCaptured = false;
    MouseInputMode mouseMode = MouseInputMode::AbsoluteLocal;
    bool relativeModeActive = false;
    bool pointerRegionLocked = false;
    bool localCursorVisible = true;
    SysKeysCaptureMode sysKeysMode = SysKeysCaptureMode::Off;
    bool windowMouseGrabbed = false;
    bool fakeCaptureActive = false;
};

// Single-slot, mutex-free mailbox. The SDL window thread owns open/close
// and consumes requests. A producer never reads an SDL/Qt window pointer.
class WindowRaiseMailbox
{
public:
    uint64_t open()
    {
        const uint64_t next = ((m_State.load(std::memory_order_relaxed) >> 2) + 1) << 2;
        m_State.store(next | kOpen, std::memory_order_release);
        return next >> 2;
    }
    void close()
    {
        m_State.fetch_and(~(kOpen | kPending), std::memory_order_acq_rel);
    }
    uint64_t epoch() const
    {
        const auto state = m_State.load(std::memory_order_acquire);
        return (state & kOpen) ? state >> 2 : 0;
    }
    bool enqueue(uint64_t epoch)
    {
        if (!epoch) {
            return false;
        }
        uint64_t state = (epoch << 2) | kOpen;
        return m_State.compare_exchange_strong(state, state | kPending, std::memory_order_acq_rel);
    }
    bool take(uint64_t epoch)
    {
        if (!epoch) {
            return false;
        }
        uint64_t state = (epoch << 2) | kOpen | kPending;
        return m_State.compare_exchange_strong(state, state & ~kPending, std::memory_order_acq_rel);
    }
private:
    static constexpr uint64_t kOpen = 2;
    static constexpr uint64_t kPending = 1;
    std::atomic<uint64_t> m_State{0};
};

struct WindowFocusFacts {
    bool visible = false;
    bool minimized = false;
    bool enabled = false;
    bool keyboardFocus = false;
    FocusTarget foreground = FocusTarget::ExternalApp;
    bool foregroundKnown = false;

    bool streamReady() const
    {
        return visible && !minimized && enabled && keyboardFocus &&
               foregroundKnown && foreground == FocusTarget::StreamWindow;
    }
};

// Used by both the SDL event and timer paths. Only the caller's explicit
// request can raise a window; timer wakeups can only observe it.
class WindowReturnSettle
{
public:
    static constexpr uint32_t kBudgetMs = 220;
    static constexpr int kPollMs = 16;

    bool begin(uint64_t epoch)
    {
        if (!epoch || m_Epoch) {
            return false;
        }
        m_Epoch = epoch;
        return true;
    }
    void start(uint32_t now)
    {
        if (m_Epoch && !m_Start) {
            m_Start = now;
        }
    }
    bool expired(uint32_t now) const { return m_Start && now - *m_Start >= kBudgetMs; }
    bool settling() const { return m_Start.has_value(); }
    bool shouldSample(uint32_t now, bool fromEvent)
    {
        if (!m_Epoch || (!fromEvent && m_LastSample && now - *m_LastSample < kPollMs)) {
            return false;
        }
        m_LastSample = now;
        return true;
    }
    uint64_t epoch() const { return m_Epoch; }
    void clear() { m_Epoch = 0; m_Start.reset(); m_LastSample.reset(); }
private:
    uint64_t m_Epoch = 0;
    std::optional<uint32_t> m_Start;
    std::optional<uint32_t> m_LastSample;
};

struct InputEventCounts {
    uint64_t received = 0;
    uint64_t allowed = 0;
};

struct InputDiagnostics {
    uint64_t generation = 0;
    uint64_t focusEvents = 0;
    uint64_t streamFocusGains = 0;
    uint64_t streamFocusLosses = 0;
    uint64_t externalFocusLosses = 0;
    uint64_t lastStreamGainSequence = 0;
    uint64_t lastStreamLossSequence = 0;
    uint64_t lastExternalLossSequence = 0;
    OverlayInputState state = OverlayInputState::StreamingRemote;
    FocusTarget focusTarget = FocusTarget::StreamWindow;
    bool streamWindowFocused = false;
    bool windowVisible = false;
    bool windowMinimized = false;
    bool userCaptureSuspended = false;
    bool focusCapturePending = false;
    CaptureSnapshot capture;
    InputEventCounts keyboard;
    InputEventCounts mouseButton;
    InputEventCounts mouseMotion;
    InputEventCounts mouseWheel;
};

struct InputActionPlan {
    bool forwardToRemote = false;
    bool consumedLocally = false;
    bool allowHotkeyDispatch = false;

    bool shouldOpenMenu = false;
    bool shouldCloseMenu = false;
    bool shouldExpandFloatingBall = false;
    bool shouldCollapseFloatingBall = false;

    bool shouldReleaseCapture = false;
    bool shouldRestoreCapture = false;
    bool shouldNotifyFocusLost = false;
    bool shouldFlushMotion = false;
    bool shouldShowLocalCursor = false;

    bool shouldRaiseAllRemoteKeys = false;
    uint32_t remoteButtonsToReleaseMask = 0;

    bool shouldMuteAudio = false;
    bool shouldUnmuteAudio = false;
    bool shouldHideOverlays = false;
    bool shouldSyncOverlays = false;

    std::optional<CaptureSnapshot> captureSnapshotToRestore;
    // Focus return and click-to-recapture require the real stream window.
    // Each request can be applied only once, even if the action is replayed.
    std::optional<uint64_t> streamCaptureRequestId;
};

// Pure deterministic 5-state overlay input and focus state machine.
// Independent of SDL_Window / Qt widgets so it can be linked and tested directly.
class StreamOverlayInputController
{
public:
    StreamOverlayInputController();

    // Configuration & environment synchronization
    void setViewportLayout(const StreamViewportGeometry::ViewportLayout& layout);
    const StreamViewportGeometry::ViewportLayout& viewportLayout() const { return m_Layout; }

    void setMouseMode(MouseInputMode mode);
    MouseInputMode mouseMode() const { return m_MouseMode; }

    void setCaptureState(bool captured,
                         bool relativeModeActive,
                         bool pointerRegionLocked,
                         bool localCursorVisible,
                         SysKeysCaptureMode sysKeysMode);
    void setCaptureState(const CaptureSnapshot& snapshot);
    InputDiagnostics diagnostics() const;
    bool isRemoteCaptureActive() const { return m_RemoteCaptureActive; }

    void setMuteOnFocusLoss(bool enabled) { m_MuteOnFocusLoss = enabled; }
    void setRelativeHotzoneDwellMs(uint32_t dwellMs) { m_RelativeHotzoneDwellMs = dwellMs; }
    uint32_t relativeHotzoneDwellMs() const { return m_RelativeHotzoneDwellMs; }
    void setVirtualCursorPosition(int x, int y);
    QPoint virtualCursorPosition() const { return QPoint(m_VirtualCursorX, m_VirtualCursorY); }

    // State queries
    OverlayInputState state() const { return m_State; }
    FocusTarget focusTarget() const { return m_FocusTarget; }
    uint64_t sessionGeneration() const { return m_SessionGeneration; }
    uint32_t lastMenuCloseTicks() const { return m_MenuCloseTicks; }
    bool wasCapturedBeforeMenu() const { return m_WasCapturedBeforeMenu; }
    bool isCaptureRestoreDeferred() const { return m_DeferCaptureRestore; }
    bool isWindowForeground() const { return m_WindowForeground; }
    bool isWindowVisible() const { return m_WindowVisible && !m_WindowMinimized && m_SessionValid; }
    bool isAudioMutedForFocusLoss() const { return m_AudioMutedForFocusLoss; }
    uint32_t remotePressedButtonsMask() const { return m_RemotePressedButtonsMask; }
    int remotePressedKeyCount() const { return m_RemotePressedKeys.size(); }

    static bool isSessionFocusTarget(FocusTarget target);

    // Explicit menu transitions
    InputActionPlan openMenu(uint32_t nowTicks);
    InputActionPlan requestCloseMenu(CloseTrigger trigger,
                                     uint32_t nowTicks,
                                     bool deferUntilWindowSettled = false);
    InputActionPlan completeMenuClose(uint64_t generation, uint32_t nowTicks);
    InputActionPlan cancelDeferredCaptureRestoreForUngrab();
    // Call after the hotkey handler has toggled capture, raised keys, and synced readback.
    InputActionPlan onUserCaptureToggled();

    // Apply synchronously with a fresh check of the native stream window.
    // Handler supplies setCaptureActive(bool) and CaptureSnapshot captureSnapshot() const.
    template <typename Handler>
    bool applyStreamCaptureRestore(const InputActionPlan& plan, Handler& handler,
                                   bool streamWindowReady)
    {
        if (!plan.shouldRestoreCapture || !plan.streamCaptureRequestId ||
            plan.streamCaptureRequestId != m_StreamCaptureRequestId) {
            return false;
        }
        m_StreamCaptureRequestId.reset();
        if (!streamWindowReady || !canRestoreStreamCaptureNow()) {
            return false;
        }
        if (m_RemoteCaptureActive) {
            m_FocusCaptureIntent.reset();
            return false;
        }
        // Outside minimize recovery, retain the existing one-shot focus
        // restore semantics (including intentional non-capture).
        if (!m_MinimizeWindowEpoch) {
            m_FocusCaptureIntent.reset();
            handler.setCaptureActive(true);
            setCaptureState(handler.captureSnapshot());
            return true;
        }
        handler.setCaptureActive(true);
        setCaptureState(handler.captureSnapshot());
        // Request IDs are one-shot, not the intent itself. A failed native
        // grab must not masquerade as recovery or destroy the bounded retry.
        if (m_RemoteCaptureActive) {
            m_FocusCaptureIntent.reset();
            return true;
        }
        return false;
    }

    // Explicit minimize snapshots are taken before native capture can drop.
    // Window epoch fences delayed observations/clicks; generation fences all
    // controller state across stream reconnects.
    InputActionPlan beginMinimizeReturn(uint64_t windowEpoch, uint32_t nowTicks);
    InputActionPlan reconcileMinimizeReturn(uint64_t windowEpoch, const WindowFocusFacts& facts,
                                          uint32_t nowTicks);
    void finishMinimizeReturn(uint64_t windowEpoch, bool allowLocalClick);
    bool hasMinimizeReturn(uint64_t windowEpoch) const
    {
        return windowEpoch && m_MinimizeWindowEpoch == windowEpoch;
    }

    // Window / focus / generation lifecycle
    InputActionPlan onFocusChanged(FocusTarget target, uint32_t nowTicks);
    InputActionPlan onWindowVisibilityChanged(bool visible, bool minimized, uint32_t nowTicks);
    InputActionPlan onWindowStateSettled(uint64_t generation,
                                         const StreamViewportGeometry::ViewportLayout& newLayout,
                                         uint32_t nowTicks);
    InputActionPlan invalidateSession(InvalidationReason reason, uint32_t nowTicks);
    InputActionPlan beginNewSessionGeneration(const StreamViewportGeometry::ViewportLayout& layout,
                                              bool foreground,
                                              bool visible);

    // Input events
    InputActionPlan handleMouseMotion(int clientX,
                                      int clientY,
                                      int relX,
                                      int relY,
                                      uint32_t heldButtonsMask,
                                      bool modifiersHeld,
                                      uint32_t nowTicks);
    InputActionPlan handleMouseButton(uint32_t buttonMaskBit,
                                      bool pressed,
                                      int clientX,
                                      int clientY,
                                      bool insideMenuPanel,
                                      bool insideControlBarOrBall,
                                      bool modifiersHeld,
                                      uint32_t nowTicks,
                                      bool allowCaptureClick = true,
                                      uint64_t focusedWindowEpoch = 0);
    InputActionPlan handleMouseWheel(int clientX, int clientY, bool insideMenuPanel);
    InputActionPlan handleKeyEvent(uint32_t keyId,
                                   bool pressed,
                                   bool isEscape,
                                   bool isOverlayToggleShortcut,
                                   bool isMoonlightSpecialCombo,
                                   uint32_t nowTicks = 0);

private:
    struct FocusCaptureIntent {
        uint64_t generation;
        bool remoteInputAllowed;
        CaptureSnapshot capture;
    };

    bool canRestoreCaptureNow() const;
    bool canRestoreStreamCaptureNow() const;
    CaptureSnapshot currentCapture() const;
    void requestStreamCapture(InputActionPlan& plan);
    void clearFocusCaptureIntent();
    void suspendRemoteInput(InputActionPlan& plan, uint32_t nowTicks);
    void resumeRemoteInput(InputActionPlan& plan);
    static void allowRemoteInput(InputActionPlan& plan, InputEventCounts& counts);
    void populateRemoteInputRelease(InputActionPlan& plan);
    void resetRelativeHotzoneDwell();
    bool isInRelativeHotzone(int x, int y) const;
    bool isInAbsoluteLocalChrome(int x, int y) const;
    void finishClosingAndRestoreIfAllowed(InputActionPlan& plan, uint32_t nowTicks);

    OverlayInputState m_State = OverlayInputState::StreamingRemote;
    FocusTarget m_FocusTarget = FocusTarget::StreamWindow;
    StreamViewportGeometry::ViewportLayout m_Layout;

    MouseInputMode m_MouseMode = MouseInputMode::AbsoluteLocal;
    bool m_RemoteCaptureActive = true;
    bool m_RelativeModeActive = false;
    bool m_PointerRegionLocked = false;
    bool m_WindowMouseGrabbed = false;
    bool m_FakeCaptureActive = false;
    bool m_LocalCursorVisible = true;
    SysKeysCaptureMode m_SysKeysMode = SysKeysCaptureMode::Off;

    bool m_WindowForeground = true;
    bool m_StreamWindowFocused = true;
    bool m_WindowVisible = true;
    bool m_WindowMinimized = false;
    bool m_SessionValid = true;
    bool m_MuteOnFocusLoss = false;
    bool m_AudioMutedForFocusLoss = false;

    uint64_t m_SessionGeneration = 1;
    uint32_t m_MenuCloseTicks = 0;
    bool m_HasMenuCloseTicks = false;
    bool m_WasCapturedBeforeMenu = false;
    bool m_DeferCaptureRestore = false;
    std::optional<CaptureSnapshot> m_PreMenuSnapshot;
    bool m_UserCaptureSuspended = false;
    std::optional<FocusCaptureIntent> m_FocusCaptureIntent;
    uint64_t m_MinimizeWindowEpoch = 0;
    uint64_t m_LastStreamCaptureRequestId = 0;
    std::optional<uint64_t> m_StreamCaptureRequestId;
    bool m_CaptureClickPending = false;
    InputDiagnostics m_Diagnostics;

    // Anti-stuck-input and anti-click-through ledgers
    uint32_t m_RemotePressedButtonsMask = 0;
    uint32_t m_LocallyConsumedButtonsMask = 0;
    QSet<uint32_t> m_RemotePressedKeys;
    QSet<uint32_t> m_LocallyConsumedKeys;

    // Relative-mode virtual pointer and dwell tracking for local hotzone entry
    uint32_t m_RelativeHotzoneDwellMs = kDefaultRelativeHotzoneDwellMs;
    int m_VirtualCursorX = 0;
    int m_VirtualCursorY = 0;
    bool m_VirtualCursorInitialized = false;
    bool m_HotzoneDwellActive = false;
    uint32_t m_HotzoneDwellStartTicks = 0;
    bool m_FloatingBallExpanded = false;
};

} // namespace StreamOverlayInput
