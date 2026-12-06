#include <QtTest/QtTest>
#include <cmath>
#include <limits>

#include "streaming/streamruntimecontrollers.h"
#include "streaming/video/cascademenulayout.h"
#include "streaming/video/compactnetworkcadence.h"
#include "streaming/video/streamnetworkmetrics.h"

class StreamUiTest : public QObject
{
    Q_OBJECT

private slots:
    // --- Card 3A: CascadeMenuLayout anti-clipping tests ---
    void testCascadeFourCornersAndEdgesAutoFlip();
    void testCascadeTallContentEnablesScrolling();
    void testCascadeMultiMonitorNegativeCoords();
    void testCascadeHoverBridgeProtectsDiagonalTravel();

    // --- Card 3B: Runtime bitrate & non-hot-swap reconnect arbitration ---
    void testRapidBitrateClicksCoalesceToLatest();
    void testBitrateHostRejectionRollsBackAndParsesResponse();
    void testBitratePyrowaveIsolationAndSunshineAbrSync();
    void testNonHotSwapCancelKeepsStreamUninterrupted();
    void testSessionGenerationInvalidatesLateCallbacks();

    // --- Card 3C: Compact network metrics byte-delta & edge-case safety ---
    void testNetworkOverlayByteDeltaBitrateAndMissingFallback();
    void testNetworkOverlayCounterResetAndReconnectZeroNegativeOrNaN();

    // --- RC4-05: Independent 1000ms compact overlay cadence vs 500ms shared sampling ---
    void testCompactCadenceSharedVsCompactTimingMatrix();
    void testCompactCadencePauseCoalesceWrapAndReconnectReshow();
};

void StreamUiTest::testCascadeFourCornersAndEdgesAutoFlip()
{
    const QRect workArea(0, 0, 1920, 1040);

    // 1. Top-left fullscreen floating ball anchor (52, 4) -> submenu opens right.
    {
        CascadeMenuLayout::Input in;
        in.anchorLogical = QPoint(52, 4);
        in.boundsRect = workArea;
        in.primaryContentSize = QSize(256, 380);
        in.hasSubmenu = true;
        in.submenuContentSize = QSize(284, 340);
        in.activeParentRowTopInPrimary = 38;
        const auto res = CascadeMenuLayout::compute(in);

        QVERIFY(!res.submenuOnLeft);
        QVERIFY(workArea.contains(res.primaryRect));
        QVERIFY(workArea.contains(res.submenuRect));
        QCOMPARE(res.primaryRect.topLeft(), QPoint(52, 4));
        QCOMPARE(res.submenuRect.left(), res.primaryRect.right() + 1 + CascadeMenuLayout::kPanelGapDp);
    }

    // 2. Top-right window control center anchor near right edge -> submenu auto-flips left.
    {
        CascadeMenuLayout::Input in;
        in.anchorLogical = QPoint(1750, 44);
        in.boundsRect = workArea;
        in.primaryContentSize = QSize(256, 380);
        in.hasSubmenu = true;
        in.submenuContentSize = QSize(284, 340);
        in.activeParentRowTopInPrimary = 6;
        const auto res = CascadeMenuLayout::compute(in);

        QVERIFY(res.submenuOnLeft);
        QVERIFY(workArea.contains(res.primaryRect));
        QVERIFY(workArea.contains(res.submenuRect));
        QCOMPARE(res.submenuRect.right() + 1 + CascadeMenuLayout::kPanelGapDp, res.primaryRect.left());
    }

    // 3. Bottom-right corner -> submenu flips left and both panels clamp vertically above bottom edge.
    {
        CascadeMenuLayout::Input in;
        in.anchorLogical = QPoint(1880, 990);
        in.boundsRect = workArea;
        in.primaryContentSize = QSize(256, 380);
        in.hasSubmenu = true;
        in.submenuContentSize = QSize(284, 360);
        in.activeParentRowTopInPrimary = 320;
        const auto res = CascadeMenuLayout::compute(in);

        QVERIFY(res.submenuOnLeft);
        QVERIFY(workArea.contains(res.primaryRect));
        QVERIFY(workArea.contains(res.submenuRect));
        QVERIFY(res.primaryRect.bottom() <= workArea.bottom() - CascadeMenuLayout::kEdgeMarginDp);
        QVERIFY(res.submenuRect.bottom() <= workArea.bottom() - CascadeMenuLayout::kEdgeMarginDp);
    }

    // 4. Bottom-left corner -> submenu stays right and clamps above bottom edge.
    {
        CascadeMenuLayout::Input in;
        in.anchorLogical = QPoint(0, 950);
        in.boundsRect = workArea;
        in.primaryContentSize = QSize(256, 380);
        in.hasSubmenu = true;
        in.submenuContentSize = QSize(284, 360);
        in.activeParentRowTopInPrimary = 300;
        const auto res = CascadeMenuLayout::compute(in);

        QVERIFY(!res.submenuOnLeft);
        QVERIFY(workArea.contains(res.primaryRect));
        QVERIFY(workArea.contains(res.submenuRect));
        QVERIFY(res.primaryRect.left() >= workArea.left() + CascadeMenuLayout::kEdgeMarginDp);
        QVERIFY(res.submenuRect.bottom() <= workArea.bottom() - CascadeMenuLayout::kEdgeMarginDp);
    }
}

void StreamUiTest::testCascadeTallContentEnablesScrolling()
{
    const QRect shortScreen(0, 0, 800, 300);

    CascadeMenuLayout::Input in;
    in.anchorLogical = QPoint(40, 20);
    in.boundsRect = shortScreen;
    in.primaryContentSize = QSize(256, 440);
    in.hasSubmenu = true;
    in.submenuContentSize = QSize(284, 520);
    in.activeParentRowTopInPrimary = 64;

    const auto res = CascadeMenuLayout::compute(in);
    QVERIFY(res.primaryScrollable);
    QVERIFY(res.submenuScrollable);
    QVERIFY(shortScreen.contains(res.primaryRect));
    QVERIFY(shortScreen.contains(res.submenuRect));
    QCOMPARE(res.primaryRect.height(), shortScreen.height() - 2 * CascadeMenuLayout::kEdgeMarginDp);
    QCOMPARE(res.submenuRect.height(), shortScreen.height() - 2 * CascadeMenuLayout::kEdgeMarginDp);
}

void StreamUiTest::testCascadeMultiMonitorNegativeCoords()
{
    // Left secondary monitor positioned in negative virtual desktop coordinates
    const QRect negScreen(-1920, -240, 1920, 1080);

    // Near right edge of the negative monitor (x = -120) -> must flip left inside negScreen!
    CascadeMenuLayout::Input in;
    in.anchorLogical = QPoint(-120, -200);
    in.boundsRect = negScreen;
    in.primaryContentSize = QSize(256, 380);
    in.hasSubmenu = true;
    in.submenuContentSize = QSize(284, 340);
    in.activeParentRowTopInPrimary = 32;

    const auto res = CascadeMenuLayout::compute(in);
    QVERIFY(res.submenuOnLeft);
    QVERIFY(negScreen.contains(res.primaryRect));
    QVERIFY(negScreen.contains(res.submenuRect));
    QVERIFY(res.primaryRect.right() <= negScreen.right() - CascadeMenuLayout::kEdgeMarginDp);
    QVERIFY(res.submenuRect.left() >= negScreen.left() + CascadeMenuLayout::kEdgeMarginDp);
    QVERIFY(res.primaryRect.top() >= negScreen.top() + CascadeMenuLayout::kEdgeMarginDp);
}

void StreamUiTest::testCascadeHoverBridgeProtectsDiagonalTravel()
{
    // Rightward submenu
    CascadeMenuLayout::Input in;
    in.anchorLogical = QPoint(100, 100);
    in.boundsRect = QRect(0, 0, 1920, 1080);
    in.primaryContentSize = QSize(256, 360);
    in.hasSubmenu = true;
    in.submenuContentSize = QSize(284, 300);
    in.activeParentRowTopInPrimary = 64;
    const auto rightLayout = CascadeMenuLayout::compute(in);

    QVERIFY(!rightLayout.submenuOnLeft);
    const QPoint gapPoint(rightLayout.primaryRect.right() + 3,
                          rightLayout.primaryRect.top() + 80);
    QVERIFY(CascadeMenuLayout::isPointInHoverBridge(gapPoint, rightLayout));
    QVERIFY(!CascadeMenuLayout::isPointInHoverBridge(QPoint(10, 10), rightLayout));

    // Leftward flipped submenu
    in.anchorLogical = QPoint(1700, 100);
    const auto leftLayout = CascadeMenuLayout::compute(in);
    QVERIFY(leftLayout.submenuOnLeft);
    const QPoint leftGapPoint(leftLayout.primaryRect.left() - 3,
                              leftLayout.primaryRect.top() + 80);
    QVERIFY(CascadeMenuLayout::isPointInHoverBridge(leftGapPoint, leftLayout));
}

void StreamUiTest::testRapidBitrateClicksCoalesceToLatest()
{
    StreamRuntime::RuntimeBitrateCoordinator coord;
    coord.resetForSession(1, 20000, false, false);

    // Rapid 4 clicks: 10M, 25M, 40M, 80M
    const auto d1 = coord.requestBitrate(10000);
    QVERIFY(d1.shouldDispatch);
    QCOMPARE(d1.bitrateKbps, 10000);
    QCOMPARE(coord.status(), StreamRuntime::BitrateApplyStatus::PendingHostConfirm);

    const auto d2 = coord.requestBitrate(25000);
    QVERIFY(!d2.shouldDispatch);
    const auto d3 = coord.requestBitrate(40000);
    QVERIFY(!d3.shouldDispatch);
    const auto d4 = coord.requestBitrate(80000);
    QVERIFY(!d4.shouldDispatch);
    QCOMPARE(coord.pendingBitrateKbps(), 80000);
    QCOMPARE(coord.displayedBitrateKbps(), 80000);

    // First worker finishes -> must immediately coalesce and dispatch ONLY the latest 80M!
    const auto c1 = coord.onWorkerFinished(1, d1.requestId, true);
    QVERIFY(!c1.ignoredStale);
    QVERIFY(c1.accepted);
    QVERIFY(c1.nextDispatch.has_value());
    QCOMPARE(c1.nextDispatch->bitrateKbps, 80000);
    QCOMPARE(coord.status(), StreamRuntime::BitrateApplyStatus::PendingHostConfirm);

    // Latest worker finishes -> Applied at 80M, no further dispatches.
    const auto c2 = coord.onWorkerFinished(1, c1.nextDispatch->requestId, true);
    QVERIFY(!c2.ignoredStale);
    QVERIFY(c2.accepted);
    QVERIFY(!c2.nextDispatch.has_value());
    QCOMPARE(c2.effectiveBitrateKbps, 80000);
    QCOMPARE(coord.confirmedBitrateKbps(), 80000);
    QCOMPARE(coord.displayedBitrateKbps(), 80000);
    QCOMPARE(coord.status(), StreamRuntime::BitrateApplyStatus::Applied);
}

void StreamUiTest::testBitrateHostRejectionRollsBackAndParsesResponse()
{
    QString err;
    QVERIFY(StreamRuntime::RuntimeBitrateCoordinator::parseHostBitrateResponse(
        QStringLiteral("<root status_code=\"200\" status_message=\"OK\"/>"), &err));
    QVERIFY(!StreamRuntime::RuntimeBitrateCoordinator::parseHostBitrateResponse(
        QStringLiteral("<root status_code=\"500\" status_message=\"Encoder rejected\"/>"), &err));
    QCOMPARE(err, QStringLiteral("Encoder rejected"));
    QVERIFY(!StreamRuntime::RuntimeBitrateCoordinator::parseHostBitrateResponse(
        QStringLiteral("{\"success\":false}"), &err));
    QVERIFY(!StreamRuntime::RuntimeBitrateCoordinator::parseHostBitrateResponse(
        QString(), &err));

    StreamRuntime::RuntimeBitrateCoordinator coord;
    coord.resetForSession(2, 20000, false, false);
    const auto d = coord.requestBitrate(60000);
    QVERIFY(d.shouldDispatch);
    QCOMPARE(coord.displayedBitrateKbps(), 60000);

    const auto c = coord.onWorkerFinished(2, d.requestId, false, QStringLiteral("Encoder busy"));
    QVERIFY(!c.ignoredStale);
    QVERIFY(!c.accepted);
    QVERIFY(!c.shouldPersistPreference);
    QCOMPARE(c.fallbackBitrateKbps, 20000);
    QCOMPARE(coord.confirmedBitrateKbps(), 20000);
    QCOMPARE(coord.displayedBitrateKbps(), 20000);
    QCOMPARE(coord.status(), StreamRuntime::BitrateApplyStatus::RejectedFallback);
    QVERIFY(c.statusMessage.contains(QStringLiteral("回退")));
}

void StreamUiTest::testBitratePyrowaveIsolationAndSunshineAbrSync()
{
    StreamRuntime::RuntimeBitrateCoordinator pwCoord;
    pwCoord.resetForSession(3, 220000, /*isPyrowave=*/true, /*sunshineAbrActive=*/true);

    const auto d = pwCoord.requestBitrate(290000);
    QVERIFY(d.shouldDispatch);
    QVERIFY(d.isPyrowave);

    const auto c = pwCoord.onWorkerFinished(3, d.requestId, true);
    QVERIFY(c.accepted);
    QVERIFY(c.isPyrowave);
    QVERIFY(c.shouldPersistPreference);
    QVERIFY(c.shouldSyncSunshineAbr);
    QCOMPARE(c.effectiveBitrateKbps, 290000);
}

void StreamUiTest::testNonHotSwapCancelKeepsStreamUninterrupted()
{
    StreamRuntime::ReconnectPreferenceCoordinator rec;
    rec.resetForSession(5);

    const auto r1 = rec.recordPreferenceChange(5, QStringLiteral("resolution"), QStringLiteral("3840 × 2160"));
    QVERIFY(!r1.ignoredStale);
    QVERIFY(r1.promptVisible);
    QVERIFY(rec.hasPendingChanges());

    // User cancels reconnect -> zero interruption, settings stay persisted for next session.
    const auto cancel = rec.cancelReconnect(5);
    QVERIFY(!cancel.ignoredStale);
    QVERIFY(!cancel.shouldTriggerReconnect);
    QVERIFY(!cancel.promptVisible);
    QVERIFY(rec.hasPendingChanges());
    QVERIFY(!rec.isReconnectTriggered());

    // User later confirms reconnect -> triggers exactly once.
    const auto confirm1 = rec.confirmReconnect(5);
    QVERIFY(!confirm1.ignoredStale);
    QVERIFY(confirm1.shouldTriggerReconnect);
    const auto confirm2 = rec.confirmReconnect(5);
    QVERIFY(!confirm2.shouldTriggerReconnect);
}

void StreamUiTest::testSessionGenerationInvalidatesLateCallbacks()
{
    StreamRuntime::RuntimeBitrateCoordinator bitrate;
    bitrate.resetForSession(10, 20000, false, false);
    const auto d = bitrate.requestBitrate(40000);
    QVERIFY(d.shouldDispatch);

    // Session reconnects or disconnects -> generation advances to 11.
    bitrate.invalidateSession(11);
    const auto staleBitrate = bitrate.onWorkerFinished(10, d.requestId, true);
    QVERIFY(staleBitrate.ignoredStale);
    QCOMPARE(bitrate.confirmedBitrateKbps(), 20000);

    StreamRuntime::ReconnectPreferenceCoordinator rec;
    rec.resetForSession(10);
    rec.recordPreferenceChange(10, QStringLiteral("fps"), QStringLiteral("120 FPS"));
    rec.invalidateSession(11);
    const auto staleConfirm = rec.confirmReconnect(10);
    QVERIFY(staleConfirm.ignoredStale);
    QVERIFY(!staleConfirm.shouldTriggerReconnect);
}

void StreamUiTest::testNetworkOverlayByteDeltaBitrateAndMissingFallback()
{
    StreamNetworkMetrics::Tracker tracker;
    const uint64_t t0 = 10'000'000ULL; // 10s monotonic
    tracker.resetForConnection(1, t0, 1920, 1080);

    // Initial sample before any byte delta or decoder metrics: missing fields must be "—"
    const auto f0 = tracker.sampleFormatted(t0, 1000, false, 0, 0);
    QCOMPARE(f0.durationText, QStringLiteral("00:00:00"));
    QCOMPARE(f0.fpsText, QStringLiteral("—"));
    QCOMPARE(f0.rxBitrateText, QStringLiteral("—"));
    QCOMPARE(f0.rttText, QStringLiteral("—"));
    QCOMPARE(f0.decodeTimeText, QStringLiteral("—"));
    QCOMPARE(f0.frameLossText, QStringLiteral("—"));
    QCOMPARE(f0.resolutionText, QStringLiteral("1080P"));
    // Verify no fabricated UDP P2P line exists.
    for (const QString& line : f0.lines()) {
        QVERIFY(!line.contains(QStringLiteral("P2P"), Qt::CaseInsensitive));
    }

    // Publish real decoder metrics and advance 1 second with 2,500,000 received bytes (= 20.0 Mbps).
    const uint64_t t1 = t0 + 1'000'000ULL;
    StreamNetworkMetrics::DecoderMetricsSample dec;
    dec.hasFps = true;
    dec.renderedFps = 59.8;
    dec.hasDecodeTime = true;
    dec.decodeTimeMs = 1.65;
    dec.hasFrameLoss = true;
    dec.frameLossPercent = 0.2;
    dec.width = 2560;
    dec.height = 1440;
    dec.publishedAtUs = t1;
    tracker.publishDecoderMetrics(1, dec);

    const auto f1 = tracker.sampleFormatted(t1, 1000 + 2'500'000ULL, true, 8, 1);
    QCOMPARE(f1.durationText, QStringLiteral("00:00:01"));
    QCOMPARE(f1.fpsText, QStringLiteral("60 fps"));
    QCOMPARE(f1.rxBitrateText, QStringLiteral("20.0 Mbps"));
    QCOMPARE(f1.rttText, QStringLiteral("8 ms"));
    QCOMPARE(f1.decodeTimeText, QStringLiteral("1.6 ms frm."));
    QCOMPARE(f1.frameLossText, QStringLiteral("0.2% loss"));
    QCOMPARE(f1.resolutionText, QStringLiteral("1440P"));

    // Low bitrate sample: 50,000 bytes in 1 second = 400.0 Kbps
    const uint64_t t2 = t1 + 1'000'000ULL;
    const auto f2 = tracker.sampleFormatted(t2, 1000 + 2'550'000ULL, true, 9, 1);
    QCOMPARE(f2.rxBitrateText, QStringLiteral("400.0 Kbps"));
}

void StreamUiTest::testNetworkOverlayCounterResetAndReconnectZeroNegativeOrNaN()
{
    StreamNetworkMetrics::Tracker tracker;
    const uint64_t t0 = 5'000'000ULL;
    tracker.resetForConnection(1, t0, 3840, 2160);

    // Establish baseline and valid reading
    tracker.sample(t0, 5'000'000ULL, true, 10, 1);
    const auto valid = tracker.sample(t0 + 1'000'000ULL, 7'500'000ULL, true, 10, 1);
    QVERIFY(valid.hasRxBitrate);
    QVERIFY(valid.rxBitrateMbps > 19.0 && valid.rxBitrateMbps < 21.0);

    // Simulate abrupt counter reset to 0 (e.g. socket reset / reconnect) -> must NOT produce negative or NaN!
    const auto afterDrop = tracker.sampleFormatted(t0 + 2'000'000ULL, 0ULL, false, 0, 0);
    QCOMPARE(afterDrop.rxBitrateText, QStringLiteral("—"));
    QVERIFY(!afterDrop.rxBitrateText.contains(QLatin1Char('-')));
    QVERIFY(!afterDrop.rxBitrateText.contains(QStringLiteral("nan"), Qt::CaseInsensitive));

    // Inject malformed NaN / negative decoder sample -> sanitized to "—"
    StreamNetworkMetrics::DecoderMetricsSample bad;
    bad.hasFps = true;
    bad.renderedFps = std::numeric_limits<double>::quiet_NaN();
    bad.hasDecodeTime = true;
    bad.decodeTimeMs = -3.5;
    bad.hasFrameLoss = true;
    bad.frameLossPercent = std::numeric_limits<double>::infinity();
    bad.publishedAtUs = t0 + 2'500'000ULL;
    tracker.publishDecoderMetrics(1, bad);

    const auto afterBad = tracker.sampleFormatted(t0 + 2'500'000ULL, 100'000ULL, true, 12, 0);
    QCOMPARE(afterBad.fpsText, QStringLiteral("—"));
    QCOMPARE(afterBad.decodeTimeText, QStringLiteral("—"));
    QCOMPARE(afterBad.frameLossText, QStringLiteral("—"));

    // Reconnect advances generation to 2 and resets duration back to 00:00:00.
    // Late decoder metrics from generation 1 must be ignored.
    const uint64_t tReconnect = 50'000'000ULL;
    tracker.resetForConnection(2, tReconnect, 1920, 1080);
    StreamNetworkMetrics::DecoderMetricsSample staleGen1;
    staleGen1.hasFps = true;
    staleGen1.renderedFps = 144.0;
    staleGen1.publishedAtUs = tReconnect;
    tracker.publishDecoderMetrics(1, staleGen1);

    const auto afterReconnect = tracker.sampleFormatted(tReconnect, 0ULL, false, 0, 0);
    QCOMPARE(afterReconnect.durationText, QStringLiteral("00:00:00"));
    QCOMPARE(afterReconnect.fpsText, QStringLiteral("—"));
    QCOMPARE(afterReconnect.resolutionText, QStringLiteral("1080P"));
}

void StreamUiTest::testCompactCadenceSharedVsCompactTimingMatrix()
{
    StreamNetworkMetrics::CompactNetworkCadence cadence;
    QCOMPARE(cadence.sharedSampleIntervalMs(), 500U);
    QCOMPARE(cadence.compactPublishIntervalMs(), 1000U);

    cadence.reset(1);

    // ticks=0: forced first-frame publish + shared sample
    const auto d0 = cadence.evaluate(0, /*compactVisible=*/true);
    QCOMPARE(d0.generation, 1ULL);
    QVERIFY(d0.shouldSampleShared);
    QVERIFY(d0.shouldPublishCompact);
    QVERIFY(d0.forcePublish);
    QCOMPARE(cadence.lastSharedSampleMs(), 0ULL);
    QCOMPARE(cadence.lastCompactPublishMs(), 0ULL);
    QCOMPARE(cadence.nextWaitMs(0, true), 500U);

    // ticks=499: neither shared nor compact due
    const auto d499 = cadence.evaluate(499, true);
    QVERIFY(!d499.shouldSampleShared);
    QVERIFY(!d499.shouldPublishCompact);
    QVERIFY(!d499.forcePublish);
    QCOMPARE(cadence.nextWaitMs(499, true), 1U);

    // ticks=500: shared/control-bar updates, compact does NOT publish or advance timestamp
    const auto d500 = cadence.evaluate(500, true);
    QVERIFY(d500.shouldSampleShared);
    QVERIFY(!d500.shouldPublishCompact);
    QVERIFY(!d500.forcePublish);
    QCOMPARE(cadence.lastSharedSampleMs(), 500ULL);
    QCOMPARE(cadence.lastCompactPublishMs(), 0ULL);
    QCOMPARE(cadence.nextWaitMs(500, true), 500U);

    // ticks=999: neither due
    const auto d999 = cadence.evaluate(999, true);
    QVERIFY(!d999.shouldSampleShared);
    QVERIFY(!d999.shouldPublishCompact);
    QVERIFY(!d999.forcePublish);
    QCOMPARE(cadence.nextWaitMs(999, true), 1U);

    // ticks=1000: compact publishes 1st scheduled tick alongside shared sample
    const auto d1000 = cadence.evaluate(1000, true);
    QVERIFY(d1000.shouldSampleShared);
    QVERIFY(d1000.shouldPublishCompact);
    QVERIFY(!d1000.forcePublish);
    QCOMPARE(cadence.lastSharedSampleMs(), 1000ULL);
    QCOMPARE(cadence.lastCompactPublishMs(), 1000ULL);

    // ticks=1500: shared updates, compact stays silent
    const auto d1500 = cadence.evaluate(1500, true);
    QVERIFY(d1500.shouldSampleShared);
    QVERIFY(!d1500.shouldPublishCompact);
    QVERIFY(!d1500.forcePublish);
    QCOMPARE(cadence.lastSharedSampleMs(), 1500ULL);
    QCOMPARE(cadence.lastCompactPublishMs(), 1000ULL);

    // ticks=2000: compact publishes 2nd scheduled tick
    const auto d2000 = cadence.evaluate(2000, true);
    QVERIFY(d2000.shouldSampleShared);
    QVERIFY(d2000.shouldPublishCompact);
    QVERIFY(!d2000.forcePublish);
    QCOMPARE(cadence.lastSharedSampleMs(), 2000ULL);
    QCOMPARE(cadence.lastCompactPublishMs(), 2000ULL);

    // While compact is hidden, shared 500ms sampling continues and compact timestamp stays frozen
    const auto d2500 = cadence.evaluate(2500, /*compactVisible=*/false);
    QVERIFY(d2500.shouldSampleShared);
    QVERIFY(!d2500.shouldPublishCompact);
    QCOMPARE(cadence.lastCompactPublishMs(), 2000ULL);
    QCOMPARE(cadence.nextWaitMs(2600, false), 400U);

    const auto d3000 = cadence.evaluate(3000, /*compactVisible=*/false);
    QVERIFY(d3000.shouldSampleShared);
    QVERIFY(!d3000.shouldPublishCompact);
    QCOMPARE(cadence.lastCompactPublishMs(), 2000ULL);

    // Verify nextWaitMs picks the nearest deadline when shared & compact phases drift
    StreamNetworkMetrics::CompactNetworkCadence phaseTest;
    phaseTest.reset(1);
    QVERIFY(phaseTest.evaluate(0, true).shouldPublishCompact);
    QVERIFY(phaseTest.evaluate(520, true).shouldSampleShared);
    // At t=520: next shared is 1020 (500ms away), next compact is 1000 (480ms away) -> 480ms!
    QCOMPARE(phaseTest.nextWaitMs(520, true), 480U);
}

void StreamUiTest::testCompactCadencePauseCoalesceWrapAndReconnectReshow()
{
    // 1. Pause / skipped multiple ticks -> coalesce into a single latest publish
    {
        StreamNetworkMetrics::CompactNetworkCadence cadence;
        cadence.reset(1);
        QVERIFY(cadence.evaluate(0, true).shouldPublishCompact);

        const auto afterPause = cadence.evaluate(3400, true);
        QVERIFY(afterPause.shouldSampleShared);
        QVERIFY(afterPause.shouldPublishCompact);
        QVERIFY(!afterPause.forcePublish);
        QCOMPARE(cadence.lastCompactPublishMs(), 3400ULL);

        // Next immediate tick must NOT replay missed intermediate ticks
        const auto afterImmediate = cadence.evaluate(3401, true);
        QVERIFY(!afterImmediate.shouldSampleShared);
        QVERIFY(!afterImmediate.shouldPublishCompact);

        const auto nextShared = cadence.evaluate(3900, true);
        QVERIFY(nextShared.shouldSampleShared);
        QVERIFY(!nextShared.shouldPublishCompact);

        const auto nextCompact = cadence.evaluate(4400, true);
        QVERIFY(nextCompact.shouldSampleShared);
        QVERIFY(nextCompact.shouldPublishCompact);
    }

    // 2. 32-bit SDL_GetTicks() wrap-around safety
    {
        StreamNetworkMetrics::CompactNetworkCadence cadence;
        cadence.reset(2);
        const uint32_t t0 = 0xFFFFFF00U; // 256 ms before Uint32 wrap
        const auto d0 = cadence.evaluateTicks32(t0, true);
        QVERIFY(d0.shouldSampleShared);
        QVERIFY(d0.shouldPublishCompact);
        QVERIFY(d0.forcePublish);

        QCOMPARE(cadence.nextWaitMsTicks32(t0 + 250U, true), 250U);
        QCOMPARE(cadence.nextWaitMsTicks32(t0 + 300U, true), 200U); // crossed 0

        const auto d499 = cadence.evaluateTicks32(t0 + 499U, true);
        QVERIFY(!d499.shouldSampleShared);
        QVERIFY(!d499.shouldPublishCompact);

        const auto d500 = cadence.evaluateTicks32(t0 + 500U, true);
        QVERIFY(d500.shouldSampleShared);
        QVERIFY(!d500.shouldPublishCompact);

        const auto d999 = cadence.evaluateTicks32(t0 + 999U, true);
        QVERIFY(!d999.shouldSampleShared);
        QVERIFY(!d999.shouldPublishCompact);

        const auto d1000 = cadence.evaluateTicks32(t0 + 1000U, true);
        QVERIFY(d1000.shouldSampleShared);
        QVERIFY(d1000.shouldPublishCompact);
        QVERIFY(!d1000.forcePublish);
    }

    // 3. 64-bit counter wrap-around safety
    {
        StreamNetworkMetrics::CompactNetworkCadence cadence;
        cadence.reset(3);
        const uint64_t t0 = std::numeric_limits<uint64_t>::max() - 255ULL;
        QVERIFY(cadence.evaluate(t0, true).shouldPublishCompact);
        QVERIFY(!cadence.evaluate(t0 + 499ULL, true).shouldSampleShared);
        const auto d500 = cadence.evaluate(t0 + 500ULL, true);
        QVERIFY(d500.shouldSampleShared);
        QVERIFY(!d500.shouldPublishCompact);
        const auto d1000 = cadence.evaluate(t0 + 1000ULL, true);
        QVERIFY(d1000.shouldSampleShared);
        QVERIFY(d1000.shouldPublishCompact);
    }

    // 4. Reconnect new generation immediately delivers first frame
    {
        StreamNetworkMetrics::CompactNetworkCadence cadence;
        cadence.reset(10);
        QVERIFY(cadence.evaluate(1000, true).shouldPublishCompact);

        // Reconnect 50ms later with generation 11 -> must publish immediately
        cadence.reset(11);
        const auto dReconnect = cadence.evaluate(1050, true);
        QCOMPARE(dReconnect.generation, 11ULL);
        QVERIFY(dReconnect.shouldSampleShared);
        QVERIFY(dReconnect.shouldPublishCompact);
        QVERIFY(dReconnect.forcePublish);

        const auto dSameTick = cadence.evaluate(1050, true);
        QVERIFY(!dSameTick.shouldSampleShared);
        QVERIFY(!dSameTick.shouldPublishCompact);
    }

    // 5. Hide -> re-show immediately delivers fresh snapshot without waiting 1000ms
    {
        StreamNetworkMetrics::CompactNetworkCadence cadence;
        cadence.reset(12);
        // Initial connect while hidden: shared samples, compact waits until visible
        const auto hiddenStart = cadence.evaluate(0, /*compactVisible=*/false);
        QVERIFY(hiddenStart.shouldSampleShared);
        QVERIFY(!hiddenStart.shouldPublishCompact);
        QVERIFY(!cadence.hasCompactPublishBaseline());

        // User enables overlay at t=250ms -> immediate first frame!
        cadence.requestImmediatePublish();
        QCOMPARE(cadence.nextWaitMs(250, true), 0U);
        const auto firstShown = cadence.evaluate(250, true);
        QVERIFY(firstShown.shouldSampleShared);
        QVERIFY(firstShown.shouldPublishCompact);
        QVERIFY(firstShown.forcePublish);

        // Hide at t=750ms, then re-show at t=900ms (only 650ms after 250ms, 150ms after 750ms)
        const auto hiddenAgain = cadence.evaluate(750, false);
        QVERIFY(hiddenAgain.shouldSampleShared);
        QVERIFY(!hiddenAgain.shouldPublishCompact);
        QCOMPARE(cadence.lastCompactPublishMs(), 250ULL);

        cadence.requestImmediatePublish();
        const auto reshow = cadence.evaluate(900, true);
        QVERIFY(reshow.shouldSampleShared);
        QVERIFY(reshow.shouldPublishCompact);
        QVERIFY(reshow.forcePublish);
        QCOMPARE(cadence.lastCompactPublishMs(), 900ULL);

        // Next scheduled cadence starts from 900ms (500ms shared @1400, 1000ms compact @1900)
        const auto d1400 = cadence.evaluate(1400, true);
        QVERIFY(d1400.shouldSampleShared);
        QVERIFY(!d1400.shouldPublishCompact);

        const auto d1900 = cadence.evaluate(1900, true);
        QVERIFY(d1900.shouldSampleShared);
        QVERIFY(d1900.shouldPublishCompact);
        QVERIFY(!d1900.forcePublish);
    }
}

QTEST_MAIN(StreamUiTest)
#include "main.moc"
