#include "streaming/video/compactnetworkcadence.h"
#include "streaming/video/streamcontrolbarwindow.h"
#include "streaming/video/streamnetworkoverlaywindow.h"

#include <QFontMetrics>
#include <QScreen>
#include <QtTest>

class ObservedOverlay : public StreamNetworkOverlayWindow
{
public:
    QImage pixels;
    int paints = 0;
    int geometryAndExposeEvents = 0;

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Move || event->type() == QEvent::Resize ||
            event->type() == QEvent::Expose) {
            ++geometryAndExposeEvents;
        }
        return StreamNetworkOverlayWindow::event(event);
    }

    void paintEvent(QPaintEvent* event) override
    {
        StreamNetworkOverlayWindow::paintEvent(event);

        // Inspect the surface painted by the production QRasterWindow in this
        // event, before Qt returns it to the platform backing store.
        QPoint offset;
        auto* device = redirected(&offset);
        if (device != nullptr && device->devType() == QInternal::Image) {
            pixels = static_cast<const QImage*>(device)->copy();
        }
        ++paints;
    }
};

class OverlayPaintTest : public QObject
{
    Q_OBJECT

private slots:
    void redrawsChangedTextWithoutWindowEvents()
    {
        ObservedOverlay overlay;
        const QRect videoRect(QGuiApplication::primaryScreen()->availableGeometry().topLeft() +
                                  QPoint(40, 40), QSize(420, 270));
        StreamNetworkMetrics::RawSnapshot sample;
        sample.hasDuration = true;
        sample.hasFps = true;
        sample.renderedFps = 60;
        const auto first = StreamNetworkMetrics::formatSnapshot(sample);
        overlay.setMetricsDisplay(first);
        overlay.showOverlay(videoRect);
        QVERIFY(QTest::qWaitForWindowExposed(&overlay));
        QTRY_VERIFY(!overlay.pixels.isNull() && !overlay.needsEventProcessing());
        QTest::qWait(60);

        const QRect geometry = overlay.geometry();
        const int previousWindowEvents = overlay.geometryAndExposeEvents;
        const int previousPaints = overlay.paints;
        const QImage previousPixels = overlay.pixels;
        overlay.setMetricsDisplay(first);
        QVERIFY(!overlay.needsEventProcessing());

        sample.elapsedMs = 1000;
        sample.renderedFps = 59;
        overlay.setMetricsDisplay(StreamNetworkMetrics::formatSnapshot(sample));
        QVERIFY(overlay.needsEventProcessing());
        QCOMPARE(overlay.paints, previousPaints);
        QTRY_VERIFY(overlay.paints > previousPaints && !overlay.needsEventProcessing());
        QCOMPARE(overlay.geometry(), geometry);
        QCOMPARE(overlay.geometryAndExposeEvents, previousWindowEvents);
        QCOMPARE(overlay.pixels.size(), previousPixels.size());
        QVERIFY(overlay.pixels != previousPixels);
        const QRect durationRow(0, 0, overlay.pixels.width(),
                                qRound(22 * overlay.devicePixelRatio()));
        QVERIFY(overlay.pixels.copy(durationRow) != previousPixels.copy(durationRow));

        // Hiding between request and paint stops SDL wakeups. A further
        // hidden sample must be present in the first paint on re-show.
        sample.elapsedMs = 2000;
        overlay.setMetricsDisplay(StreamNetworkMetrics::formatSnapshot(sample));
        QVERIFY(overlay.needsEventProcessing());
        overlay.hideOverlay();
        QVERIFY(!overlay.needsEventProcessing());
        sample.elapsedMs = 3000;
        overlay.setMetricsDisplay(StreamNetworkMetrics::formatSnapshot(sample));
        QVERIFY(!overlay.needsEventProcessing());
        const auto priorToReshow = overlay.pixels.copy(durationRow);
        overlay.showOverlay(videoRect);
        QTRY_VERIFY(!overlay.needsEventProcessing() && overlay.pixels.copy(durationRow) != priorToReshow);
    }

    void cadence1000MsDrivesPixelsAndSkipsRedundantPaints()
    {
        ObservedOverlay overlay;
        StreamControlBarWindow controlBar;
        const QRect screenAvail = QGuiApplication::primaryScreen()->availableGeometry();
        const QRect parentRect(screenAvail.topLeft() + QPoint(30, 30), QSize(640, 360));
        const QRect videoRect(parentRect.x(), parentRect.y() + 36,
                              parentRect.width(), parentRect.height() - 36);

        controlBar.showBar(parentRect);
        overlay.showOverlay(videoRect);
        QVERIFY(QTest::qWaitForWindowExposed(&overlay));
        QTRY_VERIFY(!overlay.pixels.isNull() && !overlay.needsEventProcessing());
        QTest::qWait(40);

        StreamNetworkMetrics::CompactNetworkCadence cadence;
        StreamNetworkMetrics::Tracker tracker;
        const uint64_t connectStartUs = 10'000'000ULL;
        cadence.reset(1);
        tracker.resetForConnection(1, connectStartUs, 1920, 1080);

        int sharedSamples = 0;
        int compactPublishes = 0;
        StreamNetworkMetrics::FormattedDisplay lastPublishedDisplay;

        auto stepCadence = [&](uint64_t tickMs,
                               bool compactVisible,
                               uint64_t rtpBytes,
                               bool hasRtt,
                               uint32_t rttMs,
                               const StreamNetworkMetrics::DecoderMetricsSample* decSample) {
            const auto d = cadence.evaluate(tickMs, compactVisible);
            if (!d.shouldSampleShared) {
                return d;
            }
            ++sharedSamples;
            const uint64_t nowUs = connectStartUs + tickMs * 1000ULL;
            if (decSample != nullptr) {
                StreamNetworkMetrics::DecoderMetricsSample s = *decSample;
                s.publishedAtUs = nowUs;
                tracker.publishDecoderMetrics(1, s);
            }
            const auto raw = tracker.sample(nowUs, rtpBytes, hasRtt, rttMs, 1);
            if (controlBar.isBarVisible() && raw.hasDuration) {
                controlBar.setConnectionElapsedMs(raw.elapsedMs);
            }
            if (controlBar.isBarVisible() && raw.hasRtt) {
                controlBar.setNetworkSignalColor(
                    raw.rttMs >= 100 ? QColor(0xD9, 0x43, 0x4E)
                                     : (raw.rttMs >= 45 ? QColor(0xE6, 0x9B, 0x24)
                                                        : QColor(0x16, 0xE2, 0x94)));
            }
            if (d.shouldPublishCompact) {
                ++compactPublishes;
                lastPublishedDisplay = StreamNetworkMetrics::formatSnapshot(raw);
                overlay.setMetricsDisplay(lastPublishedDisplay);
            }
            return d;
        };

        auto rowBand = [&](int rowIndex) {
            QFont mono(QStringLiteral("Consolas"));
            mono.setPixelSize(11);
            const int lineH = qMax(14, QFontMetrics(mono).height());
            const int stride = lineH + 3;
            const qreal dpr = overlay.devicePixelRatio();
            const int y = qRound((8 + rowIndex * stride) * dpr);
            const int h = qRound(lineH * dpr);
            return QRect(0, y, overlay.pixels.width(), h).intersected(overlay.pixels.rect());
        };

        // ticks=0: forced initial publish with em-dash fallbacks for missing FPS/bitrate/RTT
        const auto d0 = stepCadence(0, true, 0ULL, false, 0, nullptr);
        QVERIFY(d0.shouldSampleShared);
        QVERIFY(d0.shouldPublishCompact);
        QVERIFY(d0.forcePublish);
        QCOMPARE(lastPublishedDisplay.durationText, QStringLiteral("00:00:00"));
        QCOMPARE(lastPublishedDisplay.fpsText, QStringLiteral("—"));
        QCOMPARE(lastPublishedDisplay.rxBitrateText, QStringLiteral("—"));
        QCOMPARE(lastPublishedDisplay.rttText, QStringLiteral("—"));
        QTRY_VERIFY(!overlay.needsEventProcessing());
        const QImage baselinePixels = overlay.pixels;
        const int paintsAfterFirst = overlay.paints;

        // ticks=499, 500, 999: 500ms updates shared/controlBar only; compact does NOT repaint
        const auto d499 = stepCadence(499, true, 1'240'000ULL, true, 12, nullptr);
        QVERIFY(!d499.shouldSampleShared);
        QVERIFY(!d499.shouldPublishCompact);

        StreamNetworkMetrics::DecoderMetricsSample dec60;
        dec60.hasFps = true;
        dec60.renderedFps = 60.0;
        dec60.hasDecodeTime = true;
        dec60.decodeTimeMs = 1.5;
        dec60.hasFrameLoss = true;
        dec60.frameLossPercent = 0.0;
        dec60.width = 1920;
        dec60.height = 1080;

        const auto d500 = stepCadence(500, true, 1'250'000ULL, true, 12, &dec60);
        QVERIFY(d500.shouldSampleShared);
        QVERIFY(!d500.shouldPublishCompact);
        QCOMPARE(sharedSamples, 2);
        QCOMPARE(compactPublishes, 1);
        QVERIFY(!overlay.needsEventProcessing());
        QCOMPARE(overlay.paints, paintsAfterFirst);

        const auto d999 = stepCadence(999, true, 2'490'000ULL, true, 12, &dec60);
        QVERIFY(!d999.shouldSampleShared);
        QVERIFY(!d999.shouldPublishCompact);
        QCOMPARE(overlay.paints, paintsAfterFirst);

        // ticks=1000: compact publishes real delta values (00:00:01, 60 fps, 20.0 Mbps, 12 ms)
        const auto d1000 = stepCadence(1000, true, 2'500'000ULL, true, 12, &dec60);
        QVERIFY(d1000.shouldSampleShared);
        QVERIFY(d1000.shouldPublishCompact);
        QVERIFY(!d1000.forcePublish);
        QCOMPARE(sharedSamples, 3);
        QCOMPARE(compactPublishes, 2);
        QCOMPARE(lastPublishedDisplay.durationText, QStringLiteral("00:00:01"));
        QCOMPARE(lastPublishedDisplay.fpsText, QStringLiteral("60 fps"));
        QCOMPARE(lastPublishedDisplay.rxBitrateText, QStringLiteral("20.0 Mbps"));
        QCOMPARE(lastPublishedDisplay.rttText, QStringLiteral("12 ms"));

        QVERIFY(overlay.needsEventProcessing());
        QTRY_VERIFY(overlay.paints == paintsAfterFirst + 1 && !overlay.needsEventProcessing());

        // Verify all 4 metric row bands changed pixel output vs baseline
        for (int row = 0; row < 4; ++row) {
            const QRect band = rowBand(row);
            QVERIFY(!band.isEmpty());
            QVERIFY(overlay.pixels.copy(band) != baselinePixels.copy(band));
        }

        // Verify bright foreground text pixels exist in the painted overlay
        int brightTextPixels = 0;
        for (int y = 0; y < overlay.pixels.height(); ++y) {
            for (int x = 0; x < overlay.pixels.width(); ++x) {
                const QColor c = overlay.pixels.pixelColor(x, y);
                if (c.alpha() > 200 && c.red() > 200 && c.green() > 200 && c.blue() > 200) {
                    ++brightTextPixels;
                }
            }
        }
        QVERIFY(brightTextPixels > 20);

        const int paintsAt1000 = overlay.paints;

        // Identical FormattedDisplay must NOT trigger a redundant paint
        overlay.setMetricsDisplay(lastPublishedDisplay);
        QVERIFY(!overlay.needsEventProcessing());
        QTest::qWait(30);
        QCOMPARE(overlay.paints, paintsAt1000);

        // ticks=1500: shared only
        const auto d1500 = stepCadence(1500, true, 3'750'000ULL, true, 12, &dec60);
        QVERIFY(d1500.shouldSampleShared);
        QVERIFY(!d1500.shouldPublishCompact);
        QCOMPARE(sharedSamples, 4);
        QCOMPARE(compactPublishes, 2);
        QCOMPARE(overlay.paints, paintsAt1000);

        // ticks=2000: 2nd scheduled compact publish updates duration to 00:00:02
        const auto d2000 = stepCadence(2000, true, 5'000'000ULL, true, 12, &dec60);
        QVERIFY(d2000.shouldSampleShared);
        QVERIFY(d2000.shouldPublishCompact);
        QCOMPARE(compactPublishes, 3);
        QCOMPARE(lastPublishedDisplay.durationText, QStringLiteral("00:00:02"));
        QTRY_VERIFY(overlay.paints == paintsAt1000 + 1 && !overlay.needsEventProcessing());

        const QImage pixelsAt2000 = overlay.pixels;
        const int paintsAt2000 = overlay.paints;

        // Hide -> re-show before next 1000ms tick immediately publishes fresh snapshot
        overlay.hideOverlay();
        const auto d2200Hidden = stepCadence(2200, false, 5'500'000ULL, true, 28, &dec60);
        QVERIFY(!d2200Hidden.shouldSampleShared);
        QVERIFY(!d2200Hidden.shouldPublishCompact);

        cadence.requestImmediatePublish();
        overlay.showOverlay(videoRect);
        const auto d2400Reshow = stepCadence(2400, true, 6'000'000ULL, true, 28, &dec60);
        QVERIFY(d2400Reshow.shouldSampleShared);
        QVERIFY(d2400Reshow.shouldPublishCompact);
        QVERIFY(d2400Reshow.forcePublish);
        QCOMPARE(lastPublishedDisplay.rttText, QStringLiteral("28 ms"));
        QTRY_VERIFY(overlay.paints > paintsAt2000 && !overlay.needsEventProcessing());
        QVERIFY(overlay.pixels.copy(rowBand(3)) != pixelsAt2000.copy(rowBand(3)));
    }
};

QTEST_MAIN(OverlayPaintTest)
#include "main.moc"
