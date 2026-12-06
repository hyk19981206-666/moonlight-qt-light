#include "backend/computermanager.h"
#include "backend/desktopresolver.h"
#include "backend/nvhttp.h"
#include "backend/powercommandresolver.h"
#include "gui/hostpowercontroller.h"
#include "teststubs.h"

#include <QByteArray>
#include <QNetworkReply>
#include <QSettings>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <cstring>
#include <memory>

namespace {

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

QString makeServerInfoXml(const QString& uuid, bool paired = true, bool busy = false, int currentGame = 0)
{
    return QStringLiteral(
        "<root status_code=\"200\">"
        "<uniqueid>%1</uniqueid>"
        "<PairStatus>%2</PairStatus>"
        "<state>%3</state>"
        "<currentgame>%4</currentgame>"
        "</root>")
        .arg(uuid,
             paired ? QStringLiteral("1") : QStringLiteral("0"),
             busy ? QStringLiteral("SUNSHINE_SERVER_BUSY") : QStringLiteral("SUNSHINE_SERVER_FREE"))
        .arg(currentGame);
}

HostPowerController::HostSnapshot makeOnlineSnapshot(const QString& uuid, const QString& name = QStringLiteral("Office-PC"))
{
    HostPowerController::HostSnapshot s;
    s.uuid = uuid;
    s.name = name;
    s.online = true;
    s.paired = true;
    s.supported = true;
    s.isNvidiaServerSoftware = false;
    s.activeAddress = NvAddress(QStringLiteral("127.0.0.1"), 47989);
    s.activeHttpsPort = 47984;
    s.serverCert = testCertificate();
    return s;
}

struct MockTransportBehavior {
    QString serverInfoXml;
    QVector<NvApp> apps;
    bool throwOnServerInfo = false;
    QNetworkReply::NetworkError serverInfoError = QNetworkReply::NoError;
    bool throwOnAppList = false;
    QNetworkReply::NetworkError appListError = QNetworkReply::NoError;
    bool throwOnQuit = false;
    bool throwNetworkOnStart = false;
    QNetworkReply::NetworkError startNetworkError = QNetworkReply::NoError;
    bool throwGfeOnStart = false;
    int startGfeStatusCode = 500;
    QString startGfeMessage = QStringLiteral("Internal Error");

    // 观测记录
    QStringList callOrder;
    int getPairedServerInfoCount = 0;
    int getAppListCount = 0;
    bool lastRequireComplete = false;
    std::atomic_int quitAppCount{0};
    std::atomic_int startAppCount{0};
    QString lastStartVerb;
    int lastStartAppId = 0;
    STREAM_CONFIGURATION lastStreamConfig{};
    HostPhysicalDisplayMode lastPhysicalDisplayMode = HostPhysicalDisplayMode::ScreenOff;
    QVector<QByteArray> capturedAesKeys;
};

class MockPowerTransport final : public HostPowerController::Transport
{
public:
    explicit MockPowerTransport(std::shared_ptr<MockTransportBehavior> state)
        : m_State(std::move(state))
    {
    }

    QString getPairedServerInfo(int) override
    {
        ++m_State->getPairedServerInfoCount;
        m_State->callOrder.append(QStringLiteral("getPairedServerInfo"));
        if (m_State->throwOnServerInfo) {
            throw QtNetworkReplyException(m_State->serverInfoError, QStringLiteral("Mock serverinfo error"));
        }
        return m_State->serverInfoXml;
    }

    QVector<NvApp> getAppList(bool requireComplete) override
    {
        ++m_State->getAppListCount;
        m_State->lastRequireComplete = requireComplete;
        m_State->callOrder.append(QStringLiteral("getAppList"));
        if (m_State->throwOnAppList) {
            throw QtNetworkReplyException(m_State->appListError, QStringLiteral("Mock applist error"));
        }
        return m_State->apps;
    }

    void quitApp() override
    {
        ++m_State->quitAppCount;
        m_State->callOrder.append(QStringLiteral("quitApp"));
        if (m_State->throwOnQuit) {
            throw GfeHttpResponseException(599, QStringLiteral("Mock quit exception"));
        }
    }

    void startApp(const QString& verb,
                  bool,
                  int appId,
                  PSTREAM_CONFIGURATION streamConfig,
                  bool,
                  bool,
                  int,
                  bool,
                  QString& rtspSessionUrl,
                  int,
                  const std::optional<bool>&,
                  const QString&,
                  RemoteStreamConfig&,
                  HostPhysicalDisplayMode physicalDisplayMode) override
    {
        ++m_State->startAppCount;
        m_State->callOrder.append(QStringLiteral("startApp"));
        m_State->lastStartVerb = verb;
        m_State->lastStartAppId = appId;
        m_State->lastStreamConfig = *streamConfig;
        m_State->lastPhysicalDisplayMode = physicalDisplayMode;
        m_State->capturedAesKeys.append(QByteArray(streamConfig->remoteInputAesKey,
                                                   sizeof(streamConfig->remoteInputAesKey)));

        if (m_State->throwNetworkOnStart) {
            throw QtNetworkReplyException(m_State->startNetworkError, QStringLiteral("Mock startApp network error"));
        }
        if (m_State->throwGfeOnStart) {
            throw GfeHttpResponseException(m_State->startGfeStatusCode, m_State->startGfeMessage);
        }
        rtspSessionUrl = QStringLiteral("rtsp://127.0.0.1:48010");
    }

private:
    std::shared_ptr<MockTransportBehavior> m_State;
};

struct PowerHarness {
    explicit PowerHarness(const QString& uuid, int timeoutMs = 15000, bool busy = false)
        : settings(dir.filePath(QStringLiteral("power.ini")), QSettings::IniFormat),
          desktop(&backend, &settings),
          power(&settings, [this](const auto&, const auto&) {
              return std::make_unique<MockPowerTransport>(transport);
          }, [uuid](const QString& requested) -> std::optional<HostPowerController::HostSnapshot> {
              return requested == uuid ? std::optional{makeOnlineSnapshot(uuid)} : std::nullopt;
          })
    {
        transport->serverInfoXml = makeServerInfoXml(uuid, true, busy, busy ? 1 : 0);
        transport->apps = {makeApp(1, QStringLiteral("Desktop")), makeApp(77, QStringLiteral("Restart"))};
        backend.setOnline(uuid, true);
        desktop.setPowerSessionDisconnectHandler([this](QObject* session, const auto& request, auto completion) {
            backend.requestPowerDisconnect(session, request, std::move(completion));
        });
        power.setPreparePowerDisconnectCallback([this](const auto& request, auto completion) {
            desktop.preparePowerDisconnect(request, std::move(completion));
        }, timeoutMs);
    }

    QTemporaryDir dir;
    QSettings settings;
    std::shared_ptr<MockTransportBehavior> transport = std::make_shared<MockTransportBehavior>();
    PowerTestStubs::DesktopBackend backend;
    DesktopLaunchController desktop;
    HostPowerController power;
};

void compareTraffic(const PowerTestStubs::DesktopBackend::Counts& actual,
                    const PowerTestStubs::DesktopBackend::Counts& baseline,
                    int sessions = 0, int launches = 0, int resumes = 0)
{
    QCOMPARE(actual.sessions - baseline.sessions, sessions);
    QCOMPARE(actual.launches - baseline.launches, launches);
    QCOMPARE(actual.resumes - baseline.resumes, resumes);
    QCOMPARE(actual.rtsp - baseline.rtsp, launches + resumes);
    QCOMPARE(actual.liStartConnection - baseline.liStartConnection, launches + resumes);
}

enum SessionPhase { Idle, Refreshing, Prepared, Initializing, Streaming, Disconnecting, External };

} // namespace

class Rc3PowerCommandTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        qRegisterMetaType<HostPowerController::Action>("HostPowerController::Action");
        qRegisterMetaType<HostPowerController::ExecutionOutcome>("HostPowerController::ExecutionOutcome");
        qRegisterMetaType<HostPowerController::SetupReason>("HostPowerController::SetupReason");
        QVERIFY(!testCertificate().isNull());
    }

    void init()
    {
        PowerTestStubs::reset();
    }

    // 1. 中英文别名规范化匹配（重启 & 关机）
    void resolverMatchesAllChineseAndEnglishAliasesWithNfkcTrimCaseFold()
    {
        using Action = PowerCommandResolver::PowerAction;
        using Status = PowerCommandResolver::Status;

        const QStringList restartInputs = {
            QStringLiteral("重启"),
            QStringLiteral("  重启电脑  "),
            QStringLiteral("重新启动"),
            QStringLiteral("Restart"),
            QStringLiteral("REBOOT"),
            QStringLiteral("  restart pc "),
            QStringLiteral("Ｒｅｂｏｏｔ PC"), // 全角 NFKC
            QStringLiteral("System Restart")
        };

        for (const QString& title : restartInputs) {
            const QVector<NvApp> apps = {makeApp(1, QStringLiteral("Desktop")), makeApp(77, title)};
            const auto res = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Restart, {}, apps);
            QCOMPARE(res.status, Status::Found);
            QCOMPARE(res.app.id, 77);

            // 重启别名不应误匹配关机
            const auto cross = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Shutdown, {}, apps);
            QCOMPARE(cross.status, Status::NotConfigured);
        }

        const QStringList shutdownInputs = {
            QStringLiteral("关机"),
            QStringLiteral("关闭电脑"),
            QStringLiteral("  电脑关机 "),
            QStringLiteral("Shutdown"),
            QStringLiteral("Power Off"),
            QStringLiteral("POWEROFF"),
            QStringLiteral("Ｓｈｕｔｄｏｗｎ PC"), // 全角 NFKC
            QStringLiteral("Turn Off"),
            QStringLiteral("  turn off pc  ")
        };

        for (const QString& title : shutdownInputs) {
            const QVector<NvApp> apps = {makeApp(1, QStringLiteral("远程桌面")), makeApp(88, title)};
            const auto res = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Shutdown, {}, apps);
            QCOMPARE(res.status, Status::Found);
            QCOMPARE(res.app.id, 88);

            // 关机别名不应误匹配重启
            const auto cross = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Restart, {}, apps);
            QCOMPARE(cross.status, Status::NotConfigured);
        }
    }

    // 2. 按 UUID 独立绑定、键名隔离与跨主机不串用
    void resolverPersistsBindingsPerUuidAndAction()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("power.ini")), QSettings::IniFormat);

        const QString uuidA = QStringLiteral("uuid/host:A 1");
        const QString uuidB = QStringLiteral("uuid-host-B");

        QVERIFY(PowerCommandResolver::saveBinding(settings, uuidA, PowerCommandResolver::PowerAction::Restart,
                                                  201, QStringLiteral("定制重启")));
        QVERIFY(PowerCommandResolver::saveBinding(settings, uuidA, PowerCommandResolver::PowerAction::Shutdown,
                                                  202, QStringLiteral("定制关机")));
        QVERIFY(PowerCommandResolver::saveBinding(settings, uuidB, PowerCommandResolver::PowerAction::Restart,
                                                  301, QStringLiteral("B主机重启")));

        // 校验精确键名（含 percent-encoding）
        const QString expectedRestartIdKey = QStringLiteral("PowerCommand/uuid%2Fhost%3AA%201/restartAppId");
        const QString expectedRestartNameKey = QStringLiteral("PowerCommand/uuid%2Fhost%3AA%201/restartAppName");
        const QString expectedShutdownIdKey = QStringLiteral("PowerCommand/uuid%2Fhost%3AA%201/shutdownAppId");
        const QString expectedShutdownNameKey = QStringLiteral("PowerCommand/uuid%2Fhost%3AA%201/shutdownAppName");
        QCOMPARE(PowerCommandResolver::settingsKey(uuidA, PowerCommandResolver::PowerAction::Restart, true), expectedRestartIdKey);
        QCOMPARE(PowerCommandResolver::settingsKey(uuidA, PowerCommandResolver::PowerAction::Restart, false), expectedRestartNameKey);
        QCOMPARE(PowerCommandResolver::settingsKey(uuidA, PowerCommandResolver::PowerAction::Shutdown, true), expectedShutdownIdKey);
        QCOMPARE(PowerCommandResolver::settingsKey(uuidA, PowerCommandResolver::PowerAction::Shutdown, false), expectedShutdownNameKey);

        QCOMPARE(settings.value(expectedRestartIdKey).toInt(), 201);
        QCOMPARE(settings.value(expectedRestartNameKey).toString(), QStringLiteral("定制重启"));

        const auto loadedA = PowerCommandResolver::loadBinding(settings, uuidA, PowerCommandResolver::PowerAction::Restart);
        const auto loadedB = PowerCommandResolver::loadBinding(settings, uuidB, PowerCommandResolver::PowerAction::Restart);
        QCOMPARE(loadedA.appId, 201);
        QCOMPARE(loadedA.appName, QStringLiteral("定制重启"));
        QCOMPARE(loadedB.appId, 301);
        QCOMPARE(loadedB.appName, QStringLiteral("B主机重启"));

        // 绑定优先于别名表
        const QVector<NvApp> apps = {
            makeApp(10, QStringLiteral("重启")),
            makeApp(201, QStringLiteral("定制重启")),
            makeApp(202, QStringLiteral("定制关机"))
        };
        const auto resA = PowerCommandResolver::resolve(uuidA, PowerCommandResolver::PowerAction::Restart, loadedA, apps);
        QCOMPARE(resA.status, PowerCommandResolver::Status::Found);
        QCOMPARE(resA.app.id, 201);

        // 主机 A 的绑定传入主机 B 解析时必须忽略（不串用），走主机 B 自身别名匹配
        const auto resCross = PowerCommandResolver::resolve(uuidB, PowerCommandResolver::PowerAction::Restart, loadedA, apps);
        QCOMPARE(resCross.status, PowerCommandResolver::Status::Found);
        QCOMPARE(resCross.app.id, 10);
    }

    // 3. 防改名误触（InvalidBinding）与歧义保护（Ambiguous）
    void resolverGuardsAgainstRenameAndAmbiguity()
    {
        using Action = PowerCommandResolver::PowerAction;
        using Status = PowerCommandResolver::Status;

        // 3.1 appId 存在但标题已变更 -> 必须返回 InvalidBinding（即使列表里另有一个“重启”别名）
        const PowerCommandResolver::Binding binding{QStringLiteral("host-1"), 50, QStringLiteral("我的重启脚本")};
        const QVector<NvApp> renamedApps = {
            makeApp(50, QStringLiteral("Visual Studio Code")),
            makeApp(51, QStringLiteral("重启"))
        };
        const auto renamedRes = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Restart, binding, renamedApps);
        QCOMPARE(renamedRes.status, Status::InvalidBinding);

        // 3.2 appId 已消失 -> InvalidBinding
        const QVector<NvApp> missingApps = {makeApp(51, QStringLiteral("重启"))};
        const auto missingRes = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Restart, binding, missingApps);
        QCOMPARE(missingRes.status, Status::InvalidBinding);

        // 3.3 绑定缺失标题（null）-> InvalidBinding（禁止仅靠无标题 ID 触发电源操作）
        const PowerCommandResolver::Binding nullTitleBinding{QStringLiteral("host-1"), 50, QString()};
        const QVector<NvApp> appsWith50 = {makeApp(50, QStringLiteral("重启"))};
        const auto nullTitleRes = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Restart, nullTitleBinding, appsWith50);
        QCOMPARE(nullTitleRes.status, Status::InvalidBinding);

        // 3.4 多个别名同时命中 -> Ambiguous
        const QVector<NvApp> ambiguousApps = {
            makeApp(10, QStringLiteral("重启")),
            makeApp(11, QStringLiteral("Restart PC")),
            makeApp(12, QStringLiteral("Desktop"))
        };
        const auto ambRes = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Restart, {}, ambiguousApps);
        QCOMPARE(ambRes.status, Status::Ambiguous);
        QCOMPARE(ambRes.candidates.size(), 2);

        // 3.5 拉取失败（std::nullopt）-> FetchFailed
        const auto fetchRes = PowerCommandResolver::resolve(QStringLiteral("host-1"), Action::Shutdown, {}, std::nullopt);
        QCOMPARE(fetchRes.status, Status::FetchFailed);
    }

    // 4. 与 DesktopLaunch/<uuid>/* 配置键完全隔离
    void powerSettingsAreCompletelyIsolatedFromDesktopLaunchKeys()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("shared.ini")), QSettings::IniFormat);

        const QString uuid = QStringLiteral("host-iso-01");
        const QString desktopIdKey = QStringLiteral("DesktopLaunch/%1/customDesktopAppId").arg(uuid);
        const QString desktopNameKey = QStringLiteral("DesktopLaunch/%1/customDesktopAppName").arg(uuid);

        settings.setValue(desktopIdKey, 42);
        settings.setValue(desktopNameKey, QStringLiteral("远程桌面"));
        settings.sync();

        auto behavior = std::make_shared<MockTransportBehavior>();
        behavior->serverInfoXml = makeServerInfoXml(uuid);
        behavior->apps = {
            makeApp(42, QStringLiteral("远程桌面")),
            makeApp(99, QStringLiteral("Custom Power Off"))
        };

        HostPowerController controller(
            &settings,
            [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                return std::make_unique<MockPowerTransport>(behavior);
            },
            [uuid](const QString& requested) -> std::optional<HostPowerController::HostSnapshot> {
                if (requested == uuid) {
                    return makeOnlineSnapshot(uuid);
                }
                return std::nullopt;
            });

        // 写入/读取/清空电源绑定，均不得碰 DesktopLaunch/* 键
        QVERIFY(controller.savePowerAppBinding(uuid, HostPowerController::Shutdown, 99, QStringLiteral("Custom Power Off")));
        QCOMPARE(settings.value(desktopIdKey).toInt(), 42);
        QCOMPARE(settings.value(desktopNameKey).toString(), QStringLiteral("远程桌面"));

        // 所有 PowerCommand 键都在 PowerCommand 组，DesktopLaunch 组仅有原来那 2 个键
        settings.beginGroup(QStringLiteral("DesktopLaunch"));
        const QStringList desktopKeys = settings.allKeys();
        settings.endGroup();
        QCOMPARE(desktopKeys.size(), 2);

        // DesktopResolver 仍只命中 DesktopLaunch 绑定，不受 PowerCommand 影响
        const auto desktopRes = DesktopResolver::resolve(
            uuid, {uuid, 42, QStringLiteral("远程桌面")}, behavior->apps);
        QCOMPARE(desktopRes.status, DesktopResolver::Status::Found);
        QCOMPARE(desktopRes.app.id, 42);

        // 清空电源绑定后，DesktopLaunch 键依然毫发无损，且主机只有“远程桌面”不会误触发关机
        QVERIFY(controller.clearPowerAppBinding(uuid, HostPowerController::Shutdown));
        QCOMPARE(settings.value(desktopIdKey).toInt(), 42);
        QCOMPARE(settings.value(desktopNameKey).toString(), QStringLiteral("远程桌面"));

        QSignalSpy guideSpy(&controller, &HostPowerController::setupGuideRequired);
        controller.shutdownHost(uuid);
        QTRY_COMPARE(guideSpy.count(), 1);
        QCOMPARE(behavior->startAppCount.load(), 0);
    }

    // 5. HTTP 200 正常发送电源命令 + 校验最小合法 STREAM_CONFIGURATION 与随机 AES Key
    void controllerDispatchesPowerCommandSuccessfullyWithMinimalStreamConfig()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("ctrl_ok.ini")), QSettings::IniFormat);

        const QString uuid = QStringLiteral("host-ok-1");
        auto behavior = std::make_shared<MockTransportBehavior>();
        behavior->serverInfoXml = makeServerInfoXml(uuid, true, false);
        behavior->apps = {
            makeApp(1, QStringLiteral("Desktop")),
            makeApp(105, QStringLiteral("重启电脑"))
        };

        HostPowerController controller(
            &settings,
            [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                return std::make_unique<MockPowerTransport>(behavior);
            },
            [uuid](const QString& requested) -> std::optional<HostPowerController::HostSnapshot> {
                if (requested == uuid) {
                    return makeOnlineSnapshot(uuid, QStringLiteral("Studio-PC"));
                }
                return std::nullopt;
            });

        QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
        QSignalSpy guideSpy(&controller, &HostPowerController::setupGuideRequired);

        controller.restartHost(uuid);
        QTRY_COMPARE(finishedSpy.count(), 1);

        QCOMPARE(guideSpy.count(), 0);
        QCOMPARE(controller.isBusy(), false);
        const QList<QVariant> args = finishedSpy.takeFirst();
        QCOMPARE(args.at(0).toString(), uuid);
        QCOMPARE(args.at(1).toString(), QStringLiteral("Studio-PC"));
        QCOMPARE(args.at(2).value<HostPowerController::Action>(), HostPowerController::Restart);
        QCOMPARE(args.at(3).value<HostPowerController::ExecutionOutcome>(), HostPowerController::Succeeded);

        // 核验调用顺序与参数契约
        const QStringList expectedOrder = {
            QStringLiteral("getPairedServerInfo"),
            QStringLiteral("getAppList"),
            QStringLiteral("startApp")
        };
        QCOMPARE(behavior->callOrder, expectedOrder);
        QCOMPARE(behavior->lastRequireComplete, true);
        QCOMPARE(behavior->quitAppCount.load(), 0);
        QCOMPARE(behavior->lastStartVerb, QStringLiteral("launch"));
        QCOMPARE(behavior->lastStartAppId, 105);
        QCOMPARE(behavior->lastStreamConfig.width, 1280);
        QCOMPARE(behavior->lastStreamConfig.height, 720);
        QCOMPARE(behavior->lastStreamConfig.fps, 30);
        QCOMPARE(behavior->lastStreamConfig.audioConfiguration, AUDIO_CONFIGURATION_STEREO);
        QCOMPARE(behavior->lastStreamConfig.supportedVideoFormats, VIDEO_FORMAT_H264);
        QCOMPARE(behavior->lastPhysicalDisplayMode, HostPhysicalDisplayMode::FollowHost);

        // 第二次调用验证随机 AES Key 不同
        controller.restartHost(uuid);
        QTRY_COMPARE(finishedSpy.count(), 1);
        QCOMPARE(behavior->capturedAesKeys.size(), 2);
        QVERIFY(behavior->capturedAesKeys.at(0) != QByteArray(16, '\0'));
        QVERIFY(behavior->capturedAesKeys.at(0) != behavior->capturedAesKeys.at(1));
    }

    // 6. 服务端 busy + 本机活动会话：唯一命中后先断开本地会话、先 quitApp 释放占用（容忍取消异常）再发 startApp
    void controllerDisconnectsLocalSessionAndQuitsBusyServerBeforeLaunch()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("ctrl_busy.ini")), QSettings::IniFormat);

        const QString uuid = QStringLiteral("host-busy-1");
        auto behavior = std::make_shared<MockTransportBehavior>();
        behavior->serverInfoXml = makeServerInfoXml(uuid, true, true, 1);
        behavior->throwOnQuit = true; // 模拟可预期的 quitApp 取消异常
        behavior->apps = {
            makeApp(1, QStringLiteral("Desktop")),
            makeApp(208, QStringLiteral("Shutdown"))
        };

        QStringList disconnectedHosts;
        HostPowerController controller(
            &settings,
            [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                return std::make_unique<MockPowerTransport>(behavior);
            },
            [uuid](const QString& requested) -> std::optional<HostPowerController::HostSnapshot> {
                if (requested == uuid) {
                    return makeOnlineSnapshot(uuid);
                }
                return std::nullopt;
            });
        PowerDisconnectIntent::Completion disconnected;
        controller.setPreparePowerDisconnectCallback([&](const auto& request, auto complete) {
            disconnectedHosts.append(request.hostUuid);
            QCOMPARE(request.reason, PowerDisconnectIntent::DisconnectReason::PowerAction);
            disconnected = std::move(complete);
        });
        QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);

        controller.shutdownHost(uuid);
        QTRY_VERIFY(disconnected);
        QCOMPARE(behavior->quitAppCount.load(), 0);
        QCOMPARE(behavior->startAppCount.load(), 0);
        disconnected(true);
        QTRY_COMPARE(finishedSpy.count(), 1);

        QCOMPARE(disconnectedHosts, QStringList{uuid});
        QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::Succeeded);

        const QStringList expectedOrder = {
            QStringLiteral("getPairedServerInfo"),
            QStringLiteral("getAppList"),
            QStringLiteral("quitApp"),
            QStringLiteral("startApp")
        };
        QCOMPARE(behavior->callOrder, expectedOrder);
        QCOMPARE(behavior->lastStartAppId, 208);

        // 未命中电源命令时，严禁断开正在串流的本地会话，也严禁 quitApp/startApp
        disconnectedHosts.clear();
        behavior->callOrder.clear();
        behavior->apps = {makeApp(1, QStringLiteral("Desktop"))};

        QSignalSpy guideSpy(&controller, &HostPowerController::setupGuideRequired);
        controller.shutdownHost(uuid);
        QTRY_COMPARE(guideSpy.count(), 1);
        QVERIFY(disconnectedHosts.isEmpty());
        QCOMPARE(behavior->quitAppCount.load(), 1);
        QCOMPARE(behavior->startAppCount.load(), 1);
    }

    // 7. startApp 阶段连接断开/超时/拒绝归类为 DispatchedConnectionClosed
    void controllerClassifiesPostLaunchDisconnectsAsDispatchedConnectionClosed()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("ctrl_disconn.ini")), QSettings::IniFormat);

        const QString uuid = QStringLiteral("host-disconn-1");
        const QVector<QNetworkReply::NetworkError> expectedDisconnectErrors = {
            QNetworkReply::RemoteHostClosedError,
            QNetworkReply::NetworkSessionFailedError,
            QNetworkReply::TimeoutError,
            QNetworkReply::ConnectionRefusedError
        };

        for (QNetworkReply::NetworkError err : expectedDisconnectErrors) {
            auto behavior = std::make_shared<MockTransportBehavior>();
            behavior->serverInfoXml = makeServerInfoXml(uuid);
            behavior->apps = {makeApp(301, QStringLiteral("关机"))};
            behavior->throwNetworkOnStart = true;
            behavior->startNetworkError = err;

            HostPowerController controller(
                &settings,
                [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                    return std::make_unique<MockPowerTransport>(behavior);
                },
                [uuid](const QString& requested) -> std::optional<HostPowerController::HostSnapshot> {
                    if (requested == uuid) {
                        return makeOnlineSnapshot(uuid);
                    }
                    return std::nullopt;
                });

            QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
            controller.shutdownHost(uuid);
            QTRY_COMPARE(finishedSpy.count(), 1);

            QCOMPARE(behavior->getPairedServerInfoCount, 1);
            QCOMPARE(behavior->getAppListCount, 1);
            QCOMPARE(behavior->startAppCount.load(), 1);
            QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::DispatchedConnectionClosed);
            QVERIFY(finishedSpy.first().at(4).toString().contains(QStringLiteral("连接已中断")));
        }
    }

    // 8. 明确协议/配对/离线/GFE 错误归类为 Failed
    void controllerFailsClearlyOnOfflineUnpairedIdentityMismatchAndGfeErrors()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("ctrl_fail.ini")), QSettings::IniFormat);
        const QString uuid = QStringLiteral("host-fail-1");

        // 8.1 离线主机
        {
            HostPowerController::HostSnapshot offlineSnap = makeOnlineSnapshot(uuid);
            offlineSnap.online = false;
            bool transportCreated = false;
            HostPowerController controller(
                &settings,
                [&transportCreated](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) -> std::unique_ptr<HostPowerController::Transport> {
                    transportCreated = true;
                    return nullptr;
                },
                [offlineSnap](const QString&) { return offlineSnap; });

            QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
            controller.restartHost(uuid);
            QCOMPARE(transportCreated, false);
            QCOMPARE(finishedSpy.count(), 1);
            QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::Failed);
        }

        // 8.2 服务端 uniqueid 不匹配
        {
            auto behavior = std::make_shared<MockTransportBehavior>();
            behavior->serverInfoXml = makeServerInfoXml(QStringLiteral("other-host-uuid"));
            behavior->apps = {makeApp(1, QStringLiteral("重启"))};

            HostPowerController controller(
                &settings,
                [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                    return std::make_unique<MockPowerTransport>(behavior);
                },
                [uuid](const QString&) { return makeOnlineSnapshot(uuid); });

            QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
            controller.restartHost(uuid);
            QTRY_COMPARE(finishedSpy.count(), 1);
            QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::Failed);
            QCOMPARE(behavior->getAppListCount, 0);
            QCOMPARE(behavior->startAppCount.load(), 0);
        }

        // 8.3 PairStatus != 1
        {
            auto behavior = std::make_shared<MockTransportBehavior>();
            behavior->serverInfoXml = makeServerInfoXml(uuid, false);

            HostPowerController controller(
                &settings,
                [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                    return std::make_unique<MockPowerTransport>(behavior);
                },
                [uuid](const QString&) { return makeOnlineSnapshot(uuid); });

            QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
            controller.restartHost(uuid);
            QTRY_COMPARE(finishedSpy.count(), 1);
            QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::Failed);
            QCOMPARE(behavior->startAppCount.load(), 0);
        }

        // 8.4 startApp 返回明确 GFE 错误码
        {
            auto behavior = std::make_shared<MockTransportBehavior>();
            behavior->serverInfoXml = makeServerInfoXml(uuid);
            behavior->apps = {makeApp(55, QStringLiteral("重启"))};
            behavior->throwGfeOnStart = true;
            behavior->startGfeStatusCode = 503;

            HostPowerController controller(
                &settings,
                [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                    return std::make_unique<MockPowerTransport>(behavior);
                },
                [uuid](const QString&) { return makeOnlineSnapshot(uuid); });

            QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
            controller.restartHost(uuid);
            QTRY_COMPARE(finishedSpy.count(), 1);
            QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::Failed);
        }
    }

    // 9. 未配置指引信号 + 绑定保存并自动重跑 + 后续改名触发 InvalidBinding 保护
    void controllerEmitsSetupGuideAndRetriesAfterBinding()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("ctrl_guide.ini")), QSettings::IniFormat);

        const QString uuid = QStringLiteral("host-guide-1");
        auto behavior = std::make_shared<MockTransportBehavior>();
        behavior->serverInfoXml = makeServerInfoXml(uuid);
        behavior->apps = {
            makeApp(10, QStringLiteral("Desktop")),
            makeApp(20, QStringLiteral("My Custom Reboot"))
        };

        HostPowerController controller(
            &settings,
            [behavior](const HostPowerController::HostSnapshot&, const HostPowerController::CancelFlag&) {
                return std::make_unique<MockPowerTransport>(behavior);
            },
            [uuid](const QString&) { return makeOnlineSnapshot(uuid, QStringLiteral("Dev-Box")); });

        QSignalSpy guideSpy(&controller, &HostPowerController::setupGuideRequired);
        QSignalSpy savedSpy(&controller, &HostPowerController::bindingSaved);
        QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);

        // 第一次执行：未配置 -> 发射 setupGuideRequired，带候选列表与推荐命令
        controller.restartHost(uuid);
        QTRY_COMPARE(guideSpy.count(), 1);
        QTRY_COMPARE(finishedSpy.count(), 1);
        QCOMPARE(behavior->startAppCount.load(), 0);

        const QList<QVariant> guideArgs = guideSpy.takeFirst();
        QCOMPARE(guideArgs.at(0).toString(), uuid);
        QCOMPARE(guideArgs.at(1).toString(), QStringLiteral("Dev-Box"));
        QCOMPARE(guideArgs.at(2).value<HostPowerController::Action>(), HostPowerController::Restart);
        QCOMPARE(guideArgs.at(3).value<HostPowerController::SetupReason>(), HostPowerController::NotConfigured);
        const QVariantList candidates = guideArgs.at(5).toList();
        QCOMPARE(candidates.size(), 2);
        QCOMPARE(guideArgs.at(6).toString(), QStringLiteral("cmd /c shutdown /r /t 0"));
        QCOMPARE(finishedSpy.takeFirst().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::SetupRequired);

        // 用户在配置指引弹窗中绑定 ID=20 并立即重试
        QVERIFY(controller.bindPowerAppAndRetry(uuid, HostPowerController::Restart,
                                                20, QStringLiteral("My Custom Reboot")));
        QCOMPARE(savedSpy.count(), 1);
        QTRY_COMPARE(finishedSpy.count(), 1);
        QCOMPARE(finishedSpy.takeFirst().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::Succeeded);
        QCOMPARE(behavior->startAppCount.load(), 1);
        QCOMPARE(behavior->lastStartAppId, 20);

        // 随后主机把 ID=20 改名为其他应用 -> 再次执行必须报 InvalidBinding，绝不误触发！
        behavior->apps = {
            makeApp(10, QStringLiteral("Desktop")),
            makeApp(20, QStringLiteral("Calculator"))
        };
        controller.restartHost(uuid);
        QTRY_COMPARE(guideSpy.count(), 1);
        QCOMPARE(guideSpy.first().at(3).value<HostPowerController::SetupReason>(),
                 HostPowerController::InvalidBinding);
        QCOMPARE(behavior->startAppCount.load(), 1); // 未增加，防改名误触生效！
    }

    // 10. 验证通过 ComputerManager::visitDesktopHost() 抓取主机快照路径
    void controllerUsesComputerManagerVisitDesktopHostByDefault()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QSettings settings(tempDir.filePath(QStringLiteral("ctrl_cm.ini")), QSettings::IniFormat);

        const QString uuid = QStringLiteral("host-cm-uuid");
        NvComputer pc;
        pc.uuid = uuid;
        pc.name = QStringLiteral("Workstation");
        pc.state = NvComputer::CS_ONLINE;
        pc.pairState = NvComputer::PS_PAIRED;
        pc.isSupportedServerVersion = true;
        pc.isNvidiaServerSoftware = false;
        pc.activeAddress = NvAddress(QStringLiteral("127.0.0.1"), 47989);
        pc.activeHttpsPort = 47984;
        pc.serverCert = testCertificate();
        PowerTestStubs::registerDesktopHost(uuid, pc);

        ComputerManager manager(nullptr);
        auto behavior = std::make_shared<MockTransportBehavior>();
        behavior->serverInfoXml = makeServerInfoXml(uuid);
        behavior->apps = {makeApp(701, QStringLiteral("Reboot"))};

        HostPowerController controller(&manager, &settings);
        controller.setTransportFactory([behavior](const HostPowerController::HostSnapshot&,
                                                  const HostPowerController::CancelFlag&) {
            return std::make_unique<MockPowerTransport>(behavior);
        });
        controller.setPreparePowerDisconnectCallback([](const auto&, auto complete) { complete(true); });

        QSignalSpy finishedSpy(&controller, &HostPowerController::executionFinished);
        controller.restartHost(uuid);
        QTRY_COMPARE(finishedSpy.count(), 1);

        QCOMPARE(PowerTestStubs::visitedUuids(), QStringList{uuid});
        QCOMPARE(finishedSpy.first().at(1).toString(), QStringLiteral("Workstation"));
        QCOMPARE(finishedSpy.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::Succeeded);
        QCOMPARE(behavior->lastStartAppId, 701);
    }

    void blocksAllAutomaticConnectionsAcrossPowerAction_data()
    {
        QTest::addColumn<SessionPhase>("phase");
        QTest::addColumn<bool>("interruptBeforeIntent");
        QTest::addColumn<bool>("resumeManually");
        QTest::newRow("idle") << Idle << false << false;
        QTest::newRow("refreshing") << Refreshing << false << false;
        QTest::newRow("starting-prepared") << Prepared << false << false;
        QTest::newRow("starting-initialized") << Initializing << false << false;
        QTest::newRow("streaming-quits-then-interrupts") << Streaming << false << false;
        QTest::newRow("streaming-interrupts-then-quits") << Streaming << true << true;
        QTest::newRow("already-disconnecting") << Disconnecting << true << false;
        QTest::newRow("session-outside-desktop-controller") << External << false << false;
    }

    void blocksAllAutomaticConnectionsAcrossPowerAction()
    {
        QFETCH(SessionPhase, phase);
        QFETCH(bool, interruptBeforeIntent);
        QFETCH(bool, resumeManually);
        const QString uuid = QStringLiteral("power-matrix-") + QString::fromLatin1(QTest::currentDataTag());
        const bool needsDisconnect = phase >= Initializing;
        PowerHarness h(uuid, 15000, needsDisconnect);
        const auto oldGeneration = PowerDisconnectIntent::state(uuid).generation;
        const auto deferredToken = h.desktop.automaticReconnectGeneration(uuid);
        QSignalSpy ready(&h.desktop, &DesktopLaunchController::sessionReady);
        QSignalSpy intentPublished(&h.desktop, &DesktopLaunchController::powerIntentPublished);
        QSignalSpy finished(&h.power, &HostPowerController::executionFinished);

        h.backend.deferFetch = phase == Refreshing;
        if (phase == External) {
            auto* session = h.backend.createSession(uuid, 1, makeApp(1, QStringLiteral("Desktop")), {}, {}, 0);
            session->setParent(&h.backend);
        } else if (phase != Idle) {
            h.desktop.launchDesktopForHost(uuid);
        }
        if (needsDisconnect) {
            h.backend.initializeSession();
        }
        if (phase >= Streaming) {
            h.backend.startSession();
        }
        if (phase == Disconnecting) {
            h.backend.disconnecting = true;
        }
        const auto baseline = h.backend.counts.value(uuid);
        const auto stageToken = h.desktop.requestToken();
        const int readyBeforePower = ready.count();

        // The outage may enqueue the reconnect event before the power intent is published.
        // Delay its consumer until the power request has fenced the captured generation.
        QList<std::function<void()>> pending;
        if (interruptBeforeIntent) {
            pending.append([&] { h.backend.retryInterruptedSession(1, uuid, oldGeneration); });
        }
        h.power.restartHost(uuid);
        QTRY_COMPARE(intentPublished.count(), 1);
        QCOMPARE(intentPublished.first().first().toString(), uuid);
        QVERIFY(PowerDisconnectIntent::state(uuid).blocked);
        QVERIFY(!h.desktop.canReconnectAutomatically(uuid, deferredToken));
        QVERIFY(!h.desktop.canStartPreparedSession(uuid, stageToken));

        if (!interruptBeforeIntent) {
            pending.append([&] { h.backend.retryInterruptedSession(1, uuid, oldGeneration); });
        }
        for (const auto& event : pending) {
            event();
        }
        QMetaObject::invokeMethod(&h.desktop, [&] {
            h.desktop.launchAutomaticReconnect(uuid, deferredToken, QString(), QVariant());
        }, Qt::QueuedConnection);
        QCoreApplication::sendPostedEvents(&h.desktop, QEvent::MetaCall);
        if (phase == Refreshing) {
            h.backend.fetchReply({{}, {makeApp(1, QStringLiteral("Desktop"))}});
            h.backend.deferFetch = false;
        }
        if (needsDisconnect) {
            QCOMPARE(h.backend.disconnectRequests.size(), 1);
            QCOMPARE(h.backend.teardownStarts, phase == Disconnecting ? 0 : 1);
            const auto request = h.backend.disconnectRequests.first();
            QCOMPARE(request.hostUuid, uuid);
            QCOMPARE(request.reason, PowerDisconnectIntent::DisconnectReason::PowerAction);
            QCOMPARE(request.generation, PowerDisconnectIntent::state(uuid).generation);
            QCOMPARE(h.transport->quitAppCount.load(), 0);
            QCOMPARE(h.transport->startAppCount.load(), 0);
            QVERIFY(h.power.isBusy());

            // A repeated click and a manual connect while awaiting teardown
            // must not start another command, release the fence, or start a desktop.
            h.power.restartHost(uuid);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(finished.takeFirst().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::Failed);
            h.desktop.launchDesktopForHost(uuid);
            QVERIFY(PowerDisconnectIntent::state(uuid).blocked);
            h.backend.finishDisconnect();
        } else {
            QVERIFY(h.backend.disconnectRequests.isEmpty());
        }
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::Succeeded);
        QCOMPARE(h.transport->startAppCount.load(), 1);
        QCOMPARE(h.transport->lastStartVerb, QStringLiteral("launch"));
        QCOMPARE(h.transport->lastStartAppId, 77);
        QCOMPARE(h.transport->quitAppCount.load(), needsDisconnect ? 1 : 0);
        QCOMPARE(h.desktop.state(), DesktopLaunchController::Idle);

        for (const qint64 onlineAt : {59999, 60001, 125000}) {
            h.backend.setOnline(uuid, false);
            h.backend.setOnline(uuid, true);
            QVERIFY(PowerDisconnectIntent::state(uuid).blocked);
            h.backend.retryInterruptedSession(onlineAt, uuid, oldGeneration);
            h.desktop.launchAutomaticReconnect(uuid, deferredToken, {}, {});
        }
        QCOMPARE(ready.count(), readyBeforePower);
        compareTraffic(h.backend.counts.value(uuid), baseline);

        h.backend.resumeOnNextLaunch = resumeManually;
        h.desktop.launchDesktopForHost(uuid);
        QCOMPARE(ready.count(), readyBeforePower + 1);
        h.backend.initializeSession();
        h.backend.startSession();
        QVERIFY(!PowerDisconnectIntent::state(uuid).blocked);
        QVERIFY(!h.desktop.canReconnectAutomatically(uuid, deferredToken));
        h.backend.retryInterruptedSession(59999, uuid, oldGeneration);
        compareTraffic(h.backend.counts.value(uuid), baseline, 1, resumeManually ? 0 : 1, resumeManually ? 1 : 0);
        QCOMPARE(h.transport->startAppCount.load(), 1);
    }

    void powerOnOtherHostPreservesLiveAndTransientReconnect()
    {
        const QString uuid = QStringLiteral("power-isolated-target");
        const QString other = QStringLiteral("power-isolated-stream");
        PowerHarness h(uuid);
        h.backend.setOnline(other, true);
        h.desktop.launchDesktopForHost(other);
        h.backend.initializeSession();
        h.backend.startSession();
        const auto baseline = h.backend.counts.value(other);
        const auto generation = PowerDisconnectIntent::state(other).generation;

        QSignalSpy finished(&h.power, &HostPowerController::executionFinished);
        h.power.restartHost(uuid);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                 HostPowerController::Succeeded);
        QCOMPARE(h.transport->startAppCount.load(), 1);
        QCOMPARE(h.transport->lastStartAppId, 77);
        QCOMPARE(h.desktop.activeSessionHostUuid(), other);
        QVERIFY(h.backend.disconnectRequests.isEmpty());
        compareTraffic(h.backend.counts.value(uuid), {});
        compareTraffic(h.backend.counts.value(other), baseline);

        h.backend.retryInterruptedSession(59999, other, generation);
        h.backend.retryInterruptedSession(60001, other, generation);
        compareTraffic(h.backend.counts.value(other), baseline, 0, 0, 1);
    }

    void failedDisconnectNeverDispatchesOrRestoresPendingWork_data()
    {
        QTest::addColumn<bool>("cancelled");
        QTest::newRow("timeout") << false;
        QTest::newRow("cancel") << true;
    }

    void failedDisconnectNeverDispatchesOrRestoresPendingWork()
    {
        QFETCH(bool, cancelled);
        const QString uuid = QStringLiteral("power-unconfirmed-") + QString::fromLatin1(QTest::currentDataTag());
        PowerHarness h(uuid, cancelled ? 15000 : 250, true);
        const auto oldGeneration = h.desktop.automaticReconnectGeneration(uuid);
        h.desktop.launchDesktopForHost(uuid);
        h.backend.initializeSession();
        const auto baseline = h.backend.counts.value(uuid);
        QSignalSpy finished(&h.power, &HostPowerController::executionFinished);
        h.power.restartHost(uuid);
        QTRY_COMPARE(h.backend.disconnectRequests.size(), 1);
        if (cancelled) {
            h.power.cancelCurrent();
            QCOMPARE(finished.count(), 0);
        } else {
            QTRY_COMPARE(finished.count(), 1);
            QCOMPARE(finished.first().at(3).value<HostPowerController::ExecutionOutcome>(),
                     HostPowerController::Failed);
            QVERIFY(finished.first().at(4).toString().contains(QStringLiteral("未发送电源指令")));
        }
        QVERIFY(!h.power.isBusy());
        h.backend.finishDisconnect();
        QCoreApplication::sendPostedEvents(&h.desktop, QEvent::MetaCall);
        QCOMPARE(h.transport->quitAppCount.load(), 0);
        QCOMPARE(h.transport->startAppCount.load(), 0);

        h.backend.setOnline(uuid, false);
        h.backend.setOnline(uuid, true);
        h.desktop.launchAutomaticReconnect(uuid, oldGeneration, {}, {});
        compareTraffic(h.backend.counts.value(uuid), baseline);
        QVERIFY(PowerDisconnectIntent::state(uuid).blocked);

        h.desktop.launchDesktopForHost(uuid);
        h.backend.initializeSession();
        h.backend.startSession();
        compareTraffic(h.backend.counts.value(uuid), baseline, 1, 1);
        QCOMPARE(h.transport->startAppCount.load(), 0);
    }
};

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "rhi");
    qputenv("QSG_RHI_BACKEND", "d3d11");

    QCoreApplication app(argc, argv);
    Rc3PowerCommandTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "main.moc"
