#include "gui/hostpowercontroller.h"
#include "streaming/input/streamoverlayinputcontroller.h"
#include "streaming/video/compactnetworkcadence.h"
#include "streaming/video/streamcontrolbarwindow.h"
#include "streaming/video/streamnetworkoverlaywindow.h"
#include "../rc3_power_command/teststubs.h"

#include <QFile>
#include <QImage>
#include <QPainter>
#include <QScreen>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>
#include <utility>

namespace {

// Use the public test-only certificate from the power command suite.
constexpr const char* kTestCertPem =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIDAzCCAeugAwIBAgIUPuPXUzZnz/7/3cuMomUauSnN4NwwDQYJKoZIhvcNAQEL\n"
    "BQAwGTEXMBUGA1UEAwwOY2xpcGJvYXJkLXRlc3QwHhcNMjYwOTIyMTM1MjAzWhcN\n"
    "MzYwOTE5MTM1MjAzWjAZMRcwFQYDVQQDDA5jbGlwYm9hcmQtdGVzdDCCASIwDQYJ\n"
    "KoZIhvcNAQEBBQADggEPADCCAQoCggEBALjGibdbc+4MO86b7N/3TZRziKvqO2oj\n"
    "SRArHUI7NCgirEHK0Lc4pT/r4eZPfmWoJIKLT5aMbSyasUYwm66WD8ey7H5+K/6x\n"
    "BdUF0NxqZnS0/SCo8XDAElFUqjrzZQQ/PzUX7FCa6AoDYiHe6LQlP4zD/uKFDm81\n"
    "WdbzrDdjrBj41EGnHh/i0UHh+sE8ME04f1n0TbcSGaI3ALBT3GwqfC7vleETIAiu\n"
    "kYiIcDpvUyar/p2Rsk7e/HJK9rV5i50kO2DQYgA8td9ejPYofZ8sYEkNxOqAFHSh\n"
    "xzF7lJeTwv0lEOLjHgnW3SK0JwUte6/NDbxKg2lPlqVL2vjeMSHftmUCAwEAAaND\n"
    "MEEwDwYDVR0TAQH/BAUwAwEB/zAPBgNVHREECDAGhwR/AAABMB0GA1UdDgQWBBRB\n"
    "T2ePaRQqb528M9bQ+8DCvravtTANBgkqhkiG9w0BAQsFAAOCAQEAaeTPidd6iYAO\n"
    "0S9wFrj0jrE6OH4dgPhdEjTu1aUazOKm6TgwlujPYh2rkt55rZJ4dgw/sCu5LVnm\n"
    "t/sObU8/hDaPtBp0eoVwmnrCdaj7yX6khGPtBVSscadLtAKjrROLGMDsMrN7n0uX\n"
    "3ZzbScrSaw67RSxeTfpDBek60qMIZsbHue1o+LZlhubsZx3zkagmkbv8s8h1mQHL\n"
    "MRnYR8h6yeQOrtLPM1E/7TQBZAxlrW3aH/Nx92AG1uje+v1aCf0nOT/KfK7iq5i7\n"
    "9xhOI+JuDuKiKTg3ObiPZV7X2sS1WI6KBsd4Q3OEpcMFEgkC1iNEmcZTioYeAMTj\n"
    "Tfi+bapEaA==\n"
    "-----END CERTIFICATE-----\n";

QSslCertificate testCertificate()
{
    const auto certs = QSslCertificate::fromData(QByteArray(kTestCertPem), QSsl::Pem);
    return certs.value(0);
}

NvApp makeApp(int id, const QString& name)
{
    NvApp app;
    app.id = id;
    app.name = name;
    return app;
}

struct PowerDispatch {
    std::atomic_int launches{0};
    QString verb;
    int appId = 0;
};

class PowerTransport final : public HostPowerController::Transport
{
public:
    PowerTransport(QString hostUuid, std::shared_ptr<PowerDispatch> dispatch)
        : m_HostUuid(std::move(hostUuid)), m_Dispatch(std::move(dispatch)) {}

    QString getPairedServerInfo(int) override
    {
        return QStringLiteral("<root status_code=\"200\"><uniqueid>%1</uniqueid><PairStatus>1</PairStatus>"
                              "<state>SUNSHINE_SERVER_FREE</state><currentgame>0</currentgame></root>")
            .arg(m_HostUuid);
    }

    QVector<NvApp> getAppList(bool) override
    {
        return {makeApp(1, QStringLiteral("Desktop")), makeApp(77, QStringLiteral("Restart"))};
    }

    void quitApp() override { qFatal("Unexpected quit of an idle fake host"); }

    void startApp(const QString& verb, bool, int appId, PSTREAM_CONFIGURATION, bool, bool,
                  int, bool, QString& rtspSessionUrl, int, const std::optional<bool>&,
                  const QString&, RemoteStreamConfig&, HostPhysicalDisplayMode) override
    {
        m_Dispatch->verb = verb;
        m_Dispatch->appId = appId;
        rtspSessionUrl = QStringLiteral("rtsp://127.0.0.1:48010/test-power-app");
        ++m_Dispatch->launches;
    }

private:
    QString m_HostUuid;
    std::shared_ptr<PowerDispatch> m_Dispatch;
};

template <typename Window>
class RasterProbe : public Window
{
public:
    QImage renderOverlay()
    {
        QImage image(this->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2.0);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        this->paintOverlay(painter);
        painter.end();
        return image;
    }
};

bool containsColor(const QImage& image, QRgb color)
{
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        if (std::find(row, row + image.width(), color) != row + image.width()) {
            return true;
        }
    }
    return false;
}

struct CaptureEndpoint {
    StreamOverlayInput::CaptureSnapshot capture;
    int releases = 0;
    int restores = 0;

    StreamOverlayInput::CaptureSnapshot captureSnapshot() const { return capture; }

    void setCaptureActive(bool active)
    {
        capture.wasCaptured = active;
        capture.relativeModeActive = active;
        capture.windowMouseGrabbed = active;
        if (active) {
            ++restores;
        } else {
            ++releases;
        }
    }
};

QByteArray readSource(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

} // namespace

class Rc4Integration : public QObject
{
    Q_OBJECT

private slots:
    void networkCadenceUsesBothProductionWindows()
    {
        using namespace StreamNetworkMetrics;
        RasterProbe<StreamControlBarWindow> bar;
        RasterProbe<StreamNetworkOverlayWindow> compact;
        const QRect parentRect(QGuiApplication::primaryScreen()->availableGeometry().topLeft() +
                                   QPoint(24, 24), QSize(640, 360));
        bar.showBar(parentRect);
        compact.showOverlay(parentRect);
        QVERIFY(bar.isBarVisible());
        QVERIFY(compact.isOverlayVisible());

        Tracker tracker;
        CompactNetworkCadence cadence;
        constexpr uint64_t startUs = 1'000'000;
        constexpr uint32_t startTick = UINT32_MAX - 499;
        cadence.reset(1, true);
        tracker.resetForConnection(1, startUs, 1920, 1080);
        const QColor green(0x16, 0xE2, 0x94);
        const QColor red(0xD9, 0x43, 0x4E);

        auto step = [&](uint32_t elapsed, uint32_t rtt) {
            const auto decision = cadence.evaluateTicks32(startTick + elapsed, compact.isOverlayVisible());
            if (decision.shouldSampleShared) {
                const auto raw = tracker.sample(startUs + elapsed * 1000ULL, elapsed * 2500ULL,
                                                true, rtt, 1);
                bar.setConnectionElapsedMs(raw.elapsedMs);
                bar.setNetworkSignalColor(raw.rttMs >= 100 ? red : green);
                if (decision.shouldPublishCompact) {
                    compact.setMetricsDisplay(formatSnapshot(raw));
                }
            }
            return decision;
        };

        QVERIFY(step(0, 20).forcePublish);
        const auto initial = compact.renderOverlay();
        QVERIFY(!initial.isNull());
        QVERIFY(containsColor(bar.renderOverlay(), green.rgb()));
        QCOMPARE(cadence.nextWaitMsTicks32(startTick, true), 500U);
        QVERIFY(!step(499, 105).shouldSampleShared);
        auto decision = step(500, 105);
        QVERIFY(decision.shouldSampleShared);
        QVERIFY(!decision.shouldPublishCompact);
        QVERIFY(containsColor(bar.renderOverlay(), red.rgb()));
        QCOMPARE(compact.renderOverlay(), initial);
        QCOMPARE(cadence.nextWaitMsTicks32(startTick + 999U, true), 1U);
        QVERIFY(!step(999, 20).shouldPublishCompact);
        QVERIFY(step(1000, 20).shouldPublishCompact);
        const auto atOneSecond = compact.renderOverlay();
        QVERIFY(atOneSecond != initial);
        QVERIFY(step(1500, 105).shouldSampleShared);
        QCOMPARE(compact.renderOverlay(), atOneSecond);
        QVERIFY(step(2000, 20).shouldPublishCompact);
        const auto beforeHide = compact.renderOverlay();

        compact.hideOverlay();
        QVERIFY(!step(2100, 105).shouldPublishCompact);
        cadence.requestImmediatePublish();
        compact.showOverlay(parentRect);
        QVERIFY(step(2200, 105).forcePublish);
        QVERIFY(compact.renderOverlay() != beforeHide);
        const auto beforeReconnect = compact.renderOverlay();
        cadence.reset(2, true);
        tracker.resetForConnection(2, startUs + 2'300'000, 1920, 1080);
        decision = step(2300, 20);
        QCOMPARE(decision.generation, uint64_t(2));
        QVERIFY(decision.forcePublish);
        QVERIFY(compact.renderOverlay() != beforeReconnect);
    }

    void powerDisconnectFencesQueuedAndInterruptedConnections_data()
    {
        QTest::addColumn<bool>("streaming");
        QTest::newRow("starting") << false;
        QTest::newRow("streaming") << true;
    }

    void powerDisconnectFencesQueuedAndInterruptedConnections()
    {
        QFETCH(bool, streaming);
        const QString target = QStringLiteral("rc4-power-") + QString::fromLatin1(QTest::currentDataTag());
        const QString other = target + QStringLiteral("-other");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QSettings settings(dir.filePath(QStringLiteral("rc4.ini")), QSettings::IniFormat);
        auto dispatch = std::make_shared<PowerDispatch>();
        HostPowerController::HostSnapshot snapshot;
        snapshot.uuid = target;
        snapshot.name = QStringLiteral("RC4 host");
        snapshot.online = snapshot.paired = true;
        snapshot.activeAddress = NvAddress(QStringLiteral("127.0.0.1"), 47989);
        snapshot.activeHttpsPort = 47984;
        snapshot.serverCert = testCertificate();
        QVERIFY(!snapshot.serverCert.isNull());

        PowerTestStubs::DesktopBackend backend;
        DesktopLaunchController desktop(&backend, &settings);
        HostPowerController power(&settings,
            [dispatch](const auto& host, const auto&) { return std::make_unique<PowerTransport>(host.uuid, dispatch); },
            [snapshot](const QString& uuid) -> std::optional<HostPowerController::HostSnapshot> {
                return uuid == snapshot.uuid ? std::optional{snapshot} : std::nullopt;
            });
        backend.setOnline(target, true);
        backend.setOnline(other, true);
        desktop.setPowerSessionDisconnectHandler(
            [&backend](QObject* session, const auto& request, auto completion) {
                backend.requestPowerDisconnect(session, request, std::move(completion));
            });
        power.setPreparePowerDisconnectCallback(
            [&desktop](const auto& request, auto completion) {
                desktop.preparePowerDisconnect(request, std::move(completion));
            });

        desktop.launchDesktopForHost(target);
        QVERIFY(backend.session);
        backend.initializeSession();
        if (streaming) {
            backend.startSession();
        }
        QCOMPARE(desktop.state(), streaming ? DesktopLaunchController::Streaming : DesktopLaunchController::Starting);
        const auto before = backend.counts.value(target);
        const auto generation = desktop.automaticReconnectGeneration(target);
        QVERIFY(!generation.isEmpty());
        const auto otherGeneration = desktop.automaticReconnectGeneration(other);
        bool queuedCallbackRan = false;
        const auto queueOnPowerIntent = connect(&desktop, &DesktopLaunchController::powerIntentPublished, &desktop,
                [&](const QString& uuid) {
                    QCOMPARE(uuid, target);
                    QMetaObject::invokeMethod(&desktop, [&] {
                        desktop.launchAutomaticReconnect(target, generation, {}, {});
                        queuedCallbackRan = true;
                    }, Qt::QueuedConnection);
                });

        QSignalSpy intentPublished(&desktop, &DesktopLaunchController::powerIntentPublished);
        QSignalSpy finished(&power, &HostPowerController::executionFinished);
        power.restartHost(target);
        QTRY_COMPARE(backend.disconnectRequests.size(), 1);
        QTRY_VERIFY(queuedCallbackRan);
        QCOMPARE(intentPublished.size(), 1);
        QCOMPARE(backend.disconnectRequests.first().reason, PowerDisconnectIntent::DisconnectReason::PowerAction);
        QCOMPARE(backend.disconnectRequests.first().hostUuid, target);
        QCOMPARE(dispatch->launches.load(), 0);
        QVERIFY(!desktop.canReconnectAutomatically(target, generation));
        QVERIFY(desktop.canReconnectAutomatically(other, otherGeneration));

        backend.startSession();
        backend.finishDisconnect();
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::Succeeded);
        QCOMPARE(dispatch->launches.load(), 1);
        QCOMPARE(dispatch->verb, QStringLiteral("launch"));
        QCOMPARE(dispatch->appId, 77);
        QCOMPARE(desktop.state(), DesktopLaunchController::Idle);

        backend.setOnline(target, false);
        backend.setOnline(target, true);
        backend.retryInterruptedSession(59'999, target, generation.toULongLong());
        backend.retryInterruptedSession(60'001, target, generation.toULongLong());
        desktop.launchAutomaticReconnect(target, generation, {}, {});
        const auto afterRestart = backend.counts.value(target);
        QCOMPARE(afterRestart.sessions, before.sessions);
        QCOMPARE(afterRestart.launches, before.launches);
        QCOMPARE(afterRestart.resumes, before.resumes);
        QCOMPARE(afterRestart.rtsp, before.rtsp);
        QCOMPARE(afterRestart.liStartConnection, before.liStartConnection);

        desktop.launchAutomaticReconnect(other, otherGeneration, {}, {});
        QVERIFY(backend.session);
        backend.initializeSession();
        backend.startSession();
        QCOMPARE(desktop.activeSessionHostUuid(), other);
        QCOMPARE(backend.counts.value(other).liStartConnection, 1);

        // Another power request for the original host leaves the other host connected.
        disconnect(queueOnPowerIntent);
        power.restartHost(target);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(dispatch->launches.load(), 2);
        QCOMPARE(backend.disconnectRequests.size(), 1);
        QCOMPARE(desktop.activeSessionHostUuid(), other);
        backend.finishDisconnect();

        desktop.launchDesktopForHost(target);
        QVERIFY(backend.session);
        QVERIFY(!desktop.canReconnectAutomatically(target, generation));
        backend.initializeSession();
        backend.startSession();
        QCOMPARE(backend.counts.value(target).sessions, before.sessions + 1);
        QCOMPARE(backend.counts.value(target).liStartConnection, before.liStartConnection + 1);
    }

    void restoresCaptureAfterExternalFocusAndWindowVisibility_data()
    {
        QTest::addColumn<bool>("gainBeforeRestore");
        QTest::newRow("focus-first") << true;
        QTest::newRow("visibility-first") << false;
    }

    void restoresCaptureAfterExternalFocusAndWindowVisibility()
    {
        using namespace StreamOverlayInput;
        QFETCH(bool, gainBeforeRestore);
        StreamOverlayInputController controller;
        StreamViewportGeometry::ViewportLayout layout;
        layout.videoRect = QRect(0, 40, 640, 320);
        controller.beginNewSessionGeneration(layout, true, true);
        CaptureEndpoint endpoint;
        endpoint.capture = {true, MouseInputMode::Relative, true, false, false,
                            SysKeysCaptureMode::Always, true, false};
        controller.setCaptureState(endpoint.captureSnapshot());

        const uint32_t key = 26;
        const uint32_t left = kLeftMouseButtonMask;
        auto button = [&](bool pressed, uint32_t now, bool allowCaptureClick = true) {
            return controller.handleMouseButton(left, pressed, 320, 200, false, false, false,
                                                now, allowCaptureClick);
        };
        QVERIFY(controller.handleKeyEvent(key, true, false, false, false, 12).forwardToRemote);
        QVERIFY(button(true, 13).forwardToRemote);

        const auto loss = controller.onFocusChanged(FocusTarget::ExternalApp, 20);
        QVERIFY(loss.shouldNotifyFocusLost);
        QVERIFY(loss.shouldRaiseAllRemoteKeys);
        QCOMPARE(loss.remoteButtonsToReleaseMask, left);
        QVERIFY(loss.shouldReleaseCapture);
        endpoint.setCaptureActive(false);
        controller.setCaptureState(endpoint.captureSnapshot());
        QVERIFY(!controller.onWindowVisibilityChanged(true, true, 21).shouldReleaseCapture);
        QVERIFY(!controller.handleKeyEvent(key, true, false, false, false, 25).forwardToRemote);
        QVERIFY(!button(true, 26, false).forwardToRemote);

        const auto first = gainBeforeRestore
            ? controller.onFocusChanged(FocusTarget::StreamWindow, 30)
            : controller.onWindowVisibilityChanged(true, false, 30);
        QVERIFY(!first.streamCaptureRequestId);
        const auto second = gainBeforeRestore
            ? controller.onWindowVisibilityChanged(true, false, 31)
            : controller.onFocusChanged(FocusTarget::StreamWindow, 31);
        QVERIFY(second.streamCaptureRequestId);
        QVERIFY(second.captureSnapshotToRestore->windowMouseGrabbed);
        QVERIFY(!controller.applyStreamCaptureRestore(second, endpoint, false));
        QCOMPARE(endpoint.restores, 0);

        const auto ready = controller.onWindowVisibilityChanged(true, false, 32);
        QVERIFY(controller.applyStreamCaptureRestore(ready, endpoint, true));
        QVERIFY(!controller.applyStreamCaptureRestore(ready, endpoint, true));
        QCOMPARE(endpoint.releases, 1);
        QCOMPARE(endpoint.restores, 1);
        QVERIFY(controller.handleKeyEvent(key, true, false, false, false, 33).forwardToRemote);
        QVERIFY(controller.handleKeyEvent(key, false, false, false, false, 34).forwardToRemote);
        QVERIFY(button(true, 35).forwardToRemote);
        QVERIFY(button(false, 36).forwardToRemote);
        QVERIFY(controller.handleMouseMotion(320, 200, 1, 1, 0, false, 37).forwardToRemote);

        const auto diagnostics = controller.diagnostics();
        QCOMPARE(diagnostics.externalFocusLosses, uint64_t(1));
        QCOMPARE(diagnostics.streamFocusLosses, uint64_t(1));
        QCOMPARE(diagnostics.streamFocusGains, uint64_t(1));
        QVERIFY(diagnostics.lastStreamGainSequence > diagnostics.lastExternalLossSequence);
        QCOMPARE(diagnostics.keyboard.received, uint64_t(4));
        QCOMPARE(diagnostics.keyboard.allowed, uint64_t(3));
        QCOMPARE(diagnostics.mouseButton.received, uint64_t(4));
        QCOMPARE(diagnostics.mouseButton.allowed, uint64_t(3));
        QCOMPARE(diagnostics.mouseMotion.allowed, uint64_t(1));
        QVERIFY(diagnostics.capture.wasCaptured);
        QVERIFY(diagnostics.capture.windowMouseGrabbed);

        endpoint.setCaptureActive(false);
        controller.setCaptureState(endpoint.captureSnapshot());
        QVERIFY(!button(true, 40, false).consumedLocally);
        QVERIFY(!button(false, 41, false).streamCaptureRequestId);
        QVERIFY(button(true, 42).consumedLocally);
        const auto click = button(false, 43);
        QVERIFY(!click.forwardToRemote);
        QVERIFY(controller.applyStreamCaptureRestore(click, endpoint, true));
    }

    void minimizeReturnDispatcher_data()
    {
        QTest::addColumn<bool>("gui");
        QTest::addColumn<bool>("activationAccepted");
        QTest::newRow("A-blue-button") << true << true;
        QTest::newRow("A-foreground-refused") << true << false;
        QTest::newRow("B-taskbar") << false << true;
    }

    void minimizeReturnDispatcher()
    {
        using namespace StreamOverlayInput;
        QFETCH(bool, gui);
        QFETCH(bool, activationAccepted);
        WindowRaiseMailbox mailbox;
        WindowReturnSettle settle;
        StreamOverlayInputController controller;
        StreamViewportGeometry::ViewportLayout layout;
        layout.clientRect = QRect(0, 0, 640, 360);
        layout.videoRect = QRect(0, 40, 640, 320);
        controller.beginNewSessionGeneration(layout, true, true);
        CaptureEndpoint endpoint;
        endpoint.capture = {true, MouseInputMode::Relative, true, false, false,
                            SysKeysCaptureMode::Always, true, false};
        controller.setCaptureState(endpoint.captureSnapshot());

        const auto staleEpoch = mailbox.open();
        QVERIFY(mailbox.enqueue(staleEpoch));
        mailbox.close();
        const auto epoch = mailbox.open();
        QVERIFY(epoch != staleEpoch);
        QVERIFY(!mailbox.enqueue(staleEpoch));
        QVERIFY(!mailbox.take(epoch));
        QVERIFY(settle.begin(epoch));
        QVERIFY(!settle.begin(epoch));
        const auto minimized = controller.beginMinimizeReturn(epoch, 10);
        QVERIFY(minimized.shouldReleaseCapture);
        endpoint.setCaptureActive(false);
        controller.setCaptureState(endpoint.captureSnapshot());

        if (gui) {
            // Simulate the GUI's queued producer, separate from the SDL
            // consumer. Double clicks only publish one activation request.
            bool first = false;
            bool duplicate = true;
            std::thread producer([&] {
                first = mailbox.enqueue(epoch);
                duplicate = mailbox.enqueue(epoch);
            });
            producer.join();
            QVERIFY(first);
            QVERIFY(!duplicate);
        }
        int activations = 0;
        WindowFocusFacts facts{true, true, true, false, FocusTarget::ExternalApp, true};
        if (mailbox.take(epoch)) {
            ++activations;
            settle.start(12);
            if (activationAccepted) {
                // Native visibility changes before foreground/focus converge.
                facts.minimized = false;
            }
        }
        if (!gui) {
            facts.minimized = false; // Taskbar restore is driven by the OS.
        }
        QVERIFY(!mailbox.take(epoch));
        QCOMPARE(activations, gui ? 1 : 0);

        if (!activationAccepted) {
            QVERIFY(settle.expired(232));
            controller.finishMinimizeReturn(epoch, false);
            settle.clear();
            QVERIFY(!settle.shouldSample(233, false));
            QVERIFY(!mailbox.take(epoch));
            QCOMPARE(activations, 1);
            QCOMPARE(endpoint.restores, 0);
            return;
        }

        settle.start(15);
        QVERIFY(settle.shouldSample(15, true));
        QVERIFY(!settle.shouldSample(16, false));
        QVERIFY(!controller.reconcileMinimizeReturn(epoch, facts, 15).shouldRestoreCapture);
        QCOMPARE(controller.state(), OverlayInputState::BackgroundOrInvalidated);
        facts.foreground = FocusTarget::StreamWindow;
        facts.keyboardFocus = true;
        // No FOCUS_GAINED event: a settle wakeup observes the real foreground.
        QVERIFY(settle.shouldSample(31, false));
        auto plan = controller.reconcileMinimizeReturn(epoch, facts, 31);
        QVERIFY(controller.applyStreamCaptureRestore(plan, endpoint, facts.streamReady()));
        QCOMPARE(endpoint.restores, 1);
        QCOMPARE(controller.state(), OverlayInputState::StreamingRemote);

        // A real subsequent app switch revokes the old window's eligibility.
        facts.foreground = FocusTarget::ExternalApp;
        facts.keyboardFocus = false;
        plan = controller.reconcileMinimizeReturn(epoch, facts, 32);
        QVERIFY(plan.shouldReleaseCapture);
        controller.finishMinimizeReturn(epoch, false);
        settle.clear();
        QVERIFY(!controller.hasMinimizeReturn(epoch));
        QVERIFY(!controller.reconcileMinimizeReturn(epoch, facts, 33).shouldRestoreCapture);
        QVERIFY(!mailbox.take(epoch));
    }

    void workspaceWiresCoverErrorsAndRetainsSettingsNavigation()
    {
        const auto workspace = readSource(QFINDTESTDATA("../../app/gui/uu/UuMainWorkspace.qml"));
        const auto pane = readSource(QFINDTESTDATA("../../app/gui/uu/UuDeviceDetailPane.qml"));
        QVERIFY(!workspace.isEmpty());
        QVERIFY(!pane.isEmpty());
        QVERIFY(!workspace.contains("stream_settings"));
        QVERIFY(!workspace.toLower().contains("devicepreferencesclicked"));
        QVERIFY(!workspace.contains("backgroundLoader.reloadFromPreferences"));
        QVERIFY(workspace.contains("coverSource: backgroundLoader.currentImageUrl"));
        QVERIFY(workspace.contains("isNetworkBackground: backgroundLoader.isNetworkSource"));
        QVERIFY(workspace.contains("coverImageGeneration: backgroundLoader.generation"));
        QVERIFY(workspace.contains("onBackgroundError: function(errorMessage, provider, stage, generation, sourceKey, interactive)"));
        QVERIFY(workspace.contains("backgroundNotice.canRetry = interactive"));
        QVERIFY(workspace.contains("onClicked: backgroundLoader.refreshNow()"));
        QVERIFY(workspace.contains("onCoverPresentationError: function(imageUrl, imageGeneration)"));
        QVERIFY(workspace.contains("Qt.callLater(backgroundLoader.reportPresentationError, imageUrl, imageGeneration)"));
        QVERIFY(workspace.contains("visible: root.activeSection === \"settings\""));
        QVERIFY(workspace.contains("id: settingsPage"));
        QVERIFY(pane.contains("status === Image.Error && root.isNetworkBackground"));
        QVERIFY(pane.contains("root.coverPresentationError(source, root.coverImageGeneration)"));
    }
};

QTEST_MAIN(Rc4Integration)
#include "main.moc"
