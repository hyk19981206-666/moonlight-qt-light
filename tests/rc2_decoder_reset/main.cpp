#include "streaming/video/streamcontrolbarwindow.h"
#include "streaming/video/streamdecoderreset.h"
#include "streaming/video/streamviewportgeometry.h"

#include <QGuiApplication>
#include <QMouseEvent>
#include <QStyleHints>
#include <QtTest>

namespace {

struct DecoderTrace {
    int destroyed = 0;
    int callsAfterDestruction = 0;
    int resizeCalls = 0;
    std::function<void()> onDestroy;
    std::function<bool()> onInitialize;
};

class TestDecoder final : public IVideoDecoder
{
public:
    explicit TestDecoder(DecoderTrace& trace) : m_Trace(trace) {}

    ~TestDecoder() override
    {
        ++m_Trace.destroyed;
        if (m_Trace.onDestroy) {
            m_Trace.onDestroy();
        }
    }

    bool initialize(PDECODER_PARAMETERS) override { return m_Trace.onInitialize(); }
    bool isHardwareAccelerated() override { return true; }
    bool isAlwaysFullScreen() override { return false; }
    bool isVideoStretched() override
    {
        if (m_Trace.destroyed != 0) {
            ++m_Trace.callsAfterDestruction;
        }
        return false;
    }
    bool isHdrSupported() override { return false; }
    int getDecoderCapabilities() override { return 0; }
    int getDecoderColorspace() override { return 0; }
    int getDecoderColorRange() override { return 0; }
    QSize getDecoderMaxResolution() override { return {}; }
    int submitDecodeUnit(PDECODE_UNIT) override { return 0; }
    void renderFrameOnMainThread() override {}
    void setHdrMode(bool) override {}
    bool notifyWindowChanged(PWINDOW_STATE_CHANGE_INFO) override
    {
        ++m_Trace.resizeCalls;
        return false;
    }

private:
    DecoderTrace& m_Trace;
};

}

class DecoderResetTest : public QObject
{
    Q_OBJECT

private slots:
    void repeatedResizeAndFailedInitialization()
    {
        using namespace StreamViewportGeometry;
        IVideoDecoder* active = nullptr;
        ViewportInput input;
        input.clientHeight = 2160;
        input.clientWidth = 3840;
        input.streamWidth = 1920;
        input.streamHeight = 1080;
        input.dpiScale = 2;
        input.topControlBarEnabled = true;

        auto queryLayout = [&] {
            input.ignoreAspectRatio = StreamDecoderReset::isVideoStretched(active, true);
            return compute(input);
        };
        DecoderTrace traces[5];
        for (auto& trace : traces) {
            trace.onDestroy = [&] {
                QVERIFY(active == nullptr);
                const auto layout = queryLayout();
                QCOMPARE(layout.topControlBarHeight, 80);
                QCOMPARE(layout.videoRect, layout.availableVideoRect);
            };
        }

        active = new TestDecoder(traces[0]);
        for (int index = 1; index < 5; ++index) {
            input.clientWidth -= 300;
            WINDOW_STATE_CHANGE_INFO change = {};
            change.stateChangeFlags = WINDOW_STATE_CHANGE_SIZE;
            change.width = input.clientWidth;
            change.height = input.clientHeight;
            if (active != nullptr) {
                QVERIFY(!active->notifyWindowChanged(&change));
            }

            const bool shouldInitialize = index != 3;
            bool observedFallbackDuringInitialize = false;
            traces[index].onInitialize = [&] {
                const auto layout = queryLayout();
                observedFallbackDuringInitialize = active == nullptr &&
                    layout.videoRect == layout.availableVideoRect;
                return shouldInitialize;
            };
            const bool result = StreamDecoderReset::rebuild(active, [&](IVideoDecoder*& output) {
                auto candidate = std::make_unique<TestDecoder>(traces[index]);
                if (!candidate->initialize(nullptr)) {
                    return false;
                }
                output = candidate.release();
                return true;
            });
            QCOMPARE(result, shouldInitialize);
            QVERIFY(observedFallbackDuringInitialize);
            QCOMPARE(traces[index - 1].destroyed, 1);
            if (shouldInitialize) {
                QVERIFY(active != nullptr);
                QVERIFY(queryLayout().videoRect != queryLayout().availableVideoRect);
            } else {
                QVERIFY(active == nullptr);
                const auto layout = queryLayout();
                QCOMPARE(layout.videoRect, layout.availableVideoRect);
                QCOMPARE(traces[index].destroyed, 1);
            }
        }
        delete std::exchange(active, nullptr);
        for (const auto& trace : traces) {
            QCOMPARE(trace.destroyed, 1);
            QCOMPARE(trace.callsAfterDestruction, 0);
        }
        for (int index = 0; index < 3; ++index) {
            QCOMPARE(traces[index].resizeCalls, 1);
        }
    }

    void captionDoubleClickAndDrag()
    {
        StreamControlBarWindow bar;
        bar.resize(680, 40);
        int toggles = 0;
        int drags = 0;
        bar.setMaximizeToggleCallback([&] { ++toggles; });
        bar.setDragMoveCallback([&] { ++drags; });

        const QPoint caption(100, 20);
        const QPoint maximize(bar.width() - 65, 20);
        const int distance = QGuiApplication::styleHints()->startDragDistance();
        QTest::mouseClick(&bar, Qt::LeftButton, Qt::NoModifier, maximize);
        QCOMPARE(toggles, 1);
        QTest::mouseClick(&bar, Qt::LeftButton, Qt::NoModifier, caption);
        QTest::mouseDClick(&bar, Qt::LeftButton, Qt::NoModifier, caption);
        QCOMPARE(toggles, 2);
        QCOMPARE(drags, 0);

        QTest::mousePress(&bar, Qt::LeftButton, Qt::NoModifier, caption);
        QTest::mouseMove(&bar, caption + QPoint(distance - 1, 0));
        QCOMPARE(drags, 0);
        QTest::mouseMove(&bar, caption + QPoint(distance, 0));
        QTest::mouseMove(&bar, caption + QPoint(distance + 1, 0));
        QTest::mouseRelease(&bar, Qt::LeftButton, Qt::NoModifier, caption);
        QCOMPARE(drags, 1);
        QCOMPARE(toggles, 2);
    }
};

QTEST_MAIN(DecoderResetTest)
#include "main.moc"
