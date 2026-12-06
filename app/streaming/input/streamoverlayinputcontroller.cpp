#include "streamoverlayinputcontroller.h"

namespace StreamOverlayInput {

StreamOverlayInputController::StreamOverlayInputController() = default;

bool StreamOverlayInputController::isSessionFocusTarget(FocusTarget target)
{
    switch (target) {
    case FocusTarget::StreamWindow:
    case FocusTarget::ControlBar:
    case FocusTarget::FloatingBall:
    case FocusTarget::OverlayMenuPrimary:
    case FocusTarget::OverlayMenuSecondary:
        return true;
    case FocusTarget::ExternalApp:
    default:
        return false;
    }
}

void StreamOverlayInputController::setViewportLayout(
    const StreamViewportGeometry::ViewportLayout& layout)
{
    m_Layout = layout;
    if (m_Layout.clientRect.isValid()) {
        if (!m_VirtualCursorInitialized) {
            m_VirtualCursorX = m_Layout.clientRect.center().x();
            m_VirtualCursorY = m_Layout.clientRect.center().y();
            m_VirtualCursorInitialized = true;
        } else {
            m_VirtualCursorX = qBound(0, m_VirtualCursorX, qMax(0, m_Layout.clientRect.width() - 1));
            m_VirtualCursorY = qBound(0, m_VirtualCursorY, qMax(0, m_Layout.clientRect.height() - 1));
        }
    }
}

void StreamOverlayInputController::setMouseMode(MouseInputMode mode)
{
    if (m_MouseMode == mode) {
        return;
    }
    m_MouseMode = mode;
    clearFocusCaptureIntent();
    resetRelativeHotzoneDwell();
}

void StreamOverlayInputController::setCaptureState(bool captured,
                                                   bool relativeModeActive,
                                                   bool pointerRegionLocked,
                                                   bool localCursorVisible,
                                                   SysKeysCaptureMode sysKeysMode)
{
    m_RemoteCaptureActive = captured;
    m_RelativeModeActive = relativeModeActive;
    m_PointerRegionLocked = pointerRegionLocked;
    m_LocalCursorVisible = localCursorVisible;
    m_SysKeysMode = sysKeysMode;
}

void StreamOverlayInputController::setCaptureState(const CaptureSnapshot& snapshot)
{
    setMouseMode(snapshot.mouseMode);
    setCaptureState(snapshot.wasCaptured, snapshot.relativeModeActive,
                    snapshot.pointerRegionLocked, snapshot.localCursorVisible, snapshot.sysKeysMode);
    m_WindowMouseGrabbed = snapshot.windowMouseGrabbed;
    m_FakeCaptureActive = snapshot.fakeCaptureActive;
}

CaptureSnapshot StreamOverlayInputController::currentCapture() const
{
    return {m_RemoteCaptureActive, m_MouseMode, m_RelativeModeActive,
            m_PointerRegionLocked, m_LocalCursorVisible, m_SysKeysMode, m_WindowMouseGrabbed,
            m_FakeCaptureActive};
}

InputDiagnostics StreamOverlayInputController::diagnostics() const
{
    InputDiagnostics result = m_Diagnostics;
    result.generation = m_SessionGeneration;
    result.state = m_State;
    result.focusTarget = m_FocusTarget;
    result.streamWindowFocused = m_StreamWindowFocused;
    result.windowVisible = m_WindowVisible;
    result.windowMinimized = m_WindowMinimized;
    result.userCaptureSuspended = m_UserCaptureSuspended;
    result.focusCapturePending = m_StreamCaptureRequestId.has_value() ||
        (m_FocusCaptureIntent && m_FocusCaptureIntent->remoteInputAllowed &&
         m_FocusCaptureIntent->capture.wasCaptured);
    result.capture = currentCapture();
    return result;
}

void StreamOverlayInputController::setVirtualCursorPosition(int x, int y)
{
    if (m_Layout.clientRect.isValid()) {
        m_VirtualCursorX = qBound(0, x, qMax(0, m_Layout.clientRect.width() - 1));
        m_VirtualCursorY = qBound(0, y, qMax(0, m_Layout.clientRect.height() - 1));
    } else {
        m_VirtualCursorX = x;
        m_VirtualCursorY = y;
    }
    m_VirtualCursorInitialized = true;
}

bool StreamOverlayInputController::canRestoreCaptureNow() const
{
    return isWindowVisible() &&
           m_WindowForeground &&
           isSessionFocusTarget(m_FocusTarget);
}

bool StreamOverlayInputController::canRestoreStreamCaptureNow() const
{
    return canRestoreCaptureNow() && m_StreamWindowFocused && !m_UserCaptureSuspended &&
           (m_State == OverlayInputState::StreamingRemote ||
            m_State == OverlayInputState::LocalHotzoneHover);
}

void StreamOverlayInputController::requestStreamCapture(InputActionPlan& plan)
{
    m_StreamCaptureRequestId = ++m_LastStreamCaptureRequestId;
    plan.streamCaptureRequestId = m_StreamCaptureRequestId;
    plan.shouldRestoreCapture = true;
    plan.shouldFlushMotion = true;
}

void StreamOverlayInputController::clearFocusCaptureIntent()
{
    m_MinimizeWindowEpoch = 0;
    m_FocusCaptureIntent.reset();
    m_StreamCaptureRequestId.reset();
    m_CaptureClickPending = false;
}

void StreamOverlayInputController::allowRemoteInput(InputActionPlan& plan, InputEventCounts& counts)
{
    plan.forwardToRemote = true;
    ++counts.allowed;
}

void StreamOverlayInputController::populateRemoteInputRelease(InputActionPlan& plan)
{
    // The handler also balances keys that never entered the overlay ledger.
    plan.shouldRaiseAllRemoteKeys = true;
    m_RemotePressedKeys.clear();

    if (m_RemotePressedButtonsMask != 0) {
        plan.remoteButtonsToReleaseMask = m_RemotePressedButtonsMask;
        m_RemotePressedButtonsMask = 0;
    }
}

void StreamOverlayInputController::resetRelativeHotzoneDwell()
{
    m_HotzoneDwellActive = false;
    m_HotzoneDwellStartTicks = 0;
}

bool StreamOverlayInputController::isInRelativeHotzone(int x, int y) const
{
    if (m_Layout.hasTopControlBar() && m_Layout.topControlBarRect.contains(x, y)) {
        return true;
    }
    if (m_Layout.hasFloatingBall()) {
        const QRect& hotRect = m_Layout.floatingBallExpandedRect.isValid()
                                   ? m_Layout.floatingBallExpandedRect
                                   : m_Layout.floatingBallCollapsedRect;
        if (hotRect.contains(x, y)) {
            return true;
        }
    }
    return false;
}

bool StreamOverlayInputController::isInAbsoluteLocalChrome(int x, int y) const
{
    const auto mapped = StreamViewportGeometry::mapClientPointer(x, y, m_Layout, m_FloatingBallExpanded);
    return mapped.inTopControlBar || mapped.inFloatingBall;
}

InputActionPlan StreamOverlayInputController::openMenu(uint32_t nowTicks)
{
    Q_UNUSED(nowTicks);
    InputActionPlan plan;
    if (!canRestoreCaptureNow()) {
        return plan;
    }
    if (m_State == OverlayInputState::OverlayMenuOpen) {
        return plan;
    }

    clearFocusCaptureIntent();
    // Record complete pre-menu capture snapshot once before releasing capture.
    if (!m_PreMenuSnapshot.has_value()) {
        m_PreMenuSnapshot = currentCapture();
        m_WasCapturedBeforeMenu = m_PreMenuSnapshot->wasCaptured;
    }

    m_DeferCaptureRestore = false;
    resetRelativeHotzoneDwell();

    // Balance all remote pressed keys and buttons before detaching input.
    populateRemoteInputRelease(plan);

    if (m_RemoteCaptureActive) {
        m_RemoteCaptureActive = false;
        m_RelativeModeActive = false;
        plan.shouldReleaseCapture = true;
    }
    plan.shouldFlushMotion = true;
    plan.shouldShowLocalCursor = true;
    plan.shouldOpenMenu = true;
    plan.consumedLocally = true;

    m_State = OverlayInputState::OverlayMenuOpen;
    return plan;
}

void StreamOverlayInputController::finishClosingAndRestoreIfAllowed(InputActionPlan& plan,
                                                                    uint32_t nowTicks)
{
    m_MenuCloseTicks = nowTicks;
    m_HasMenuCloseTicks = true;

    if (m_DeferCaptureRestore) {
        m_State = OverlayInputState::ClosingAndSettling;
        return;
    }

    if (!canRestoreCaptureNow()) {
        m_PreMenuSnapshot.reset();
        m_WasCapturedBeforeMenu = false;
        m_State = OverlayInputState::BackgroundOrInvalidated;
        plan.shouldHideOverlays = true;
        return;
    }

    if (m_WasCapturedBeforeMenu && !m_UserCaptureSuspended) {
        m_RemoteCaptureActive = true;
        m_RelativeModeActive = (m_MouseMode == MouseInputMode::Relative);
        plan.shouldFlushMotion = true;
        plan.shouldRestoreCapture = true;
        plan.captureSnapshotToRestore = m_PreMenuSnapshot;
    } else {
        m_RemoteCaptureActive = false;
        m_RelativeModeActive = false;
    }

    m_PreMenuSnapshot.reset();
    m_WasCapturedBeforeMenu = false;
    resetRelativeHotzoneDwell();

    // Keep relative virtual cursor away from the hotzone edge right after closing
    // so the user doesn't immediately re-trigger dwell.
    if (m_MouseMode == MouseInputMode::Relative && m_Layout.videoRect.isValid()) {
        m_VirtualCursorX = m_Layout.videoRect.center().x();
        m_VirtualCursorY = m_Layout.videoRect.center().y();
        m_VirtualCursorInitialized = true;
    }

    if (m_FloatingBallExpanded) {
        m_FloatingBallExpanded = false;
        plan.shouldCollapseFloatingBall = true;
    }

    m_State = OverlayInputState::StreamingRemote;
    plan.shouldSyncOverlays = true;
}

InputActionPlan StreamOverlayInputController::requestCloseMenu(CloseTrigger trigger,
                                                               uint32_t nowTicks,
                                                               bool deferUntilWindowSettled)
{
    InputActionPlan plan;
    if (m_State != OverlayInputState::OverlayMenuOpen &&
        m_State != OverlayInputState::ClosingAndSettling) {
        return plan;
    }

    m_DeferCaptureRestore = m_DeferCaptureRestore || deferUntilWindowSettled;
    m_MenuCloseTicks = nowTicks;
    m_HasMenuCloseTicks = true;
    plan.shouldCloseMenu = (m_State == OverlayInputState::OverlayMenuOpen);
    plan.consumedLocally = true;

    if (trigger == CloseTrigger::FocusLost || trigger == CloseTrigger::SessionInvalidated) {
        m_DeferCaptureRestore = false;
        m_PreMenuSnapshot.reset();
        m_WasCapturedBeforeMenu = false;
        m_State = OverlayInputState::BackgroundOrInvalidated;
        plan.shouldHideOverlays = true;
        return plan;
    }

    m_State = OverlayInputState::ClosingAndSettling;

    // If an outside click closed on press, stay in ClosingAndSettling until
    // the matching release arrives so that release cannot leak to the remote.
    if (trigger == CloseTrigger::OutsideClickPress) {
        return plan;
    }

    // For action items, Esc, shortcut toggle, or outside click release:
    // restore capture immediately unless waiting for a fullscreen/window transition
    // or a still-held locally consumed mouse button.
    if (!m_DeferCaptureRestore && m_LocallyConsumedButtonsMask == 0) {
        finishClosingAndRestoreIfAllowed(plan, nowTicks);
    }

    return plan;
}

InputActionPlan StreamOverlayInputController::completeMenuClose(uint64_t generation,
                                                                uint32_t nowTicks)
{
    InputActionPlan plan;
    if (generation != m_SessionGeneration || !m_SessionValid) {
        return plan;
    }
    if (m_State != OverlayInputState::ClosingAndSettling &&
        m_State != OverlayInputState::OverlayMenuOpen) {
        return plan;
    }

    if (!m_DeferCaptureRestore && m_LocallyConsumedButtonsMask == 0) {
        finishClosingAndRestoreIfAllowed(plan, nowTicks);
    }
    return plan;
}

InputActionPlan StreamOverlayInputController::cancelDeferredCaptureRestoreForUngrab()
{
    InputActionPlan plan;
    m_UserCaptureSuspended = true;
    clearFocusCaptureIntent();
    m_WasCapturedBeforeMenu = false;
    m_DeferCaptureRestore = false;
    m_PreMenuSnapshot.reset();
    if (m_RemoteCaptureActive) {
        m_RemoteCaptureActive = false;
        m_RelativeModeActive = false;
        plan.shouldReleaseCapture = true;
    }
    populateRemoteInputRelease(plan);
    return plan;
}

InputActionPlan StreamOverlayInputController::onUserCaptureToggled()
{
    if (m_RemoteCaptureActive) {
        m_UserCaptureSuspended = false;
        clearFocusCaptureIntent();
        return {};
    }

    auto plan = cancelDeferredCaptureRestoreForUngrab();
    plan.shouldRaiseAllRemoteKeys = false;
    return plan;
}

InputActionPlan StreamOverlayInputController::onFocusChanged(FocusTarget target, uint32_t nowTicks)
{
    InputActionPlan plan;
    if (!m_SessionValid) {
        return plan;
    }

    const bool wasInGroup = isSessionFocusTarget(m_FocusTarget) && m_WindowForeground;
    const bool nowInGroup = isSessionFocusTarget(target);
    const uint64_t sequence = ++m_Diagnostics.focusEvents;
    if (target == FocusTarget::StreamWindow) {
        ++m_Diagnostics.streamFocusGains;
        m_Diagnostics.lastStreamGainSequence = sequence;
    } else if (m_FocusTarget == FocusTarget::StreamWindow) {
        ++m_Diagnostics.streamFocusLosses;
        m_Diagnostics.lastStreamLossSequence = sequence;
    }
    m_StreamWindowFocused = target == FocusTarget::StreamWindow;
    m_FocusTarget = target;

    if (nowInGroup) {
        // Switching focus between stream window, control bar, floating ball,
        // primary menu, and secondary submenu stays inside the session group:
        // never mute audio, never close the menu, never bounce to background.
        m_WindowForeground = true;
        if (!wasInGroup) {
            if (m_AudioMutedForFocusLoss) {
                m_AudioMutedForFocusLoss = false;
                plan.shouldUnmuteAudio = true;
            }
            plan.shouldSyncOverlays = true;
        }
        if (!m_StreamWindowFocused) {
            m_StreamCaptureRequestId.reset();
            m_CaptureClickPending = false;
        }
        resumeRemoteInput(plan);
        return plan;
    }

    m_WindowForeground = false;
    if (!wasInGroup) {
        return plan;
    }
    ++m_Diagnostics.externalFocusLosses;
    m_Diagnostics.lastExternalLossSequence = sequence;
    plan.shouldNotifyFocusLost = true;

    if (m_MuteOnFocusLoss && !m_AudioMutedForFocusLoss) {
        m_AudioMutedForFocusLoss = true;
        plan.shouldMuteAudio = true;
    }

    suspendRemoteInput(plan, nowTicks);
    return plan;
}

void StreamOverlayInputController::suspendRemoteInput(InputActionPlan& plan, uint32_t nowTicks)
{
    m_StreamCaptureRequestId.reset();
    m_CaptureClickPending = false;
    if (m_State == OverlayInputState::BackgroundOrInvalidated) {
        return;
    }

    // A minimize/hide can precede FOCUS_LOST. Keep the first snapshot, taken
    // before either path releases capture, until a real stream focus returns.
    if (!m_FocusCaptureIntent) {
        const bool remoteInputAllowed = !m_UserCaptureSuspended &&
            (m_State == OverlayInputState::StreamingRemote ||
             m_State == OverlayInputState::LocalHotzoneHover);
        m_FocusCaptureIntent = FocusCaptureIntent{
            m_SessionGeneration, remoteInputAllowed, currentCapture()};
    }
    resetRelativeHotzoneDwell();
    if (m_State == OverlayInputState::OverlayMenuOpen) {
        plan.shouldCloseMenu = true;
        m_MenuCloseTicks = nowTicks;
        m_HasMenuCloseTicks = true;
    }

    m_DeferCaptureRestore = false;
    m_PreMenuSnapshot.reset();
    m_WasCapturedBeforeMenu = false;
    m_LocallyConsumedButtonsMask = 0;
    m_LocallyConsumedKeys.clear();
    m_FloatingBallExpanded = false;

    populateRemoteInputRelease(plan);
    if (m_RemoteCaptureActive || m_WindowMouseGrabbed) {
        m_RemoteCaptureActive = false;
        m_RelativeModeActive = false;
        plan.shouldReleaseCapture = true;
    }
    plan.shouldHideOverlays = true;
    m_State = OverlayInputState::BackgroundOrInvalidated;
}

void StreamOverlayInputController::resumeRemoteInput(InputActionPlan& plan)
{
    if (!isWindowVisible() || !m_WindowForeground || !m_StreamWindowFocused) {
        return;
    }
    if (m_State == OverlayInputState::BackgroundOrInvalidated) {
        m_State = OverlayInputState::StreamingRemote;
        plan.shouldSyncOverlays = true;
    }
    if (!m_FocusCaptureIntent) {
        return;
    }
    const auto& intent = *m_FocusCaptureIntent;
    if (!canRestoreStreamCaptureNow() || !intent.remoteInputAllowed ||
        intent.generation != m_SessionGeneration || intent.capture.mouseMode != m_MouseMode ||
        !intent.capture.wasCaptured || m_RemoteCaptureActive) {
        m_FocusCaptureIntent.reset();
    } else if (!m_StreamCaptureRequestId) {
        plan.captureSnapshotToRestore = intent.capture;
        requestStreamCapture(plan);
    }
}

InputActionPlan StreamOverlayInputController::beginMinimizeReturn(uint64_t windowEpoch,
                                                                  uint32_t nowTicks)
{
    if (!m_SessionValid || !windowEpoch || m_MinimizeWindowEpoch == windowEpoch) {
        return {};
    }
    m_MinimizeWindowEpoch = windowEpoch;
    // Preserve the first observation even when FOCUS_LOST is delivered before
    // MINIMIZED. Never overwrite it with OS-revoked capture readback.
    return onWindowVisibilityChanged(false, true, nowTicks);
}

InputActionPlan StreamOverlayInputController::reconcileMinimizeReturn(
    uint64_t windowEpoch, const WindowFocusFacts& facts, uint32_t nowTicks)
{
    if (!m_SessionValid || !hasMinimizeReturn(windowEpoch)) {
        return {};
    }
    if (!facts.visible || facts.minimized) {
        return onWindowVisibilityChanged(facts.visible, facts.minimized, nowTicks);
    }
    m_WindowVisible = true;
    m_WindowMinimized = false;

    if (facts.streamReady()) {
        if (!m_StreamWindowFocused || m_FocusTarget != FocusTarget::StreamWindow ||
            !m_WindowForeground) {
            return onFocusChanged(FocusTarget::StreamWindow, nowTicks);
        }
        InputActionPlan plan;
        resumeRemoteInput(plan);
        return plan;
    }

    // Visibility and SDL's event order are not proof of foreground ownership.
    // In particular, an SDL focus flag with a different native foreground
    // must not let the minimize return forward input to the remote.
    if (facts.foregroundKnown && facts.foreground != FocusTarget::StreamWindow &&
        m_FocusTarget != facts.foreground) {
        return onFocusChanged(facts.foreground, nowTicks);
    }
    return {};
}

void StreamOverlayInputController::finishMinimizeReturn(uint64_t windowEpoch, bool allowLocalClick)
{
    if (!hasMinimizeReturn(windowEpoch)) {
        return;
    }
    m_FocusCaptureIntent.reset();
    m_StreamCaptureRequestId.reset();
    if (!allowLocalClick) {
        m_MinimizeWindowEpoch = 0;
        m_CaptureClickPending = false;
    }
}

InputActionPlan StreamOverlayInputController::onWindowVisibilityChanged(bool visible,
                                                                        bool minimized,
                                                                        uint32_t nowTicks)
{
    InputActionPlan plan;
    if (!m_SessionValid) {
        return plan;
    }

    const bool wasVisible = isWindowVisible();
    m_WindowVisible = visible;
    m_WindowMinimized = minimized;

    if (!isWindowVisible()) {
        if (wasVisible) {
            m_StreamWindowFocused = false;
        }
        suspendRemoteInput(plan, nowTicks);
        return plan;
    }

    resumeRemoteInput(plan);
    return plan;
}

InputActionPlan StreamOverlayInputController::onWindowStateSettled(
    uint64_t generation,
    const StreamViewportGeometry::ViewportLayout& newLayout,
    uint32_t nowTicks)
{
    InputActionPlan plan;
    if (generation != m_SessionGeneration || !m_SessionValid) {
        return plan;
    }

    setViewportLayout(newLayout);
    plan.shouldSyncOverlays = true;

    if (m_State == OverlayInputState::ClosingAndSettling && m_DeferCaptureRestore) {
        m_DeferCaptureRestore = false;
        if (m_LocallyConsumedButtonsMask == 0) {
            finishClosingAndRestoreIfAllowed(plan, nowTicks);
        }
    }
    return plan;
}

InputActionPlan StreamOverlayInputController::invalidateSession(InvalidationReason reason,
                                                                uint32_t nowTicks)
{
    InputActionPlan plan;
    ++m_SessionGeneration;
    m_SessionValid = false;
    m_StreamWindowFocused = false;
    clearFocusCaptureIntent();
    m_MenuCloseTicks = nowTicks;
    m_HasMenuCloseTicks = true;

    if (reason == InvalidationReason::WindowDestroyed ||
        reason == InvalidationReason::SessionEnded) {
        m_WindowVisible = false;
        m_WindowForeground = false;
    }

    if (m_State == OverlayInputState::OverlayMenuOpen) {
        plan.shouldCloseMenu = true;
    }

    m_DeferCaptureRestore = false;
    m_PreMenuSnapshot.reset();
    m_WasCapturedBeforeMenu = false;
    m_LocallyConsumedButtonsMask = 0;
    m_LocallyConsumedKeys.clear();
    m_FloatingBallExpanded = false;
    resetRelativeHotzoneDwell();

    populateRemoteInputRelease(plan);
    if (m_RemoteCaptureActive) {
        m_RemoteCaptureActive = false;
        m_RelativeModeActive = false;
        plan.shouldReleaseCapture = true;
    }

    plan.shouldHideOverlays = true;
    m_State = OverlayInputState::BackgroundOrInvalidated;
    return plan;
}

InputActionPlan StreamOverlayInputController::beginNewSessionGeneration(
    const StreamViewportGeometry::ViewportLayout& layout,
    bool foreground,
    bool visible)
{
    InputActionPlan plan;
    ++m_SessionGeneration;
    m_SessionValid = true;
    m_WindowForeground = foreground;
    m_StreamWindowFocused = foreground;
    m_WindowVisible = visible;
    m_WindowMinimized = false;
    m_FocusTarget = foreground ? FocusTarget::StreamWindow : FocusTarget::ExternalApp;
    m_DeferCaptureRestore = false;
    clearFocusCaptureIntent();
    m_UserCaptureSuspended = false;
    m_Diagnostics = {};
    m_PreMenuSnapshot.reset();
    m_WasCapturedBeforeMenu = false;
    m_RemotePressedButtonsMask = 0;
    m_LocallyConsumedButtonsMask = 0;
    m_RemotePressedKeys.clear();
    m_LocallyConsumedKeys.clear();
    m_FloatingBallExpanded = false;
    m_VirtualCursorInitialized = false;
    resetRelativeHotzoneDwell();
    setViewportLayout(layout);

    m_State = (foreground && visible) ? OverlayInputState::StreamingRemote
                                      : OverlayInputState::BackgroundOrInvalidated;
    plan.shouldSyncOverlays = (foreground && visible);
    return plan;
}

InputActionPlan StreamOverlayInputController::handleMouseMotion(int clientX,
                                                                int clientY,
                                                                int relX,
                                                                int relY,
                                                                uint32_t heldButtonsMask,
                                                                bool modifiersHeld,
                                                                uint32_t nowTicks)
{
    ++m_Diagnostics.mouseMotion.received;
    InputActionPlan plan;
    if (m_State == OverlayInputState::BackgroundOrInvalidated) {
        return plan;
    }
    if (m_State == OverlayInputState::OverlayMenuOpen ||
        m_State == OverlayInputState::ClosingAndSettling) {
        plan.consumedLocally = true;
        return plan;
    }

    // --- Absolute mouse modes (AbsoluteVideo / AbsoluteLocal) ---
    if (m_MouseMode != MouseInputMode::Relative) {
        const bool inLocalChrome = isInAbsoluteLocalChrome(clientX, clientY);
        const bool draggingRemote = (m_RemotePressedButtonsMask != 0) || (heldButtonsMask != 0);

        if (inLocalChrome && !draggingRemote) {
            if (m_State != OverlayInputState::LocalHotzoneHover) {
                m_State = OverlayInputState::LocalHotzoneHover;
                plan.shouldShowLocalCursor = true;
                const auto mapped = StreamViewportGeometry::mapClientPointer(
                    clientX, clientY, m_Layout, m_FloatingBallExpanded);
                if (mapped.inFloatingBall && !m_FloatingBallExpanded) {
                    m_FloatingBallExpanded = true;
                    plan.shouldExpandFloatingBall = true;
                }
            }
            plan.consumedLocally = true;
            plan.forwardToRemote = false;
            return plan;
        }

        if (m_State == OverlayInputState::LocalHotzoneHover && !inLocalChrome) {
            m_State = OverlayInputState::StreamingRemote;
            if (m_FloatingBallExpanded) {
                m_FloatingBallExpanded = false;
                plan.shouldCollapseFloatingBall = true;
            }
        }

        if (m_RemoteCaptureActive) {
            allowRemoteInput(plan, m_Diagnostics.mouseMotion);
        }
        return plan;
    }

    // --- Relative mouse mode ---
    if (!m_RemoteCaptureActive) {
        return plan;
    }

    if (m_Layout.clientRect.isValid()) {
        if (!m_VirtualCursorInitialized) {
            m_VirtualCursorX = m_Layout.clientRect.center().x();
            m_VirtualCursorY = m_Layout.clientRect.center().y();
            m_VirtualCursorInitialized = true;
        }
        m_VirtualCursorX = qBound(0, m_VirtualCursorX + relX, qMax(0, m_Layout.clientRect.width() - 1));
        m_VirtualCursorY = qBound(0, m_VirtualCursorY + relY, qMax(0, m_Layout.clientRect.height() - 1));
    }

    // Holding any mouse button or modifier key (game aiming, firing, dragging)
    // must never trigger the local hotzone and always forwards 100% to remote.
    if (heldButtonsMask != 0 || m_RemotePressedButtonsMask != 0 || modifiersHeld) {
        resetRelativeHotzoneDwell();
        if (m_State == OverlayInputState::LocalHotzoneHover) {
            m_State = OverlayInputState::StreamingRemote;
            if (m_FloatingBallExpanded) {
                m_FloatingBallExpanded = false;
                plan.shouldCollapseFloatingBall = true;
            }
        }
        allowRemoteInput(plan, m_Diagnostics.mouseMotion);
        return plan;
    }

    const bool inHotzone = isInRelativeHotzone(m_VirtualCursorX, m_VirtualCursorY);
    if (!inHotzone) {
        resetRelativeHotzoneDwell();
        if (m_State == OverlayInputState::LocalHotzoneHover) {
            m_State = OverlayInputState::StreamingRemote;
            if (m_FloatingBallExpanded) {
                m_FloatingBallExpanded = false;
                plan.shouldCollapseFloatingBall = true;
            }
        }
        allowRemoteInput(plan, m_Diagnostics.mouseMotion);
        return plan;
    }

    // Respect brief cooldown after menu close so edge-parked cursor doesn't bounce back.
    if (m_HasMenuCloseTicks && (nowTicks - m_MenuCloseTicks) < kDefaultEdgeReopenCooldownMs) {
        resetRelativeHotzoneDwell();
        allowRemoteInput(plan, m_Diagnostics.mouseMotion);
        return plan;
    }

    if (!m_HotzoneDwellActive) {
        m_HotzoneDwellActive = true;
        m_HotzoneDwellStartTicks = nowTicks;
        allowRemoteInput(plan, m_Diagnostics.mouseMotion);
        return plan;
    }

    if ((nowTicks - m_HotzoneDwellStartTicks) >= m_RelativeHotzoneDwellMs) {
        if (m_State != OverlayInputState::LocalHotzoneHover) {
            m_State = OverlayInputState::LocalHotzoneHover;
            if (m_Layout.hasFloatingBall() && !m_FloatingBallExpanded) {
                m_FloatingBallExpanded = true;
                plan.shouldExpandFloatingBall = true;
            }
            plan.shouldShowLocalCursor = true;
        }
        // Keep forwarding motion until user actually clicks to open the menu,
        // or consume only minimal edge hover — keep game camera smooth when
        // merely brushing the corner; clicking inside LocalHotzoneHover enters menu.
        allowRemoteInput(plan, m_Diagnostics.mouseMotion);
        return plan;
    }

    allowRemoteInput(plan, m_Diagnostics.mouseMotion);
    return plan;
}

InputActionPlan StreamOverlayInputController::handleMouseButton(uint32_t buttonMaskBit,
                                                                bool pressed,
                                                                int clientX,
                                                                int clientY,
                                                                bool insideMenuPanel,
                                                                bool insideControlBarOrBall,
                                                                bool modifiersHeld,
                                                                uint32_t nowTicks,
                                                                bool allowCaptureClick,
                                                                uint64_t focusedWindowEpoch)
{
    ++m_Diagnostics.mouseButton.received;
    InputActionPlan plan;
    if (m_State == OverlayInputState::BackgroundOrInvalidated && pressed &&
        buttonMaskBit == kLeftMouseButtonMask && allowCaptureClick &&
        hasMinimizeReturn(focusedWindowEpoch) && m_SessionValid &&
        !m_UserCaptureSuspended && !modifiersHeld && !insideMenuPanel &&
        !insideControlBarOrBall && !isInAbsoluteLocalChrome(clientX, clientY) &&
        m_Layout.videoRect.contains(clientX, clientY)) {
        // The caller checked the current SDL and native window on this real
        // click. Reopen keyboard routing now and consume both click halves.
        // The click is not itself sent to the host as a side effect of grab.
        finishMinimizeReturn(focusedWindowEpoch, true);
        m_WindowVisible = true;
        m_WindowMinimized = false;
        plan = onFocusChanged(FocusTarget::StreamWindow, nowTicks);
        m_CaptureClickPending = !m_RemoteCaptureActive;
        m_LocallyConsumedButtonsMask |= buttonMaskBit;
        plan.consumedLocally = true;
        return plan;
    }

    // Swallow the matching release of any button whose press was consumed locally
    // (menu click, outside-dismiss click, control bar / floating ball click).
    if (!pressed && (m_LocallyConsumedButtonsMask & buttonMaskBit) != 0) {
        m_LocallyConsumedButtonsMask &= ~buttonMaskBit;
        plan.consumedLocally = true;
        plan.forwardToRemote = false;

        if (m_State == OverlayInputState::ClosingAndSettling &&
            m_LocallyConsumedButtonsMask == 0 && !m_DeferCaptureRestore) {
            finishClosingAndRestoreIfAllowed(plan, nowTicks);
        }
        if (buttonMaskBit == kLeftMouseButtonMask && m_CaptureClickPending) {
            m_CaptureClickPending = false;
            if (allowCaptureClick && canRestoreStreamCaptureNow() &&
                !m_RemoteCaptureActive && !m_StreamCaptureRequestId &&
                !insideMenuPanel && !insideControlBarOrBall && m_Layout.videoRect.contains(clientX, clientY)) {
                requestStreamCapture(plan);
            }
        }
        return plan;
    }

    if (m_State == OverlayInputState::BackgroundOrInvalidated) {
        return plan;
    }

    // Menu is open: never forward to remote.
    if (m_State == OverlayInputState::OverlayMenuOpen) {
        if (pressed) {
            m_LocallyConsumedButtonsMask |= buttonMaskBit;
            if (!insideMenuPanel && !insideControlBarOrBall) {
                return requestCloseMenu(CloseTrigger::OutsideClickPress, nowTicks, false);
            }
            plan.consumedLocally = true;
            return plan;
        } else {
            if (!insideMenuPanel && !insideControlBarOrBall) {
                return requestCloseMenu(CloseTrigger::OutsideClickRelease, nowTicks, false);
            }
            plan.consumedLocally = true;
            return plan;
        }
    }

    // Still waiting for close click release or window settle: swallow locally.
    if (m_State == OverlayInputState::ClosingAndSettling) {
        if (pressed) {
            m_LocallyConsumedButtonsMask |= buttonMaskBit;
        }
        plan.consumedLocally = true;
        return plan;
    }

    // Local hotzone hover: clicking opens menu (consumed locally, zero leak to remote).
    if (m_State == OverlayInputState::LocalHotzoneHover) {
        if (pressed && !modifiersHeld) {
            if (m_MouseMode == MouseInputMode::Relative) {
                if (m_HotzoneDwellActive &&
                    (nowTicks - m_HotzoneDwellStartTicks) >= m_RelativeHotzoneDwellMs) {
                    m_LocallyConsumedButtonsMask |= buttonMaskBit;
                    return openMenu(nowTicks);
                }
            } else if (insideControlBarOrBall || isInAbsoluteLocalChrome(clientX, clientY)) {
                m_LocallyConsumedButtonsMask |= buttonMaskBit;
                return openMenu(nowTicks);
            }
        } else if (!pressed) {
            plan.consumedLocally = true;
            return plan;
        }
    }

    // Absolute mode direct click on control bar or floating ball even without prior hover motion.
    if (m_MouseMode != MouseInputMode::Relative &&
        m_RemotePressedButtonsMask == 0 &&
        (insideControlBarOrBall || isInAbsoluteLocalChrome(clientX, clientY))) {
        if (pressed) {
            m_LocallyConsumedButtonsMask |= buttonMaskBit;
            return openMenu(nowTicks);
        }
        plan.consumedLocally = true;
        return plan;
    }

    // Normal remote streaming forwarding.
    if (pressed) {
        // Any button press cancels relative dwell immediately.
        resetRelativeHotzoneDwell();
        if (m_RemoteCaptureActive) {
            m_RemotePressedButtonsMask |= buttonMaskBit;
            allowRemoteInput(plan, m_Diagnostics.mouseButton);
        } else if (allowCaptureClick && buttonMaskBit == kLeftMouseButtonMask && canRestoreStreamCaptureNow() &&
                   !insideMenuPanel && !insideControlBarOrBall && m_Layout.videoRect.contains(clientX, clientY)) {
            // The complete local click belongs to recapture, including its release.
            m_CaptureClickPending = true;
            m_LocallyConsumedButtonsMask |= buttonMaskBit;
            plan.consumedLocally = true;
        }
    } else {
        // Always allow matching release for buttons already sent to remote.
        if ((m_RemotePressedButtonsMask & buttonMaskBit) != 0) {
            m_RemotePressedButtonsMask &= ~buttonMaskBit;
            allowRemoteInput(plan, m_Diagnostics.mouseButton);
        }
    }
    return plan;
}

InputActionPlan StreamOverlayInputController::handleMouseWheel(int clientX,
                                                               int clientY,
                                                               bool insideMenuPanel)
{
    ++m_Diagnostics.mouseWheel.received;
    InputActionPlan plan;
    if (m_State == OverlayInputState::BackgroundOrInvalidated) {
        return plan;
    }
    if (m_State == OverlayInputState::OverlayMenuOpen ||
        m_State == OverlayInputState::ClosingAndSettling) {
        Q_UNUSED(insideMenuPanel);
        plan.consumedLocally = true;
        return plan;
    }
    if (m_MouseMode != MouseInputMode::Relative && isInAbsoluteLocalChrome(clientX, clientY)) {
        plan.consumedLocally = true;
        return plan;
    }

    if (m_RemoteCaptureActive) {
        allowRemoteInput(plan, m_Diagnostics.mouseWheel);
    }
    return plan;
}

InputActionPlan StreamOverlayInputController::handleKeyEvent(uint32_t keyId,
                                                             bool pressed,
                                                             bool isEscape,
                                                             bool isOverlayToggleShortcut,
                                                             bool isMoonlightSpecialCombo,
                                                             uint32_t nowTicks)
{
    ++m_Diagnostics.keyboard.received;
    InputActionPlan plan;
    if (m_State == OverlayInputState::BackgroundOrInvalidated) {
        return plan;
    }

    // Swallow the matching release of any key consumed locally during menu interaction.
    if (!pressed && m_LocallyConsumedKeys.contains(keyId)) {
        m_LocallyConsumedKeys.remove(keyId);
        if (isEscape && m_State == OverlayInputState::OverlayMenuOpen) {
            return requestCloseMenu(CloseTrigger::EscapeKey, nowTicks, false);
        }
        plan.consumedLocally = true;
        plan.forwardToRemote = false;
        return plan;
    }

    // Ctrl+Alt+Shift+O toggles the menu regardless of current open/closed state.
    if (isOverlayToggleShortcut) {
        if (pressed) {
            m_LocallyConsumedKeys.insert(keyId);
            if (m_State == OverlayInputState::OverlayMenuOpen) {
                return requestCloseMenu(CloseTrigger::ShortcutToggle, nowTicks, false);
            }
            return openMenu(nowTicks);
        }
        plan.consumedLocally = true;
        return plan;
    }

    // Preserve Moonlight's existing Ctrl+Alt+Shift+* shortcut dispatcher even while menu is open.
    if (isMoonlightSpecialCombo && pressed) {
        m_LocallyConsumedKeys.insert(keyId);
        plan.allowHotkeyDispatch = true;
        plan.consumedLocally = true;
        return plan;
    }

    if (m_State == OverlayInputState::OverlayMenuOpen ||
        m_State == OverlayInputState::ClosingAndSettling) {
        if (pressed) {
            m_LocallyConsumedKeys.insert(keyId);
        }
        if (isEscape && !pressed && m_State == OverlayInputState::OverlayMenuOpen) {
            return requestCloseMenu(CloseTrigger::EscapeKey, nowTicks, false);
        }
        plan.consumedLocally = true;
        return plan;
    }

    // StreamingRemote or LocalHotzoneHover: forward keyboard directly to remote.
    if (pressed) {
        m_RemotePressedKeys.insert(keyId);
    } else {
        m_RemotePressedKeys.remove(keyId);
    }
    allowRemoteInput(plan, m_Diagnostics.keyboard);
    return plan;
}

} // namespace StreamOverlayInput
