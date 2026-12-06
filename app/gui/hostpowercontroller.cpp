#include "hostpowercontroller.h"

#include "backend/computermanager.h"
#include "backend/nvhttp.h"

#include <QDebug>
#include <QMetaObject>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QReadLocker>
#include <QRunnable>
#include <QTimer>
#include <QXmlStreamReader>

#include <cstring>
#include <utility>

namespace {

constexpr int kServerInfoTimeoutMs = 5000;

QString xmlTagValue(const QString& xml, QStringView tagName)
{
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        if (reader.readNext() == QXmlStreamReader::StartElement && reader.name() == tagName) {
            return reader.readElementText();
        }
    }
    return {};
}

bool serverInfoReportsBusy(const QString& serverInfo)
{
    return xmlTagValue(serverInfo, u"state").endsWith(QStringLiteral("_SERVER_BUSY"));
}

bool isExpectedPowerDispatchNetworkDisconnect(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::NetworkSessionFailedError:
    case QNetworkReply::TimeoutError:
    case QNetworkReply::ConnectionRefusedError:
        return true;
    default:
        return false;
    }
}

QVariantList toCandidateVariantList(const QVector<NvApp>& apps)
{
    QVariantList result;
    result.reserve(apps.size());
    for (const auto& app : apps) {
        if (app.id <= 0) {
            continue;
        }
        result.append(QVariantMap{
            {QStringLiteral("id"), app.id},
            {QStringLiteral("name"), app.name}
        });
    }
    return result;
}

class NvHttpPowerTransport final : public HostPowerController::Transport
{
public:
    NvHttpPowerTransport(const HostPowerController::HostSnapshot& snapshot,
                         const HostPowerController::CancelFlag& cancelFlag)
        : m_Http(snapshot.activeAddress,
                 snapshot.activeHttpsPort,
                 snapshot.serverCert,
                 !snapshot.isNvidiaServerSoftware,
                 nullptr,
                 snapshot.uuid)
    {
        m_Http.setCancelFlag(cancelFlag);
    }

    QString getPairedServerInfo(int timeoutMs) override
    {
        return m_Http.getPairedServerInfo(NvHTTP::NVLL_ERROR, timeoutMs);
    }

    QVector<NvApp> getAppList(bool requireComplete) override
    {
        return m_Http.getAppList(requireComplete);
    }

    void quitApp() override
    {
        m_Http.quitApp();
    }

    void startApp(const QString& verb,
                  bool isGfe,
                  int appId,
                  PSTREAM_CONFIGURATION streamConfig,
                  bool sops,
                  bool localAudio,
                  int gamepadMask,
                  bool persistGameControllersOnDisconnect,
                  QString& rtspSessionUrl,
                  int screenCombinationMode,
                  const std::optional<bool>& useVdd,
                  const QString& displayName,
                  RemoteStreamConfig& remoteStreamConfig,
                  HostPhysicalDisplayMode physicalDisplayMode) override
    {
        m_Http.startApp(verb,
                        isGfe,
                        appId,
                        streamConfig,
                        sops,
                        localAudio,
                        gamepadMask,
                        persistGameControllersOnDisconnect,
                        rtspSessionUrl,
                        screenCombinationMode,
                        useVdd,
                        displayName,
                        remoteStreamConfig,
                        physicalDisplayMode);
    }

private:
    NvHTTP m_Http;
};

HostPowerController::TransportFactory createDefaultTransportFactory()
{
    return [](const HostPowerController::HostSnapshot& snapshot,
              const HostPowerController::CancelFlag& cancelFlag) -> std::unique_ptr<HostPowerController::Transport> {
        return std::make_unique<NvHttpPowerTransport>(snapshot, cancelFlag);
    };
}

class LambdaRunnable final : public QRunnable
{
public:
    explicit LambdaRunnable(std::function<void()> fn) : m_Fn(std::move(fn))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        if (m_Fn) {
            m_Fn();
        }
    }

private:
    std::function<void()> m_Fn;
};

} // namespace

HostPowerController::HostPowerController(ComputerManager* manager,
                                         QSettings* settings,
                                         QObject* parent)
    : QObject(parent),
      m_Manager(manager),
      m_Settings(settings ? settings : new QSettings(this)),
      m_TransportFactory(createDefaultTransportFactory())
{
    m_WorkerPool.setMaxThreadCount(1);
}

HostPowerController::HostPowerController(QSettings* settings,
                                         TransportFactory transportFactory,
                                         HostSnapshotProvider snapshotProvider,
                                         QObject* parent)
    : QObject(parent),
      m_Settings(settings ? settings : new QSettings(this)),
      m_TransportFactory(transportFactory ? std::move(transportFactory) : createDefaultTransportFactory()),
      m_SnapshotProvider(std::move(snapshotProvider)),
      m_PreparePowerDisconnect([](const auto&, auto complete) { complete(true); })
{
    m_WorkerPool.setMaxThreadCount(1);
}

HostPowerController::~HostPowerController()
{
    if (m_CancelFlag) {
        m_CancelFlag->store(true);
    }
    m_WorkerPool.waitForDone();
    if (m_PowerIntent) {
        PowerDisconnectIntent::finish(*m_PowerIntent);
    }
}

void HostPowerController::setTransportFactory(TransportFactory transportFactory)
{
    m_TransportFactory = transportFactory ? std::move(transportFactory) : createDefaultTransportFactory();
}

void HostPowerController::setHostSnapshotProvider(HostSnapshotProvider snapshotProvider)
{
    m_SnapshotProvider = std::move(snapshotProvider);
}

void HostPowerController::setPreparePowerDisconnectCallback(PreparePowerDisconnectCallback callback, int timeoutMs)
{
    m_PreparePowerDisconnect = std::move(callback);
    m_DisconnectTimeoutMs = qMax(1, timeoutMs);
}

PowerCommandResolver::PowerAction HostPowerController::toResolverAction(Action action)
{
    return action == Restart
            ? PowerCommandResolver::PowerAction::Restart
            : PowerCommandResolver::PowerAction::Shutdown;
}

STREAM_CONFIGURATION HostPowerController::buildMinimalStreamConfiguration()
{
    STREAM_CONFIGURATION config;
    std::memset(&config, 0, sizeof(config));
    config.videoFecPercentage = -2;
    config.width = 1280;
    config.height = 720;
    config.fps = 30;
    config.bitrate = 5000;
    config.packetSize = 1024;
    config.streamingRemotely = STREAM_CFG_AUTO;
    config.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    config.supportedVideoFormats = VIDEO_FORMAT_H264;
    config.colorSpace = COLORSPACE_REC_709;
    config.colorRange = COLOR_RANGE_LIMITED;
    config.encryptionFlags = ENCFLG_NONE;

    auto* rng = QRandomGenerator::system();
    quint32 keyWords[4] = {};
    rng->fillRange(keyWords);
    std::memcpy(config.remoteInputAesKey, keyWords, sizeof(config.remoteInputAesKey));

    quint32 ivWord = rng->generate();
    std::memcpy(config.remoteInputAesIv, &ivWord, sizeof(ivWord));

    return config;
}

QString HostPowerController::recommendedCommand(Action action) const
{
    return PowerCommandResolver::recommendedCommand(toResolverAction(action));
}

QString HostPowerController::actionDisplayName(Action action) const
{
    return action == Restart ? QStringLiteral("重启") : QStringLiteral("关机");
}

QVariantMap HostPowerController::getSavedPowerAppBinding(const QString& hostUuid, Action action) const
{
    QVariantMap result;
    if (!m_Settings || hostUuid.isEmpty()) {
        result.insert(QStringLiteral("appId"), 0);
        result.insert(QStringLiteral("appName"), QString());
        return result;
    }

    const auto binding = PowerCommandResolver::loadBinding(*m_Settings, hostUuid, toResolverAction(action));
    result.insert(QStringLiteral("appId"), binding.appId);
    result.insert(QStringLiteral("appName"), binding.appName);
    return result;
}

bool HostPowerController::savePowerAppBinding(const QString& hostUuid, Action action,
                                              int appId, const QString& appName)
{
    if (!m_Settings || hostUuid.isEmpty()) {
        return false;
    }

    const bool ok = PowerCommandResolver::saveBinding(*m_Settings, hostUuid, toResolverAction(action),
                                                      appId, appName);
    if (ok) {
        emit bindingSaved(hostUuid, action, appId > 0 ? appId : 0, appName);
    }
    return ok;
}

bool HostPowerController::clearPowerAppBinding(const QString& hostUuid, Action action)
{
    if (!m_Settings || hostUuid.isEmpty()) {
        return false;
    }
    return PowerCommandResolver::clearBinding(*m_Settings, hostUuid, toResolverAction(action));
}

bool HostPowerController::bindPowerAppAndRetry(const QString& hostUuid, Action action,
                                               int appId, const QString& appName)
{
    if (hostUuid.isEmpty() || (appId <= 0 && appName.trimmed().isEmpty())) {
        emit executionFinished(hostUuid, QString(), action, Failed,
                               QStringLiteral("请选择有效的主机应用后再保存绑定。"));
        return false;
    }

    if (!savePowerAppBinding(hostUuid, action, appId, appName)) {
        emit executionFinished(hostUuid, QString(), action, Failed,
                               QStringLiteral("保存远程电源命令绑定失败，请检查配置文件权限。"));
        return false;
    }

    executePowerAction(hostUuid, action);
    return true;
}

void HostPowerController::cancelCurrent()
{
    if (m_CancelFlag) {
        m_CancelFlag->store(true);
        // Keep the fence owned until an in-flight transport call returns.
        if (m_Dispatching) {
            return;
        }
    }
    if (m_Busy) {
        ++m_RequestGeneration;
        setBusyState(false);
    }
}

void HostPowerController::restartHost(const QString& hostUuid)
{
    executePowerAction(hostUuid, Restart);
}

void HostPowerController::shutdownHost(const QString& hostUuid)
{
    executePowerAction(hostUuid, Shutdown);
}

std::optional<HostPowerController::HostSnapshot> HostPowerController::captureHostSnapshot(const QString& hostUuid) const
{
    if (hostUuid.isEmpty()) {
        return std::nullopt;
    }

    if (m_SnapshotProvider) {
        return m_SnapshotProvider(hostUuid);
    }

    std::optional<HostSnapshot> snapshot;
    if (m_Manager) {
        m_Manager->visitDesktopHost(hostUuid, [&](NvComputer& computer) {
            QReadLocker lock(&computer.lock);
            HostSnapshot s;
            s.uuid = computer.uuid;
            s.name = computer.name;
            s.online = (computer.state == NvComputer::CS_ONLINE);
            s.paired = (computer.pairState == NvComputer::PS_PAIRED && !computer.serverCert.isNull());
            s.supported = computer.isSupportedServerVersion;
            s.isNvidiaServerSoftware = computer.isNvidiaServerSoftware;
            s.activeAddress = computer.activeAddress;
            s.activeHttpsPort = computer.activeHttpsPort;
            s.serverCert = computer.serverCert;
            snapshot = std::move(s);
        });
    }
    return snapshot;
}

void HostPowerController::executePowerAction(const QString& hostUuid, Action action)
{
    const QString actionText = actionDisplayName(action);

    if (m_Busy) {
        emit executionFinished(hostUuid, QString(), action, Failed,
                               QStringLiteral("已有远程电源操作正在执行，请等待当前任务完成后重试。"));
        return;
    }

    if (hostUuid.isEmpty()) {
        emit executionFinished(hostUuid, QString(), action, Failed,
                               QStringLiteral("未指定目标设备，无法执行%1。").arg(actionText));
        return;
    }

    const auto snapshotOpt = captureHostSnapshot(hostUuid);
    if (!snapshotOpt.has_value()) {
        emit executionFinished(hostUuid, QString(), action, Failed,
                               QStringLiteral("未找到目标设备，可能已被移除。"));
        return;
    }

    const HostSnapshot snapshot = *snapshotOpt;
    const QString displayName = snapshot.name.isEmpty() ? snapshot.uuid : snapshot.name;

    if (snapshot.uuid != hostUuid) {
        emit executionFinished(hostUuid, displayName, action, Failed,
                               QStringLiteral("目标设备标识已变化，请重新选择设备。"));
        return;
    }
    if (!snapshot.online) {
        emit executionFinished(snapshot.uuid, displayName, action, Failed,
                               QStringLiteral("设备“%1”当前处于离线状态，无法执行%2。").arg(displayName, actionText));
        return;
    }
    if (!snapshot.paired || snapshot.serverCert.isNull()) {
        emit executionFinished(snapshot.uuid, displayName, action, Failed,
                               QStringLiteral("设备“%1”尚未完成配对或缺少配对证书，请先配对后再试。").arg(displayName));
        return;
    }
    if (snapshot.activeAddress.isNull() || snapshot.activeHttpsPort == 0) {
        emit executionFinished(snapshot.uuid, displayName, action, Failed,
                               QStringLiteral("设备“%1”缺少有效的 HTTPS 地址，无法执行%2。").arg(displayName, actionText));
        return;
    }
    if (!snapshot.supported) {
        emit executionFinished(snapshot.uuid, displayName, action, Failed,
                               QStringLiteral("设备“%1”的服务端版本不受支持，无法执行%2。").arg(displayName, actionText));
        return;
    }

    const auto resolverAction = toResolverAction(action);
    const auto binding = m_Settings
            ? PowerCommandResolver::loadBinding(*m_Settings, snapshot.uuid, resolverAction)
            : PowerCommandResolver::Binding{};

    const quint64 generation = ++m_RequestGeneration;
    CancelFlag cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_CancelFlag = cancelFlag;
    setBusyState(true, snapshot.uuid, action);

    const TransportFactory factory = m_TransportFactory;
    QPointer<HostPowerController> self(this);

    m_WorkerPool.start(new LambdaRunnable([self, generation, snapshot, displayName, action, resolverAction, binding, factory, cancelFlag]() {
        Stage1Result stage1;
        try {
            if (cancelFlag->load()) {
                stage1.cancelled = true;
            } else {
                std::shared_ptr<Transport> transport(factory(snapshot, cancelFlag).release());
                if (!transport) {
                    stage1.protocolFailed = true;
                    stage1.errorMessage = QStringLiteral("无法创建与目标主机的安全通信通道。");
                } else {
                    // 1. 核验配对身份与唯一标识
                    const QString serverInfo = transport->getPairedServerInfo(kServerInfoTimeoutMs);
                    if (cancelFlag->load()) {
                        stage1.cancelled = true;
                    } else {
                        const QString remoteUuid = xmlTagValue(serverInfo, u"uniqueid");
                        const QString pairStatus = xmlTagValue(serverInfo, u"PairStatus");
                        if (remoteUuid != snapshot.uuid) {
                            stage1.protocolFailed = true;
                            stage1.errorMessage = QStringLiteral("目标主机身份校验失败（UUID 不匹配），已终止操作。");
                        } else if (pairStatus != QStringLiteral("1")) {
                            stage1.protocolFailed = true;
                            stage1.errorMessage = QStringLiteral("目标主机当前未处于已配对状态，请重新配对后再试。");
                        } else {
                            stage1.serverBusy = serverInfoReportsBusy(serverInfo);

                            // 2. 拉取最新完整应用列表并解析电源命令
                            const QVector<NvApp> apps = transport->getAppList(true);
                            if (cancelFlag->load()) {
                                stage1.cancelled = true;
                            } else {
                                stage1.resolveResult = PowerCommandResolver::resolve(
                                            snapshot.uuid, resolverAction, binding, apps);
                                stage1.transport = std::move(transport);
                            }
                        }
                    }
                }
            }
        } catch (const QtNetworkReplyException& e) {
            if (cancelFlag->load() || e.getError() == QNetworkReply::OperationCanceledError) {
                stage1.cancelled = true;
            } else if (e.getError() == QNetworkReply::SslHandshakeFailedError) {
                stage1.protocolFailed = true;
                stage1.errorMessage = QStringLiteral("主机证书校验失败：%1").arg(e.toQString());
            } else {
                stage1.protocolFailed = true;
                stage1.errorMessage = QStringLiteral("无法连接到主机获取应用列表：%1").arg(e.toQString());
            }
        } catch (const GfeHttpResponseException& e) {
            stage1.protocolFailed = true;
            stage1.errorMessage = QStringLiteral("主机拒绝请求：%1").arg(e.toQString());
        } catch (const std::exception& e) {
            stage1.protocolFailed = true;
            stage1.errorMessage = QStringLiteral("获取主机应用列表失败：%1").arg(QString::fromUtf8(e.what()));
        }

        if (!self) {
            return;
        }

        QMetaObject::invokeMethod(self, [self, generation, snapshot, displayName, action, cancelFlag,
                                         stage1 = std::move(stage1)]() mutable {
            if (!self || self->m_RequestGeneration != generation) {
                return;
            }
            if (stage1.cancelled || cancelFlag->load()) {
                self->setBusyState(false);
                return;
            }
            if (stage1.protocolFailed) {
                self->finishExecution(generation, snapshot.uuid, displayName, action,
                                      Failed, stage1.errorMessage);
                return;
            }

            const QString actionText = self->actionDisplayName(action);
            using RStatus = PowerCommandResolver::Status;
            switch (stage1.resolveResult.status) {
            case RStatus::Found:
                break;
            case RStatus::NotConfigured: {
                const QString msg = QStringLiteral("设备“%1”尚未配置%2命令，请在 Sunshine 中添加对应应用，或从下方已有应用中绑定。")
                        .arg(displayName, actionText);
                const QVariantList candidates = toCandidateVariantList(stage1.resolveResult.candidates);
                const QString cmd = self->recommendedCommand(action);
                self->setBusyState(false);
                emit self->setupGuideRequired(snapshot.uuid, displayName, action,
                                              NotConfigured, msg, candidates, cmd);
                emit self->executionFinished(snapshot.uuid, displayName, action,
                                             SetupRequired, msg);
                return;
            }
            case RStatus::Ambiguous: {
                const QString msg = QStringLiteral("设备“%1”上匹配到多个可能的%2应用，为防止误触，请手动绑定唯一应用。")
                        .arg(displayName, actionText);
                const QVariantList candidates = toCandidateVariantList(stage1.resolveResult.candidates);
                const QString cmd = self->recommendedCommand(action);
                self->setBusyState(false);
                emit self->setupGuideRequired(snapshot.uuid, displayName, action,
                                              Ambiguous, msg, candidates, cmd);
                emit self->executionFinished(snapshot.uuid, displayName, action,
                                             SetupRequired, msg);
                return;
            }
            case RStatus::InvalidBinding: {
                const QString msg = QStringLiteral("设备“%1”此前绑定的%2应用已改名或不存在，为防止误触其他程序，请重新确认绑定。")
                        .arg(displayName, actionText);
                const QVariantList candidates = toCandidateVariantList(stage1.resolveResult.candidates);
                const QString cmd = self->recommendedCommand(action);
                self->setBusyState(false);
                emit self->setupGuideRequired(snapshot.uuid, displayName, action,
                                              InvalidBinding, msg, candidates, cmd);
                emit self->executionFinished(snapshot.uuid, displayName, action,
                                             SetupRequired, msg);
                return;
            }
            case RStatus::FetchFailed:
                self->finishExecution(generation, snapshot.uuid, displayName, action,
                                      Failed, QStringLiteral("获取主机应用列表失败。"));
                return;
            }

            const auto prepare = self->m_PreparePowerDisconnect;
            if (!prepare) {
                self->finishExecution(generation, snapshot.uuid, displayName, action, Failed,
                                      QStringLiteral("无法确认本地会话状态，未发送电源指令。"));
                return;
            }

            self->m_PowerIntent = PowerDisconnectIntent::publish(snapshot.uuid);
            if (!self->m_PowerIntent) {
                self->finishExecution(generation, snapshot.uuid, displayName, action, Failed,
                                      QStringLiteral("该设备已有电源操作正在执行。"));
                return;
            }
            const auto request = *self->m_PowerIntent;
            self->m_DispatchAfterDisconnect =
                    [self, generation, snapshot, action, app = stage1.resolveResult.app,
                     busy = stage1.serverBusy, transport = std::move(stage1.transport), cancelFlag]() mutable {
                self->beginDispatchStage(generation, snapshot, action, app, busy, std::move(transport), cancelFlag);
            };
            QTimer::singleShot(self->m_DisconnectTimeoutMs, self, [self, generation, displayName] {
                self->completePowerDisconnect(generation, displayName, false);
            });
            prepare(request, [self, generation, displayName](bool disconnected) {
                if (self) {
                    self->completePowerDisconnect(generation, displayName, disconnected);
                }
            });
        }, Qt::QueuedConnection);
    }));
}

void HostPowerController::completePowerDisconnect(quint64 generation, const QString& displayName, bool disconnected)
{
    if (m_RequestGeneration != generation || !m_DispatchAfterDisconnect) {
        return;
    }
    auto dispatch = std::exchange(m_DispatchAfterDisconnect, {});
    if (!disconnected) {
        const QString uuid = m_BusyHostUuid;
        finishExecution(generation, uuid, displayName, m_BusyAction, Failed,
                        QStringLiteral("未能确认本地串流已断开，未发送电源指令。"));
        return;
    }
    m_Dispatching = true;
    dispatch();
}

void HostPowerController::beginDispatchStage(quint64 generation,
                                             const HostSnapshot& snapshot,
                                             Action action,
                                             const NvApp& targetApp,
                                             bool serverBusy,
                                             std::shared_ptr<Transport> transport,
                                             CancelFlag cancelFlag)
{
    const QString displayName = snapshot.name.isEmpty() ? snapshot.uuid : snapshot.name;
    const QString actionText = actionDisplayName(action);
    QPointer<HostPowerController> self(this);

    m_WorkerPool.start(new LambdaRunnable([self, generation, snapshot, displayName, action, actionText,
                                           targetApp, serverBusy, transport = std::move(transport),
                                           cancelFlag]() mutable {
        Stage2Result stage2;
        try {
            if (cancelFlag->load()) {
                stage2.cancelled = true;
            } else {
                // 若服务端正忙于其他应用，先尝试 quitApp() 释放占用，容忍可预期的取消异常
                if (serverBusy) {
                    try {
                        transport->quitApp();
                    } catch (const std::exception& e) {
                        qInfo() << "HostPowerController: ignoring quitApp exception before power launch:"
                                << e.what();
                    }
                }

                if (cancelFlag->load()) {
                    stage2.cancelled = true;
                } else {
                    STREAM_CONFIGURATION streamConfig = buildMinimalStreamConfiguration();
                    RemoteStreamConfig remoteStreamConfig(false, 0, 0, false, 0, 0, 0);
                    QString rtspSessionUrl;

                    transport->startApp(QStringLiteral("launch"),
                                        snapshot.isNvidiaServerSoftware,
                                        targetApp.id,
                                        &streamConfig,
                                        false,
                                        false,
                                        0,
                                        false,
                                        rtspSessionUrl,
                                        -1,
                                        std::nullopt,
                                        QString(),
                                        remoteStreamConfig,
                                        HostPhysicalDisplayMode::FollowHost);

                    stage2.outcome = Succeeded;
                    stage2.message = QStringLiteral("已向设备“%1”发送%2指令。").arg(displayName, actionText);
                }
            }
        } catch (const QtNetworkReplyException& e) {
            if (cancelFlag->load() || e.getError() == QNetworkReply::OperationCanceledError) {
                stage2.cancelled = true;
            } else if (isExpectedPowerDispatchNetworkDisconnect(e.getError())) {
                // 前置 getPairedServerInfo 与 getAppList 均已连通，startApp 阶段连接中断/超时/拒绝
                // 视为指令已发出且主机可能正在执行关机/重启，不误报失败。
                stage2.outcome = DispatchedConnectionClosed;
                stage2.message = QStringLiteral("已发送%1指令，主机连接已中断，可能正在执行，请稍后刷新状态。")
                        .arg(actionText);
            } else {
                stage2.outcome = Failed;
                stage2.message = QStringLiteral("发送%1指令失败：%2").arg(actionText, e.toQString());
            }
        } catch (const GfeHttpResponseException& e) {
            stage2.outcome = Failed;
            stage2.message = QStringLiteral("主机拒绝执行%1指令：%2").arg(actionText, e.toQString());
        } catch (const std::exception& e) {
            stage2.outcome = Failed;
            stage2.message = QStringLiteral("发送%1指令时发生异常：%2")
                    .arg(actionText, QString::fromUtf8(e.what()));
        }

        if (!self) {
            return;
        }

        QMetaObject::invokeMethod(self, [self, generation, snapshot, displayName, action, cancelFlag,
                                         stage2 = std::move(stage2)]() {
            if (!self || self->m_RequestGeneration != generation) {
                return;
            }
            if (stage2.cancelled || cancelFlag->load()) {
                self->setBusyState(false);
                return;
            }
            self->finishExecution(generation, snapshot.uuid, displayName, action,
                                  stage2.outcome, stage2.message);
        }, Qt::QueuedConnection);
    }));
}

void HostPowerController::finishExecution(quint64 generation,
                                          const QString& hostUuid,
                                          const QString& hostName,
                                          Action action,
                                          ExecutionOutcome outcome,
                                          const QString& message)
{
    if (m_RequestGeneration != generation) {
        return;
    }
    setBusyState(false);
    emit executionFinished(hostUuid, hostName, action, outcome, message);
}

void HostPowerController::setBusyState(bool busy, const QString& hostUuid, Action action)
{
    if (m_Busy == busy && m_BusyHostUuid == hostUuid && m_BusyAction == action) {
        return;
    }
    if (!busy) {
        m_DispatchAfterDisconnect = {};
        m_Dispatching = false;
        m_CancelFlag.reset();
        if (m_PowerIntent) {
            PowerDisconnectIntent::finish(*m_PowerIntent);
            m_PowerIntent.reset();
        }
    }
    m_Busy = busy;
    m_BusyHostUuid = busy ? hostUuid : QString();
    m_BusyAction = action;
    emit busyChanged();
}
