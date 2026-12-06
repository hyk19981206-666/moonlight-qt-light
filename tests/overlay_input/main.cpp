#include <QtTest/QtTest>

#include "streaming/input/streamoverlayinputcontroller.h"
#include "streaming/video/streamviewportgeometry.h"

#include <algorithm>
#include <array>
#include <cmath>

using namespace StreamViewportGeometry;
using namespace StreamOverlayInput;

namespace {

constexpr uint32_t kBtnLeft = 1u << 0;
constexpr uint32_t kBtnRight = 1u << 2;
constexpr uint32_t kKeyW = 26;
constexpr uint32_t kKeyA = 4;
constexpr uint32_t kKeyEsc = 41;
constexpr uint32_t kKeyO = 18;
constexpr uint32_t kKeyS = 22;

ViewportLayout makeWindowedLayout(int clientW,
                                  int clientH,
                                  int streamW,
                                  int streamH,
                                  qreal dpiScale,
                                  bool ignoreAspect = false)
{
    ViewportInput in;
    in.clientWidth = clientW;
    in.clientHeight = clientH;
    in.streamWidth = streamW;
    in.streamHeight = streamH;
    in.dpiScale = dpiScale;
    in.presentationMode = StreamPresentationMode::Windowed;
    in.topControlBarEnabled = true;
    in.ignoreAspectRatio = ignoreAspect;
    in.coordinatesArePhysicalPx = true;
    return compute(in);
}

ViewportLayout makeFullscreenLayout(int screenW,
                                    int screenH,
                                    int streamW,
                                    int streamH,
                                    qreal dpiScale,
                                    StreamPresentationMode mode)
{
    ViewportInput in;
    in.clientWidth = screenW;
    in.clientHeight = screenH;
    in.streamWidth = streamW;
    in.streamHeight = streamH;
    in.dpiScale = dpiScale;
    in.presentationMode = mode;
    in.topControlBarEnabled = true; // Must still produce 0 top bar in fullscreen
    in.ignoreAspectRatio = false;
    in.coordinatesArePhysicalPx = true;
    return compute(in);
}

void verifyFourCornersRoundTrip(const ViewportLayout& layout)
{
    struct Corner {
        qreal nx;
        qreal ny;
        int expectedRemoteX;
        int expectedRemoteY;
    };
    const int vw = layout.videoRect.width();
    const int vh = layout.videoRect.height();
    const Corner corners[] = {
        { 0.0, 0.0, 0, 0 },
        { 1.0, 0.0, vw, 0 },
        { 0.0, 1.0, 0, vh },
        { 1.0, 1.0, vw, vh },
        { 0.5, 0.5, qRound(vw * 0.5), qRound(vh * 0.5) },
    };

    for (const auto& c : corners) {
        const QPointF clientPt = mapNormalizedRemoteToClient(c.nx, c.ny, layout.videoRect);
        const int cx = qRound(clientPt.x());
        const int cy = qRound(clientPt.y());
        const MappedPointer mapped = mapClientPointer(cx, cy, layout, false);

        QVERIFY2(mapped.inVideoRect, "Corner point must map inside videoRect");
        QVERIFY2(!mapped.inTopControlBar, "Video corner must never overlap top control bar");
        QCOMPARE(mapped.referenceWidth, vw);
        QCOMPARE(mapped.referenceHeight, vh);
        QCOMPARE(mapped.remoteX, c.expectedRemoteX);
        QCOMPARE(mapped.remoteY, c.expectedRemoteY);
    }
}

enum class ReturnOrder {
    FocusOnly,
    FocusThenVisible,
    VisibleThenFocus,
};

struct FakeSdlInput {
    explicit FakeSdlInput(MouseInputMode mode = MouseInputMode::Relative)
    {
        state.mouseMode = mode;
        updateCapture(true);
    }

    void updateCapture(bool active)
    {
        const bool relative = state.mouseMode == MouseInputMode::Relative;
        state.wasCaptured = active;
        state.relativeModeActive = active && relative;
        state.fakeCaptureActive = active && !relative;
        state.windowMouseGrabbed = active && relative;
        state.pointerRegionLocked = active && !relative;
        state.localCursorVisible = !active || state.mouseMode == MouseInputMode::AbsoluteLocal;
    }

    void setCaptureActive(bool active)
    {
        if (active) {
            ++captureStarts;
        } else {
            ++captureStops;
        }
        updateCapture(active && captureSucceeds);
    }

    CaptureSnapshot captureSnapshot() const { return state; }

    bool dispatchKey(const InputActionPlan& plan, bool pressed)
    {
        if (plan.forwardToRemote) {
            remoteKeys.append(pressed);
        }
        return plan.forwardToRemote;
    }

    bool dispatchButton(const InputActionPlan& plan, bool pressed)
    {
        if (plan.forwardToRemote) {
            remoteButtons.append(pressed);
        }
        return plan.forwardToRemote;
    }

    bool dispatchMotion(const InputActionPlan& plan)
    {
        remoteMotion += plan.forwardToRemote;
        return plan.forwardToRemote;
    }

    void apply(StreamOverlayInputController& controller, const InputActionPlan& plan,
               bool streamWindowReady)
    {
        keyRaises += plan.shouldRaiseAllRemoteKeys;
        focusLossNotifications += plan.shouldNotifyFocusLost;
        releasedButtons |= plan.remoteButtonsToReleaseMask;
        if (plan.shouldReleaseCapture) {
            setCaptureActive(false);
            controller.setCaptureState(captureSnapshot());
        }
        if (plan.streamCaptureRequestId) {
            controller.applyStreamCaptureRestore(plan, *this, streamWindowReady);
        } else if (plan.shouldRestoreCapture) {
            setCaptureActive(true);
            controller.setCaptureState(captureSnapshot());
        }
    }

    CaptureSnapshot state;
    bool captureSucceeds = true;
    int captureStarts = 0;
    int captureStops = 0;
    int keyRaises = 0;
    int focusLossNotifications = 0;
    uint32_t releasedButtons = 0;
    QList<bool> remoteKeys;
    QList<bool> remoteButtons;
    int remoteMotion = 0;
};

} // namespace

class OverlayInputTest : public QObject
{
    Q_OBJECT

private slots:
    void testWindowedViewport100PercentDpi();
    void testWindowedViewport200Percent4KDpi();
    void testLetterboxAndFourCornerZeroOffset();
    void testD3D11NdcWithTopControlBar();
    void testFullscreenDesktopAndExclusiveGeometry();
    void testThirtyMenuCyclesRelativeMode();
    void testThirtyMenuCyclesAbsoluteVideoMode();
    void testThirtyMenuCyclesAbsoluteLocalMode();
    void testRelativeHeldButtonAndModifierNeverFalseTrigger();
    void testCrossPanelFocusNoMuteNoDismiss();
    void testAltTabFocusLossNeverStealsCapture();
    void testMenuToggleFullscreenDefersRestoreUntilSettled();
    void testUncapturedBeforeMenuAndUngrabStayUncaptured();
    void testSessionGenerationInvalidatesLateCallbacks();
    void testMoonlightHotkeysPreservedWhileMenuOpen();
    void testFocusCaptureRoundTrip_data();
    void testFocusCaptureRoundTrip();
    void testOwnedFocusWaitsForStream();
    void testManualUngrabSurvivesFocusChanges();
    void testFocusCaptureInvalidatedByModeOrGeneration();
    void testClickRecaptureConsumesWholeClick();
    void testRestoreUsesNativeReadback();
    void testMinimizeReturnPermutations_data();
    void testMinimizeReturnPermutations();
    void testMinimizeReturnMissingGainAndLateLost();
    void testMinimizeReturnFailedGrabRetriesWithoutBlockingKbd();
    void testMinimizeReturnLocalClickAndFences();
};

void OverlayInputTest::testWindowedViewport100PercentDpi()
{
    // Reference 1536x904 at 100% DPI: 40 dp bar = 40 px, leaving exact 1536x864 (16:9).
    const ViewportLayout layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    QCOMPARE(layout.topControlBarHeight, 40);
    QCOMPARE(layout.topControlBarRect, QRect(0, 0, 1536, 40));
    QCOMPARE(layout.availableVideoRect, QRect(0, 40, 1536, 864));
    QCOMPARE(layout.videoRect, QRect(0, 40, 1536, 864));
    QVERIFY(!layout.leftLetterboxRect.isValid());
    QVERIFY(!layout.rightLetterboxRect.isValid());
    QVERIFY(!layout.topLetterboxRect.isValid());
    QVERIFY(!layout.bottomLetterboxRect.isValid());
    QVERIFY(!layout.hasFloatingBall());
    QVERIFY(!layout.topControlBarRect.intersects(layout.videoRect));

    // Clicking inside top control bar must never enter videoRect.
    const MappedPointer barClick = mapClientPointer(700, 20, layout);
    QVERIFY(barClick.inTopControlBar);
    QVERIFY(!barClick.inVideoRect);

    // Boundary pixel y=39 is bar, y=40 is top edge of video (remoteY == 0).
    const MappedPointer barBottom = mapClientPointer(100, 39, layout);
    QVERIFY(barBottom.inTopControlBar);
    QVERIFY(!barBottom.inVideoRect);
    const MappedPointer videoTop = mapClientPointer(100, 40, layout);
    QVERIFY(!videoTop.inTopControlBar);
    QVERIFY(videoTop.inVideoRect);
    QCOMPARE(videoTop.remoteY, 0);

    verifyFourCornersRoundTrip(layout);
}

void OverlayInputTest::testWindowedViewport200Percent4KDpi()
{
    // 4K 200% DPI: 40 dp bar = 80 physical px; 3072x1808 leaves exact 3072x1728 (16:9).
    const ViewportLayout layout = makeWindowedLayout(3072, 1808, 3840, 2160, 2.0);
    QCOMPARE(layout.topControlBarHeight, 80);
    QCOMPARE(layout.topControlBarRect, QRect(0, 0, 3072, 80));
    QCOMPARE(layout.availableVideoRect, QRect(0, 80, 3072, 1728));
    QCOMPARE(layout.videoRect, QRect(0, 80, 3072, 1728));
    QVERIFY(!layout.topControlBarRect.intersects(layout.videoRect));

    const MappedPointer barEdge = mapClientPointer(1500, 79, layout);
    QVERIFY(barEdge.inTopControlBar);
    QVERIFY(!barEdge.inVideoRect);

    const MappedPointer videoOrigin = mapClientPointer(0, 80, layout);
    QVERIFY(!videoOrigin.inTopControlBar);
    QVERIFY(videoOrigin.inVideoRect);
    QCOMPARE(videoOrigin.remoteX, 0);
    QCOMPARE(videoOrigin.remoteY, 0);

    verifyFourCornersRoundTrip(layout);
}

void OverlayInputTest::testLetterboxAndFourCornerZeroOffset()
{
    // Wide window at 200% DPI: pillarbox left/right inside availableVideoRect.
    const ViewportLayout wide200 = makeWindowedLayout(3400, 1808, 1920, 1080, 2.0);
    QCOMPARE(wide200.topControlBarHeight, 80);
    QCOMPARE(wide200.availableVideoRect, QRect(0, 80, 3400, 1728));
    QCOMPARE(wide200.videoRect, QRect(164, 80, 3072, 1728));
    QCOMPARE(wide200.leftLetterboxRect, QRect(0, 80, 164, 1728));
    QCOMPARE(wide200.rightLetterboxRect, QRect(3236, 80, 164, 1728));
    QVERIFY(!wide200.topControlBarRect.intersects(wide200.leftLetterboxRect));
    QVERIFY(!wide200.topControlBarRect.intersects(wide200.videoRect));
    verifyFourCornersRoundTrip(wide200);

    // Tall window at 100% DPI: letterbox top/bottom strictly below 40 px control bar.
    const ViewportLayout tall100 = makeWindowedLayout(1280, 960, 1920, 1080, 1.0);
    QCOMPARE(tall100.topControlBarHeight, 40);
    QCOMPARE(tall100.availableVideoRect, QRect(0, 40, 1280, 920));
    QCOMPARE(tall100.videoRect, QRect(0, 140, 1280, 720));
    QCOMPARE(tall100.topLetterboxRect, QRect(0, 40, 1280, 100));
    QCOMPARE(tall100.bottomLetterboxRect, QRect(0, 860, 1280, 100));
    verifyFourCornersRoundTrip(tall100);

    // Stretched mode fills availableVideoRect without intruding on topControlBarRect.
    const ViewportLayout stretched200 = makeWindowedLayout(3400, 1808, 1920, 1080, 2.0, true);
    QCOMPARE(stretched200.videoRect, QRect(0, 80, 3400, 1728));
    verifyFourCornersRoundTrip(stretched200);
}

void OverlayInputTest::testD3D11NdcWithTopControlBar()
{
    const ViewportLayout layout = makeWindowedLayout(3072, 1808, 3840, 2160, 2.0);
    const NormalizedDeviceRect ndc = videoRectToD3D11Ndc(layout.videoRect, 3072, 1808);

    // Left edge maps to -1.0, right edge to +1.0.
    QVERIFY(std::fabs(ndc.x - (-1.0f)) < 1e-5f);
    QVERIFY(std::fabs((ndc.x + ndc.w) - 1.0f) < 1e-5f);

    // Bottom edge maps to -1.0 (bottom of surface); top edge leaves exact 80 px at top (+1.0).
    const float expectedTopNdc = 1.0f - (2.0f * 80.0f / 1808.0f);
    QVERIFY(std::fabs(ndc.y - (-1.0f)) < 1e-5f);
    QVERIFY(std::fabs((ndc.y + ndc.h) - expectedTopNdc) < 1e-5f);
}

void OverlayInputTest::testFullscreenDesktopAndExclusiveGeometry()
{
    for (const auto mode : { StreamPresentationMode::FullscreenDesktop,
                             StreamPresentationMode::FullscreenExclusive }) {
        const ViewportLayout fs200 = makeFullscreenLayout(3840, 2160, 3840, 2160, 2.0, mode);
        QCOMPARE(fs200.topControlBarHeight, 0);
        QVERIFY(!fs200.hasTopControlBar());
        QCOMPARE(fs200.availableVideoRect, QRect(0, 0, 3840, 2160));
        QCOMPARE(fs200.videoRect, QRect(0, 0, 3840, 2160));
        QCOMPARE(fs200.floatingBallCollapsedRect, QRect(0, 8, 24, 88));
        QCOMPARE(fs200.floatingBallExpandedRect, QRect(0, 8, 88, 88));
        QCOMPARE(fs200.floatingMenuAnchor, QPoint(104, 8));
        verifyFourCornersRoundTrip(fs200);
    }

    // Logical dp helpers match the stream menu layout constants exactly.
    const QRect logicalScreen(0, 0, 1920, 1080);
    QCOMPARE(topControlBarLogicalRect(logicalScreen), QRect(0, 0, 1920, 40));
    QCOMPARE(floatingBallLogicalRect(logicalScreen, false), QRect(0, 4, 12, 44));
    QCOMPARE(floatingBallLogicalRect(logicalScreen, true), QRect(0, 4, 44, 44));
    QCOMPARE(floatingMenuAnchorLogical(logicalScreen), QPoint(52, 4));
}

void OverlayInputTest::testThirtyMenuCyclesRelativeMode()
{
    const ViewportLayout layout = makeFullscreenLayout(
        3840, 2160, 3840, 2160, 2.0, StreamPresentationMode::FullscreenDesktop);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMouseMode(MouseInputMode::Relative);
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Fullscreen);

    uint32_t t = 1000;
    int leakedClicks = 0;
    int stuckKeysOrButtons = 0;

    for (int cycle = 0; cycle < 30; ++cycle) {
        QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
        QVERIFY(ctrl.isRemoteCaptureActive());

        // Simulate remote key + mouse button held prior to opening menu via shortcut or hotzone.
        if (cycle % 2 == 0) {
            // Even cycles: open via relative hotzone dwell (>= 250 ms) + left click with no buttons held.
            // First push virtual cursor into top-left floating ball hotzone.
            ctrl.setVirtualCursorPosition(10, 20);
            t += 600; // Past reopen cooldown
            auto m1 = ctrl.handleMouseMotion(0, 0, -2, -2, 0, false, t);
            QVERIFY(m1.forwardToRemote);
            QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);

            t += kDefaultRelativeHotzoneDwellMs + 10;
            auto m2 = ctrl.handleMouseMotion(0, 0, 0, 0, 0, false, t);
            QCOMPARE(ctrl.state(), OverlayInputState::LocalHotzoneHover);
            QVERIFY(m2.shouldExpandFloatingBall);

            // Click to enter OverlayMenuOpen — click must be consumed locally, zero leak.
            auto openDown = ctrl.handleMouseButton(kBtnLeft, true, 10, 20, false, true, false, t);
            if (openDown.forwardToRemote) ++leakedClicks;
            QVERIFY(openDown.shouldOpenMenu);
            QVERIFY(openDown.shouldReleaseCapture);
            QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);

            auto openUp = ctrl.handleMouseButton(kBtnLeft, false, 10, 20, false, true, false, t + 20);
            if (openUp.forwardToRemote) ++leakedClicks;
            QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);
        } else {
            // Odd cycles: hold remote key W and right button, then open via Ctrl+Alt+Shift+O.
            auto kDown = ctrl.handleKeyEvent(kKeyW, true, false, false, false, t);
            QVERIFY(kDown.forwardToRemote);
            auto rDown = ctrl.handleMouseButton(kBtnRight, true, 500, 500, false, false, false, t);
            QVERIFY(rDown.forwardToRemote);

            t += 30;
            auto openPlan = ctrl.handleKeyEvent(kKeyO, true, false, true, false, t);
            QVERIFY(openPlan.shouldOpenMenu);
            QVERIFY(openPlan.shouldRaiseAllRemoteKeys);
            QCOMPARE(openPlan.remoteButtonsToReleaseMask, kBtnRight);
            QCOMPARE(ctrl.remotePressedButtonsMask(), 0u);
            QCOMPARE(ctrl.remotePressedKeyCount(), 0);
            auto oUp = ctrl.handleKeyEvent(kKeyO, false, false, true, false, t + 15);
            QVERIFY(!oUp.forwardToRemote);
        }

        if (ctrl.remotePressedButtonsMask() != 0 || ctrl.remotePressedKeyCount() != 0) {
            ++stuckKeysOrButtons;
        }

        // Click inside menu — must NEVER leak to remote.
        t += 40;
        auto inDown = ctrl.handleMouseButton(kBtnLeft, true, 160, 120, true, false, false, t);
        auto inUp = ctrl.handleMouseButton(kBtnLeft, false, 160, 120, true, false, false, t + 20);
        if (inDown.forwardToRemote || inUp.forwardToRemote) ++leakedClicks;

        // Close menu via alternating methods: outside click vs Escape vs shortcut O.
        t += 40;
        if (cycle % 3 == 0) {
            auto outDown = ctrl.handleMouseButton(kBtnLeft, true, 1800, 1000, false, false, false, t);
            if (outDown.forwardToRemote) ++leakedClicks;
            QVERIFY(outDown.shouldCloseMenu);
            QCOMPARE(ctrl.state(), OverlayInputState::ClosingAndSettling);

            auto outUp = ctrl.handleMouseButton(kBtnLeft, false, 1800, 1000, false, false, false, t + 20);
            if (outUp.forwardToRemote) ++leakedClicks;
            QVERIFY(outUp.shouldRestoreCapture);
            QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
        } else if (cycle % 3 == 1) {
            auto escDown = ctrl.handleKeyEvent(kKeyEsc, true, true, false, false, t);
            QVERIFY(!escDown.forwardToRemote);
            auto escUp = ctrl.handleKeyEvent(kKeyEsc, false, true, false, false, t + 20);
            QVERIFY(!escUp.forwardToRemote);
            QVERIFY(escUp.shouldRestoreCapture);
            QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
        } else {
            auto closeDown = ctrl.handleKeyEvent(kKeyO, true, false, true, false, t);
            QVERIFY(closeDown.shouldCloseMenu);
            QVERIFY(closeDown.shouldRestoreCapture);
            auto closeUp = ctrl.handleKeyEvent(kKeyO, false, false, true, false, t + 15);
            QVERIFY(!closeUp.forwardToRemote);
            QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
        }

        // RED LINE: the VERY FIRST independent click and keypress after close MUST reach remote immediately.
        t += 5;
        auto firstClickDown = ctrl.handleMouseButton(kBtnLeft, true, 1920, 1080, false, false, false, t);
        auto firstClickUp = ctrl.handleMouseButton(kBtnLeft, false, 1920, 1080, false, false, false, t + 10);
        QVERIFY2(firstClickDown.forwardToRemote, "First mouse press after close must reach remote immediately");
        QVERIFY2(firstClickUp.forwardToRemote, "First mouse release after close must reach remote immediately");

        auto firstKeyDown = ctrl.handleKeyEvent(kKeyA, true, false, false, false, t + 15);
        auto firstKeyUp = ctrl.handleKeyEvent(kKeyA, false, false, false, false, t + 25);
        QVERIFY2(firstKeyDown.forwardToRemote, "First key press after close must reach remote immediately");
        QVERIFY2(firstKeyUp.forwardToRemote, "First key release after close must reach remote immediately");
    }

    QCOMPARE(leakedClicks, 0);
    QCOMPARE(stuckKeysOrButtons, 0);
}

void OverlayInputTest::testThirtyMenuCyclesAbsoluteVideoMode()
{
    const ViewportLayout layout = makeWindowedLayout(3072, 1808, 3840, 2160, 2.0);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMouseMode(MouseInputMode::AbsoluteVideo);
    ctrl.setCaptureState(true, false, true, false, SysKeysCaptureMode::Off);

    uint32_t t = 500;
    int leakedClicks = 0;

    for (int cycle = 0; cycle < 30; ++cycle) {
        // Move pointer into 80 px top control bar -> local hover, pauses remote forwarding.
        t += 50;
        auto hoverBar = ctrl.handleMouseMotion(2800, 30, 0, 0, 0, false, t);
        QCOMPARE(ctrl.state(), OverlayInputState::LocalHotzoneHover);
        QVERIFY(!hoverBar.forwardToRemote);
        QVERIFY(hoverBar.consumedLocally);

        // Click Control Center button -> opens menu, zero leak to remote.
        auto openDown = ctrl.handleMouseButton(kBtnLeft, true, 2800, 30, false, true, false, t + 10);
        auto openUp = ctrl.handleMouseButton(kBtnLeft, false, 2800, 30, false, true, false, t + 25);
        if (openDown.forwardToRemote || openUp.forwardToRemote) ++leakedClicks;
        QVERIFY(openDown.shouldOpenMenu);
        QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);

        // Click inside menu panel -> zero leak.
        auto menuClickDown = ctrl.handleMouseButton(kBtnLeft, true, 2600, 200, true, false, false, t + 40);
        auto menuClickUp = ctrl.handleMouseButton(kBtnLeft, false, 2600, 200, true, false, false, t + 55);
        if (menuClickDown.forwardToRemote || menuClickUp.forwardToRemote) ++leakedClicks;

        // Close by clicking outside in the video region -> consumed, zero leak, immediate restore.
        auto dismissDown = ctrl.handleMouseButton(kBtnLeft, true, 1500, 900, false, false, false, t + 70);
        auto dismissUp = ctrl.handleMouseButton(kBtnLeft, false, 1500, 900, false, false, false, t + 90);
        if (dismissDown.forwardToRemote || dismissUp.forwardToRemote) ++leakedClicks;
        QVERIFY(dismissDown.shouldCloseMenu);
        QVERIFY(dismissUp.shouldRestoreCapture);
        QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);

        // First independent click and key immediately go to remote.
        auto nextDown = ctrl.handleMouseButton(kBtnLeft, true, 1500, 900, false, false, false, t + 95);
        auto nextUp = ctrl.handleMouseButton(kBtnLeft, false, 1500, 900, false, false, false, t + 105);
        QVERIFY(nextDown.forwardToRemote);
        QVERIFY(nextUp.forwardToRemote);

        auto nextKeyDown = ctrl.handleKeyEvent(kKeyW, true, false, false, false, t + 110);
        auto nextKeyUp = ctrl.handleKeyEvent(kKeyW, false, false, false, false, t + 120);
        QVERIFY(nextKeyDown.forwardToRemote);
        QVERIFY(nextKeyUp.forwardToRemote);
    }

    QCOMPARE(leakedClicks, 0);
}

void OverlayInputTest::testThirtyMenuCyclesAbsoluteLocalMode()
{
    const ViewportLayout layout = makeFullscreenLayout(
        3840, 2160, 3840, 2160, 2.0, StreamPresentationMode::FullscreenExclusive);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMouseMode(MouseInputMode::AbsoluteLocal);
    ctrl.setCaptureState(true, false, true, true, SysKeysCaptureMode::Always);

    uint32_t t = 500;
    int leakedClicks = 0;

    for (int cycle = 0; cycle < 30; ++cycle) {
        // Hover over collapsed floating ball at (10, 40) -> expands ball & pauses remote forwarding.
        t += 50;
        auto hoverBall = ctrl.handleMouseMotion(10, 40, 0, 0, 0, false, t);
        QCOMPARE(ctrl.state(), OverlayInputState::LocalHotzoneHover);
        QVERIFY(hoverBall.shouldExpandFloatingBall);
        QVERIFY(!hoverBall.forwardToRemote);

        // Click expanded ball -> opens menu.
        auto openDown = ctrl.handleMouseButton(kBtnLeft, true, 30, 40, false, true, false, t + 10);
        auto openUp = ctrl.handleMouseButton(kBtnLeft, false, 30, 40, false, true, false, t + 20);
        if (openDown.forwardToRemote || openUp.forwardToRemote) ++leakedClicks;
        QVERIFY(openDown.shouldOpenMenu);
        QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);

        // Close via action item (e.g. ToggleStatsOverlay) -> immediate restore.
        auto closePlan = ctrl.requestCloseMenu(CloseTrigger::ActionItem, t + 40, false);
        QVERIFY(closePlan.shouldCloseMenu);
        QVERIFY(closePlan.shouldRestoreCapture);
        QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);

        // First independent click and first key immediately go to remote.
        auto firstClickDown = ctrl.handleMouseButton(kBtnLeft, true, 1200, 900, false, false, false, t + 45);
        auto firstClickUp = ctrl.handleMouseButton(kBtnLeft, false, 1200, 900, false, false, false, t + 55);
        QVERIFY(firstClickDown.forwardToRemote);
        QVERIFY(firstClickUp.forwardToRemote);

        auto firstKeyDown = ctrl.handleKeyEvent(kKeyA, true, false, false, false, t + 60);
        auto firstKeyUp = ctrl.handleKeyEvent(kKeyA, false, false, false, false, t + 70);
        QVERIFY(firstKeyDown.forwardToRemote);
        QVERIFY(firstKeyUp.forwardToRemote);
    }

    QCOMPARE(leakedClicks, 0);
}

void OverlayInputTest::testRelativeHeldButtonAndModifierNeverFalseTrigger()
{
    const ViewportLayout layout = makeFullscreenLayout(
        3840, 2160, 3840, 2160, 2.0, StreamPresentationMode::FullscreenDesktop);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMouseMode(MouseInputMode::Relative);
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Off);
    ctrl.setVirtualCursorPosition(5, 20);

    // 1. Holding left mouse button while dragging in top-left corner for 1000ms: never triggers.
    auto dragPress = ctrl.handleMouseButton(kBtnLeft, true, 5, 20, false, false, false, 1000);
    QVERIFY(dragPress.forwardToRemote);
    for (uint32_t dt = 0; dt <= 1000; dt += 100) {
        auto m = ctrl.handleMouseMotion(0, 0, -5, -5, kBtnLeft, false, 1000 + dt);
        QVERIFY(m.forwardToRemote);
        QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
        QVERIFY(!m.shouldExpandFloatingBall);
    }
    auto dragRelease = ctrl.handleMouseButton(kBtnLeft, false, 5, 20, false, false, false, 2050);
    QVERIFY(dragRelease.forwardToRemote);

    // 2. Holding modifier key while dwelling in corner for 1000ms: never triggers.
    for (uint32_t dt = 0; dt <= 1000; dt += 100) {
        auto m = ctrl.handleMouseMotion(0, 0, -2, -2, 0, true, 2100 + dt);
        QVERIFY(m.forwardToRemote);
        QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
    }

    // 3. Brief brush (< 250ms) without holding buttons: never triggers.
    ctrl.handleMouseMotion(0, 0, 0, 0, 0, false, 3500);
    ctrl.handleMouseMotion(0, 0, 0, 0, 0, false, 3700); // 200ms < 250ms
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
    // Move away resets dwell timer.
    ctrl.handleMouseMotion(0, 0, 300, 300, 0, false, 3720);
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
}

void OverlayInputTest::testCrossPanelFocusNoMuteNoDismiss()
{
    const ViewportLayout layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMuteOnFocusLoss(true);
    ctrl.setCaptureState(true, false, false, true, SysKeysCaptureMode::Off);

    auto openPlan = ctrl.openMenu(100);
    QVERIFY(openPlan.shouldOpenMenu);
    QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);

    // Switching focus across primary menu, secondary submenu, control bar, and floating ball
    // must NEVER mute audio or close the menu.
    for (const auto target : { FocusTarget::OverlayMenuPrimary,
                               FocusTarget::OverlayMenuSecondary,
                               FocusTarget::ControlBar,
                               FocusTarget::FloatingBall,
                               FocusTarget::OverlayMenuPrimary }) {
        const auto focusPlan = ctrl.onFocusChanged(target, 150);
        QVERIFY(!focusPlan.shouldMuteAudio);
        QVERIFY(!focusPlan.shouldCloseMenu);
        QVERIFY(!focusPlan.shouldHideOverlays);
        QVERIFY(!ctrl.isAudioMutedForFocusLoss());
        QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);
    }
}

void OverlayInputTest::testAltTabFocusLossNeverStealsCapture()
{
    const ViewportLayout layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMuteOnFocusLoss(true);
    ctrl.setMouseMode(MouseInputMode::Relative);
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Always);

    const uint64_t gen = ctrl.sessionGeneration();
    ctrl.openMenu(100);
    QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);

    // Alt+Tab to external app: must close menu, hide overlays, mute audio, and release capture.
    const auto lostPlan = ctrl.onFocusChanged(FocusTarget::ExternalApp, 200);
    QVERIFY(lostPlan.shouldCloseMenu);
    QVERIFY(lostPlan.shouldHideOverlays);
    QVERIFY(lostPlan.shouldMuteAudio);
    QVERIFY(ctrl.isAudioMutedForFocusLoss());
    QCOMPARE(ctrl.state(), OverlayInputState::BackgroundOrInvalidated);

    // Late close / settle callbacks while in background must NEVER steal capture.
    const auto lateClose = ctrl.completeMenuClose(gen, 320);
    QVERIFY(!lateClose.shouldRestoreCapture);
    QVERIFY(!ctrl.isRemoteCaptureActive());

    const auto lateSettled = ctrl.onWindowStateSettled(gen, layout, 350);
    QVERIFY(!lateSettled.shouldRestoreCapture);
    QVERIFY(!ctrl.isRemoteCaptureActive());

    // Returning focus to StreamWindow unmutes and restores StreamingRemote cleanly.
    const auto gainPlan = ctrl.onFocusChanged(FocusTarget::StreamWindow, 500);
    QVERIFY(gainPlan.shouldUnmuteAudio);
    QVERIFY(gainPlan.shouldSyncOverlays);
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
}

void OverlayInputTest::testMenuToggleFullscreenDefersRestoreUntilSettled()
{
    const ViewportLayout windowedLayout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const ViewportLayout fullscreenLayout = makeFullscreenLayout(
        1920, 1080, 1920, 1080, 1.0, StreamPresentationMode::FullscreenExclusive);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(windowedLayout, true, true);
    ctrl.setMouseMode(MouseInputMode::Relative);
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Fullscreen);

    const uint64_t gen = ctrl.sessionGeneration();
    ctrl.openMenu(100);

    // Menu dispatches ToggleFullScreen -> defer capture restore until window settles.
    const auto closePlan = ctrl.requestCloseMenu(CloseTrigger::ActionItem, 150, true);
    QVERIFY(closePlan.shouldCloseMenu);
    QVERIFY(!closePlan.shouldRestoreCapture);
    QVERIFY(ctrl.isCaptureRestoreDeferred());
    QCOMPARE(ctrl.state(), OverlayInputState::ClosingAndSettling);

    // Panel close animation finishes early before SDL fullscreen settles: still deferred!
    const auto prematureComplete = ctrl.completeMenuClose(gen, 270);
    QVERIFY(!prematureComplete.shouldRestoreCapture);
    QCOMPARE(ctrl.state(), OverlayInputState::ClosingAndSettling);

    // SDL window finishes fullscreen transition -> settles and restores capture immediately.
    const auto settled = ctrl.onWindowStateSettled(gen, fullscreenLayout, 310);
    QVERIFY(settled.shouldRestoreCapture);
    QVERIFY(!ctrl.isCaptureRestoreDeferred());
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
    QCOMPARE(ctrl.viewportLayout().topControlBarHeight, 0);

    // First click immediately delivered to remote.
    const auto click = ctrl.handleMouseButton(kBtnLeft, true, 960, 540, false, false, false, 320);
    QVERIFY(click.forwardToRemote);
}

void OverlayInputTest::testUncapturedBeforeMenuAndUngrabStayUncaptured()
{
    const ViewportLayout layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);

    // Case A: mouse was NOT captured before opening menu -> must stay uncaptured after close.
    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMouseMode(MouseInputMode::Relative);
    ctrl.setCaptureState(false, false, false, true, SysKeysCaptureMode::Off);

    const auto openA = ctrl.openMenu(100);
    QVERIFY(openA.shouldOpenMenu);
    QVERIFY(!openA.shouldReleaseCapture);
    QVERIFY(!ctrl.wasCapturedBeforeMenu());

    const auto closeA = ctrl.requestCloseMenu(CloseTrigger::ActionItem, 200, false);
    QVERIFY(!closeA.shouldRestoreCapture);
    QVERIFY(!ctrl.isRemoteCaptureActive());
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);

    // Case B: mouse WAS captured before menu, user picks UngrabInput -> stays uncaptured.
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Off);
    ctrl.openMenu(300);
    QVERIFY(ctrl.wasCapturedBeforeMenu());
    ctrl.cancelDeferredCaptureRestoreForUngrab();
    const auto closeB = ctrl.requestCloseMenu(CloseTrigger::ActionItem, 350, false);
    QVERIFY(!closeB.shouldRestoreCapture);
    QVERIFY(!ctrl.isRemoteCaptureActive());
}

void OverlayInputTest::testSessionGenerationInvalidatesLateCallbacks()
{
    const ViewportLayout layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setMouseMode(MouseInputMode::Relative);
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Always);

    const uint64_t gen1 = ctrl.sessionGeneration();
    ctrl.openMenu(100);
    ctrl.requestCloseMenu(CloseTrigger::ActionItem, 120, true); // Deferred restore pending for gen1

    // Network drop / reconnect bumps generation monotonically and clears pending restore.
    const auto reconnectInv = ctrl.invalidateSession(InvalidationReason::Reconnect, 200);
    const uint64_t gen2 = ctrl.sessionGeneration();
    QVERIFY(gen2 > gen1);
    QVERIFY(reconnectInv.shouldHideOverlays);
    QVERIFY(reconnectInv.shouldRaiseAllRemoteKeys);
    QCOMPARE(ctrl.state(), OverlayInputState::BackgroundOrInvalidated);

    // Late callbacks from gen1 must be completely ignored.
    const auto staleClose = ctrl.completeMenuClose(gen1, 250);
    const auto staleSettled = ctrl.onWindowStateSettled(gen1, layout, 260);
    QVERIFY(!staleClose.shouldRestoreCapture);
    QVERIFY(!staleSettled.shouldRestoreCapture);

    // Start new session generation, then destroy SDL HWND.
    ctrl.beginNewSessionGeneration(layout, true, true);
    const uint64_t gen3 = ctrl.sessionGeneration();
    QVERIFY(gen3 > gen2);
    ctrl.setCaptureState(true, true, false, false, SysKeysCaptureMode::Always);
    ctrl.openMenu(300);
    ctrl.requestCloseMenu(CloseTrigger::ActionItem, 310, true);

    const auto destroyInv = ctrl.invalidateSession(InvalidationReason::WindowDestroyed, 320);
    const uint64_t gen4 = ctrl.sessionGeneration();
    QVERIFY(gen4 > gen3);
    QVERIFY(destroyInv.shouldHideOverlays);
    QVERIFY(!ctrl.isWindowVisible());

    // Even a callback carrying gen4 after WindowDestroyed must NEVER restore capture.
    const auto postDestroyClose = ctrl.completeMenuClose(gen4, 400);
    const auto postDestroySettled = ctrl.onWindowStateSettled(gen4, layout, 410);
    QVERIFY(!postDestroyClose.shouldRestoreCapture);
    QVERIFY(!postDestroySettled.shouldRestoreCapture);
    QVERIFY(!ctrl.isRemoteCaptureActive());
}

void OverlayInputTest::testMoonlightHotkeysPreservedWhileMenuOpen()
{
    const ViewportLayout layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);

    StreamOverlayInputController ctrl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(true, false, false, true, SysKeysCaptureMode::Off);
    ctrl.openMenu(100);
    QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);

    // Ctrl+Alt+Shift+S (or any Moonlight special combo) must still route to hotkey dispatcher.
    const auto hotkeyPlan = ctrl.handleKeyEvent(kKeyS, true, false, false, true, 120);
    QVERIFY(hotkeyPlan.allowHotkeyDispatch);
    QVERIFY(!hotkeyPlan.forwardToRemote);

    // Ordinary typing inside menu stays local and never reaches remote.
    const auto normalKey = ctrl.handleKeyEvent(kKeyA, true, false, false, false, 130);
    QVERIFY(!normalKey.allowHotkeyDispatch);
    QVERIFY(!normalKey.forwardToRemote);
    QVERIFY(normalKey.consumedLocally);
}

void OverlayInputTest::testFocusCaptureRoundTrip_data()
{
    QTest::addColumn<int>("mouseMode");
    QTest::addColumn<int>("returnOrder");

    for (const auto mode : { MouseInputMode::Relative, MouseInputMode::AbsoluteVideo,
                             MouseInputMode::AbsoluteLocal }) {
        const auto name = mode == MouseInputMode::Relative ? QByteArray("relative") :
            mode == MouseInputMode::AbsoluteVideo ? QByteArray("absolute-video") : QByteArray("absolute-local");
        QTest::newRow(name + "-windowed") << int(mode) << int(ReturnOrder::FocusOnly);
        QTest::newRow(name + "-gain-before-restored") << int(mode) << int(ReturnOrder::FocusThenVisible);
        QTest::newRow(name + "-restored-before-gain") << int(mode) << int(ReturnOrder::VisibleThenFocus);
    }
}

void OverlayInputTest::testFocusCaptureRoundTrip()
{
    QFETCH(int, mouseMode);
    QFETCH(int, returnOrder);
    const auto mode = static_cast<MouseInputMode>(mouseMode);
    const auto order = static_cast<ReturnOrder>(returnOrder);
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const QPoint center = layout.videoRect.center();
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl(mode);
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());

    uint32_t ticks = 100;
    const auto key = [&](bool pressed) {
        const auto plan = ctrl.handleKeyEvent(kKeyA, pressed, false, false, false, ++ticks);
        return sdl.dispatchKey(plan, pressed);
    };
    const auto button = [&](bool pressed) {
        const auto plan = ctrl.handleMouseButton(kBtnLeft, pressed, center.x(), center.y(),
                                                 false, false, false, ++ticks);
        return sdl.dispatchButton(plan, pressed);
    };
    const auto focus = [&](FocusTarget target, bool nativeReady) {
        const auto plan = ctrl.onFocusChanged(target, ++ticks);
        sdl.apply(ctrl, plan, nativeReady);
        return plan;
    };
    const auto visibility = [&](bool visible, bool minimized, bool nativeReady) {
        const auto plan = ctrl.onWindowVisibilityChanged(visible, minimized, ++ticks);
        sdl.apply(ctrl, plan, nativeReady);
        return plan;
    };

    QVERIFY(key(true));
    QVERIFY(button(true));
    if (order == ReturnOrder::VisibleThenFocus) {
        visibility(true, true, false);
    }
    focus(FocusTarget::ExternalApp, false);
    focus(FocusTarget::ExternalApp, false);
    if (order == ReturnOrder::FocusThenVisible) {
        visibility(false, true, false);
    }
    QCOMPARE(sdl.keyRaises, 1);
    QCOMPARE(sdl.focusLossNotifications, 1);
    QCOMPARE(sdl.captureStops, 1);
    QCOMPARE(sdl.releasedButtons, kBtnLeft);
    QVERIFY(!sdl.state.wasCaptured);
    QVERIFY(!sdl.state.relativeModeActive);
    QVERIFY(!sdl.state.windowMouseGrabbed);
    QVERIFY(!key(false));
    QVERIFY(!button(false));
    QVERIFY(ctrl.diagnostics().focusCapturePending);

    if (order == ReturnOrder::FocusThenVisible) {
        QVERIFY(!focus(FocusTarget::StreamWindow, false).shouldRestoreCapture);
        visibility(false, true, false);
        QVERIFY(!focus(FocusTarget::StreamWindow, false).shouldRestoreCapture);
        QVERIFY(visibility(true, false, true).shouldRestoreCapture);
    } else {
        if (order == ReturnOrder::VisibleThenFocus) {
            QVERIFY(!visibility(true, false, false).shouldRestoreCapture);
        }
        const auto plan = focus(FocusTarget::StreamWindow, true);
        QVERIFY(plan.shouldRestoreCapture);
        QVERIFY(plan.captureSnapshotToRestore.has_value());
        QCOMPARE(plan.captureSnapshotToRestore->mouseMode, mode);
    }
    QVERIFY(!focus(FocusTarget::StreamWindow, true).shouldRestoreCapture);
    QVERIFY(!visibility(true, false, true).shouldRestoreCapture);
    QCOMPARE(sdl.captureStarts, 1);
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
    const auto capture = ctrl.diagnostics().capture;
    QVERIFY(capture.wasCaptured);
    QCOMPARE(capture.relativeModeActive, mode == MouseInputMode::Relative);
    QCOMPARE(capture.windowMouseGrabbed, mode == MouseInputMode::Relative);
    QCOMPARE(capture.fakeCaptureActive, mode != MouseInputMode::Relative);
    QCOMPARE(capture.pointerRegionLocked, mode != MouseInputMode::Relative);

    QVERIFY(key(true));
    QVERIFY(key(false));
    QVERIFY(!button(false)); // The button held before focus loss was already released.
    QVERIFY(button(true));
    QVERIFY(button(false));
    QVERIFY(sdl.dispatchMotion(ctrl.handleMouseMotion(center.x(), center.y(), 3, 2, 0, false, ++ticks)));
    QVERIFY(ctrl.handleMouseWheel(center.x(), center.y(), false).forwardToRemote);
    const QList<bool> expectedRemoteTransitions = {true, true, false};
    QCOMPARE(sdl.remoteKeys, expectedRemoteTransitions);
    QCOMPARE(sdl.remoteButtons, expectedRemoteTransitions);
    QCOMPARE(sdl.remoteMotion, 1);
    QCOMPARE(ctrl.remotePressedKeyCount(), 0);
    QCOMPARE(ctrl.remotePressedButtonsMask(), 0u);

    const auto diagnostics = ctrl.diagnostics();
    QCOMPARE(diagnostics.keyboard.received, 4u);
    QCOMPARE(diagnostics.keyboard.allowed, 3u);
    QCOMPARE(diagnostics.mouseButton.received, 5u);
    QCOMPARE(diagnostics.mouseButton.allowed, 3u);
    QCOMPARE(diagnostics.mouseMotion.received, 1u);
    QCOMPARE(diagnostics.mouseMotion.allowed, 1u);
    QCOMPARE(diagnostics.mouseWheel.received, 1u);
    QCOMPARE(diagnostics.mouseWheel.allowed, 1u);
    QCOMPARE(diagnostics.streamFocusLosses, 1u);
    QCOMPARE(diagnostics.externalFocusLosses, 1u);
    QVERIFY(diagnostics.lastStreamGainSequence > diagnostics.lastExternalLossSequence);
    QVERIFY(diagnostics.streamWindowFocused);
    QVERIFY(!diagnostics.focusCapturePending);
}

void OverlayInputTest::testOwnedFocusWaitsForStream()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());

    auto plan = ctrl.onFocusChanged(FocusTarget::ControlBar, 100);
    sdl.apply(ctrl, plan, false);
    QCOMPARE(sdl.captureStops, 0);
    QCOMPARE(sdl.keyRaises, 0);
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 110), false);
    for (const auto target : {FocusTarget::ControlBar, FocusTarget::OverlayMenuPrimary,
                              FocusTarget::OverlayMenuSecondary}) {
        plan = ctrl.onFocusChanged(target, 120);
        QVERIFY(!plan.shouldRestoreCapture);
        QVERIFY(!plan.shouldRaiseAllRemoteKeys);
        sdl.apply(ctrl, plan, false);
    }
    QCOMPARE(sdl.captureStarts, 0);
    const auto maximized = makeWindowedLayout(1920, 1080, 1920, 1080, 1.0);
    plan = ctrl.onWindowStateSettled(ctrl.sessionGeneration(), maximized, 130);
    QVERIFY(!plan.shouldRestoreCapture);
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::StreamWindow, 140), true);
    QCOMPARE(sdl.captureStarts, 1);
    QCOMPARE(ctrl.viewportLayout().clientRect, maximized.clientRect);

    sdl.apply(ctrl, ctrl.openMenu(150), true);
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::OverlayMenuPrimary, 160), false);
    plan = ctrl.onFocusChanged(FocusTarget::StreamWindow, 170);
    QVERIFY(!plan.shouldCloseMenu);
    QVERIFY(!plan.shouldReleaseCapture);
    QVERIFY(!plan.shouldRestoreCapture);
    QCOMPARE(ctrl.state(), OverlayInputState::OverlayMenuOpen);
    QCOMPARE(sdl.captureStarts, 1);
}

void OverlayInputTest::testManualUngrabSurvivesFocusChanges()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const auto center = layout.videoRect.center();
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 100), false);
    QVERIFY(ctrl.diagnostics().focusCapturePending);
    sdl.apply(ctrl, ctrl.cancelDeferredCaptureRestoreForUngrab(), false);
    QVERIFY(!ctrl.diagnostics().focusCapturePending);

    const auto gain = ctrl.onFocusChanged(FocusTarget::StreamWindow, 200);
    QVERIFY(!gain.shouldRestoreCapture);
    sdl.apply(ctrl, gain, true);
    QVERIFY(ctrl.diagnostics().userCaptureSuspended);
    QVERIFY(!ctrl.isRemoteCaptureActive());
    for (const auto pressed : {true, false}) {
        const auto plan = ctrl.handleMouseButton(kBtnLeft, pressed, center.x(), center.y(),
                                                 false, false, false, 210);
        QVERIFY(!plan.shouldRestoreCapture);
        QVERIFY(!plan.forwardToRemote);
        QVERIFY(ctrl.handleKeyEvent(kKeyA, pressed, false, false, false, 220).forwardToRemote);
    }
    QCOMPARE(sdl.captureStarts, 0);

    sdl.setCaptureActive(true); // Explicit second invocation of the toggle.
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.onUserCaptureToggled(), true);
    QVERIFY(!ctrl.diagnostics().userCaptureSuspended);
    sdl.setCaptureActive(false); // The hotkey handler has already balanced its key ledger.
    ctrl.setCaptureState(sdl.captureSnapshot());
    const auto ungrab = ctrl.onUserCaptureToggled();
    QVERIFY(!ungrab.shouldRaiseAllRemoteKeys);
    QVERIFY(!ungrab.shouldReleaseCapture);
    QVERIFY(ctrl.diagnostics().userCaptureSuspended);
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 240), false);
    const auto secondGain = ctrl.onFocusChanged(FocusTarget::StreamWindow, 250);
    sdl.apply(ctrl, secondGain, true);
    QVERIFY(!secondGain.shouldRestoreCapture);
    QCOMPARE(sdl.captureStarts, 1);
}

void OverlayInputTest::testFocusCaptureInvalidatedByModeOrGeneration()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());

    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 100), false);
    sdl.state.mouseMode = MouseInputMode::AbsoluteVideo;
    ctrl.setCaptureState(sdl.captureSnapshot());
    QVERIFY(!ctrl.diagnostics().focusCapturePending);
    QVERIFY(!ctrl.onFocusChanged(FocusTarget::StreamWindow, 110).shouldRestoreCapture);

    sdl.updateCapture(true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 120), false);
    const auto oldGain = ctrl.onFocusChanged(FocusTarget::StreamWindow, 130);
    QVERIFY(oldGain.streamCaptureRequestId.has_value());
    const auto oldGeneration = ctrl.sessionGeneration();
    sdl.apply(ctrl, ctrl.invalidateSession(InvalidationReason::Reconnect, 140), false);
    QVERIFY(!ctrl.onFocusChanged(FocusTarget::StreamWindow, 150).shouldRestoreCapture);
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    QVERIFY(!ctrl.onWindowStateSettled(oldGeneration, layout, 160).shouldRestoreCapture);
    QVERIFY(!ctrl.applyStreamCaptureRestore(oldGain, sdl, true));
    QVERIFY(!ctrl.onFocusChanged(FocusTarget::StreamWindow, 170).shouldRestoreCapture);
    QCOMPARE(sdl.captureStarts, 0);
}

void OverlayInputTest::testClickRecaptureConsumesWholeClick()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const auto center = layout.videoRect.center();
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    sdl.updateCapture(false);
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    uint32_t ticks = 100;
    const auto button = [&](bool pressed, bool physical = true) {
        return ctrl.handleMouseButton(kBtnLeft, pressed, center.x(), center.y(),
                                      false, false, false, ++ticks, physical);
    };

    QVERIFY(!button(false).shouldRestoreCapture);
    QVERIFY(!button(true, false).shouldRestoreCapture);
    QVERIFY(!button(false, false).shouldRestoreCapture);
    const auto down = button(true);
    QVERIFY(down.consumedLocally);
    QVERIFY(!sdl.dispatchButton(down, true));
    QVERIFY(!down.shouldRestoreCapture);
    QVERIFY(!ctrl.isRemoteCaptureActive());
    const auto up = button(false);
    QVERIFY(up.consumedLocally);
    QVERIFY(!sdl.dispatchButton(up, false));
    QVERIFY(up.shouldRestoreCapture);
    QVERIFY(ctrl.applyStreamCaptureRestore(up, sdl, true));
    QVERIFY(!ctrl.applyStreamCaptureRestore(up, sdl, true));
    QVERIFY(!button(false).forwardToRemote);
    QCOMPARE(ctrl.diagnostics().mouseButton.allowed, 0u);
    QVERIFY(sdl.remoteButtons.isEmpty());
    QVERIFY(sdl.dispatchButton(button(true), true));
    QVERIFY(sdl.dispatchButton(button(false), false));
    const QList<bool> expectedRemoteTransitions = {true, false};
    QCOMPARE(sdl.remoteButtons, expectedRemoteTransitions);
    QCOMPARE(ctrl.diagnostics().mouseButton.allowed, 2u);
    QCOMPARE(sdl.captureStarts, 1);
}

void OverlayInputTest::testRestoreUsesNativeReadback()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 100), false);

    const auto premature = ctrl.onFocusChanged(FocusTarget::StreamWindow, 110);
    QVERIFY(premature.shouldRestoreCapture);
    QVERIFY(!ctrl.applyStreamCaptureRestore(premature, sdl, false));
    QCOMPARE(sdl.captureStarts, 0);
    QVERIFY(ctrl.diagnostics().focusCapturePending);

    sdl.captureSucceeds = false;
    const auto gain = ctrl.onFocusChanged(FocusTarget::StreamWindow, 120);
    QVERIFY(ctrl.applyStreamCaptureRestore(gain, sdl, true));
    QCOMPARE(sdl.captureStarts, 1);
    QVERIFY(!ctrl.diagnostics().focusCapturePending);
    QVERIFY(!ctrl.diagnostics().capture.wasCaptured);
    QVERIFY(!ctrl.diagnostics().capture.windowMouseGrabbed);
    QVERIFY(!ctrl.onFocusChanged(FocusTarget::StreamWindow, 130).shouldRestoreCapture);
    QVERIFY(ctrl.handleKeyEvent(kKeyA, true, false, false, false, 140).forwardToRemote);
    QVERIFY(ctrl.handleKeyEvent(kKeyA, false, false, false, false, 150).forwardToRemote);
    QVERIFY(!ctrl.handleMouseMotion(500, 500, 1, 1, 0, false, 160).forwardToRemote);
}

void OverlayInputTest::testMinimizeReturnPermutations_data()
{
    QTest::addColumn<int>("route");
    QTest::addColumn<bool>("lostFirst");
    QTest::addColumn<QByteArray>("order");
    QTest::addColumn<int>("mode");
    for (int route = 0; route < 2; ++route) {
        for (const bool lostFirst : {false, true}) {
            std::array<char, 3> events{'G', 'R', 'S'};
            do {
                const QByteArray order(events.data(), 3);
                for (int mode = 0; mode < 3; ++mode) {
                    const QByteArray tag = QByteArray(route ? "taskbar-" : "gui-") +
                        (lostFirst ? "lost-min-" : "min-lost-") + order +
                        "-mode" + QByteArray::number(mode);
                    QTest::newRow(tag.constData()) << route << lostFirst << order << mode;
                }
            } while (std::next_permutation(events.begin(), events.end()));
        }
    }
}

void OverlayInputTest::testMinimizeReturnPermutations()
{
    QFETCH(int, route);
    QFETCH(bool, lostFirst);
    QFETCH(QByteArray, order);
    QFETCH(int, mode);
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const auto center = layout.videoRect.center();
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl(static_cast<MouseInputMode>(mode));
    WindowRaiseMailbox raise;
    const auto epoch = raise.open();
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());

    if (lostFirst) {
        sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 10), false);
    }
    sdl.apply(ctrl, ctrl.beginMinimizeReturn(epoch, 11), false);
    if (!lostFirst) {
        sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 12), false);
    }
    QVERIFY(!ctrl.handleKeyEvent(kKeyA, true, false, false, false, 13).forwardToRemote);
    QVERIFY(!ctrl.handleMouseButton(kBtnLeft, true, center.x(), center.y(), false, false, false, 13).forwardToRemote);
    QVERIFY(!ctrl.handleMouseMotion(center.x(), center.y(), 1, 1, 0, false, 13).forwardToRemote);
    QCOMPARE(sdl.captureStops, 1);
    if (!route) {
        QVERIFY(raise.enqueue(epoch));
        QVERIFY(raise.take(epoch)); // A reaches SDL's consuming side before notifications
    } else {
        QVERIFY(!raise.take(epoch)); // B is the OS restore; no activation request
    }
    WindowFocusFacts facts{false, true, true, false, FocusTarget::ExternalApp, true};
    uint32_t now = 20;
    for (const auto ev : order) {
        if (ev == 'G') {
            facts.keyboardFocus = true;
            facts.foreground = FocusTarget::StreamWindow;
        } else {
            facts.visible = true;
            facts.minimized = false;
        }
        const auto action = ctrl.reconcileMinimizeReturn(epoch, facts, ++now);
        sdl.apply(ctrl, action, facts.streamReady());
        if (!facts.streamReady()) {
            QCOMPARE(ctrl.state(), OverlayInputState::BackgroundOrInvalidated);
        }
    }

    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
    QVERIFY(ctrl.isRemoteCaptureActive());
    QCOMPARE(sdl.captureStarts, 1);
    QVERIFY(!ctrl.reconcileMinimizeReturn(epoch, facts, ++now).shouldRestoreCapture);
    QVERIFY(sdl.dispatchKey(ctrl.handleKeyEvent(kKeyA, true, false, false, false), true));
    QVERIFY(sdl.dispatchKey(ctrl.handleKeyEvent(kKeyA, false, false, false, false), false));
    QVERIFY(sdl.dispatchMotion(ctrl.handleMouseMotion(center.x(), center.y(), 1, 1, 0, false, ++now)));
    for (const bool press : {true, false}) {
        QVERIFY(sdl.dispatchButton(ctrl.handleMouseButton(kBtnLeft, press, center.x(), center.y(),
                                                         false, false, false, ++now), press));
    }
    const QList<bool> pair = {true, false};
    QCOMPARE(sdl.remoteKeys, pair);
    QCOMPARE(sdl.remoteButtons, pair);
    QCOMPARE(sdl.remoteMotion, 1);
    QCOMPARE(ctrl.remotePressedButtonsMask(), 0u);
    QCOMPARE(ctrl.remotePressedKeyCount(), 0);
}

void OverlayInputTest::testMinimizeReturnMissingGainAndLateLost()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    StreamOverlayInputController legacy;
    legacy.beginNewSessionGeneration(layout, true, true);
    legacy.onWindowVisibilityChanged(false, true, 10);
    legacy.onFocusChanged(FocusTarget::ExternalApp, 11);
    legacy.onWindowVisibilityChanged(true, false, 20);
    // Negative control: old notification-only integration is still blocked.
    QVERIFY(!legacy.handleKeyEvent(kKeyA, true, false, false, false).forwardToRemote);

    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    constexpr uint64_t epoch = 41;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.beginMinimizeReturn(epoch, 10), false);
    sdl.apply(ctrl, ctrl.onFocusChanged(FocusTarget::ExternalApp, 11), false);
    WindowFocusFacts facts{true, false, true, true, FocusTarget::ExternalApp, true};
    sdl.apply(ctrl, ctrl.reconcileMinimizeReturn(epoch, facts, 20), false);
    QCOMPARE(ctrl.state(), OverlayInputState::BackgroundOrInvalidated);
    QVERIFY(!ctrl.handleKeyEvent(kKeyA, true, false, false, false).forwardToRemote);

    facts.foreground = FocusTarget::StreamWindow;
    sdl.apply(ctrl, ctrl.reconcileMinimizeReturn(epoch, facts, 35), true);
    // No explicit GAIN; the next notification can even be an old LOST.
    sdl.apply(ctrl, ctrl.reconcileMinimizeReturn(epoch, facts, 36), true);
    QVERIFY(ctrl.handleKeyEvent(kKeyA, true, false, false, false).forwardToRemote);
    QVERIFY(ctrl.handleKeyEvent(kKeyA, false, false, false, false).forwardToRemote);
    QCOMPARE(ctrl.state(), OverlayInputState::StreamingRemote);
    QCOMPARE(sdl.captureStarts, 1);
    QCOMPARE(sdl.captureStops, 1);
}

void OverlayInputTest::testMinimizeReturnFailedGrabRetriesWithoutBlockingKbd()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const auto center = layout.videoRect.center();
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    constexpr uint64_t epoch = 42;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.beginMinimizeReturn(epoch, 10), false);
    const WindowFocusFacts focus{true, false, true, true, FocusTarget::StreamWindow, true};
    const auto attempt = ctrl.reconcileMinimizeReturn(epoch, focus, 11);
    QVERIFY(attempt.streamCaptureRequestId);
    sdl.captureSucceeds = false;
    QVERIFY(!ctrl.applyStreamCaptureRestore(attempt, sdl, true));
    QVERIFY(!ctrl.applyStreamCaptureRestore(attempt, sdl, true));
    QCOMPARE(sdl.captureStarts, 1);
    QVERIFY(!ctrl.isRemoteCaptureActive());
    QVERIFY(ctrl.handleKeyEvent(kKeyA, true, false, false, false).forwardToRemote);
    QVERIFY(ctrl.handleKeyEvent(kKeyA, false, false, false, false).forwardToRemote);
    QVERIFY(!ctrl.handleMouseMotion(center.x(), center.y(), 1, 1, 0, false, 12).forwardToRemote);
    sdl.captureSucceeds = true;
    QVERIFY(ctrl.applyStreamCaptureRestore(ctrl.reconcileMinimizeReturn(epoch, focus, 13), sdl, true));
    QVERIFY(ctrl.isRemoteCaptureActive());
    QCOMPARE(sdl.captureStarts, 2);
}

void OverlayInputTest::testMinimizeReturnLocalClickAndFences()
{
    const auto layout = makeWindowedLayout(1536, 904, 1920, 1080, 1.0);
    const auto center = layout.videoRect.center();
    StreamOverlayInputController ctrl;
    FakeSdlInput sdl;
    constexpr uint64_t epoch = 43;
    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.beginMinimizeReturn(epoch, 10), false);
    uint32_t now = 11;
    const auto click = [&](bool down, bool real, uint64_t stamp, bool chrome = false) {
        return ctrl.handleMouseButton(kBtnLeft, down, center.x(), center.y(),
                                      false, chrome, false, ++now, real, stamp);
    };
    QVERIFY(!click(true, false, epoch).consumedLocally);
    QVERIFY(!click(true, true, epoch - 1).consumedLocally);
    QVERIFY(!click(true, true, epoch, true).consumedLocally);
    QVERIFY(!click(true, true, 0).consumedLocally);
    const auto firstDown = click(true, true, epoch);
    QVERIFY(firstDown.consumedLocally);
    QVERIFY(!firstDown.forwardToRemote);
    QVERIFY(!firstDown.shouldRestoreCapture);
    const auto firstUp = click(false, true, epoch);
    QVERIFY(firstUp.consumedLocally);
    QVERIFY(!firstUp.forwardToRemote);
    QVERIFY(ctrl.applyStreamCaptureRestore(firstUp, sdl, true));
    QVERIFY(!ctrl.applyStreamCaptureRestore(firstUp, sdl, true));

    QVERIFY(sdl.dispatchButton(click(true, true, epoch), true));
    QVERIFY(sdl.dispatchButton(click(false, true, epoch), false));
    QCOMPARE(sdl.remoteButtons.size(), 2);

    ctrl.finishMinimizeReturn(epoch, false);
    sdl.apply(ctrl, ctrl.beginMinimizeReturn(epoch, ++now), false);
    sdl.apply(ctrl, ctrl.cancelDeferredCaptureRestoreForUngrab(), false);
    QVERIFY(!click(true, true, epoch).forwardToRemote);
    QVERIFY(!click(false, true, epoch).shouldRestoreCapture);
    QVERIFY(!ctrl.hasMinimizeReturn(epoch));

    ctrl.beginNewSessionGeneration(layout, true, true);
    ctrl.setCaptureState(sdl.captureSnapshot());
    sdl.apply(ctrl, ctrl.beginMinimizeReturn(epoch + 1, ++now), false);
    ctrl.setMouseMode(MouseInputMode::AbsoluteVideo);
    QVERIFY(!ctrl.hasMinimizeReturn(epoch + 1));
    ctrl.invalidateSession(InvalidationReason::Reconnect, ++now);
    QVERIFY(!ctrl.reconcileMinimizeReturn(epoch + 1,
        WindowFocusFacts{true, false, true, true, FocusTarget::StreamWindow, true}, ++now).shouldRestoreCapture);
}

QTEST_MAIN(OverlayInputTest)
#include "main.moc"
