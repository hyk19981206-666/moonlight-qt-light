#pragma once

#include "backend/hostphysicaldisplaymode.h"
#include "backend/nvaddress.h"
#include "backend/powercommandresolver.h"
#include "backend/remotecomputer.h"
#include "powerdisconnectintent.h"

#include <Limelight.h>

#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QSslCertificate>
#include <QThreadPool>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class ComputerManager;

class HostPowerController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ isBusy NOTIFY busyChanged)
    Q_PROPERTY(QString busyHostUuid READ busyHostUuid NOTIFY busyChanged)
    Q_PROPERTY(Action busyAction READ busyAction NOTIFY busyChanged)

public:
    enum Action {
        Restart = 0,
        Shutdown = 1
    };
    Q_ENUM(Action)

    enum ExecutionOutcome {
        Succeeded = 0,
        DispatchedConnectionClosed = 1,
        SetupRequired = 2,
        Failed = 3
    };
    Q_ENUM(ExecutionOutcome)

    enum SetupReason {
        ReasonNone = 0,
        NotConfigured = 1,
        Ambiguous = 2,
        InvalidBinding = 3
    };
    Q_ENUM(SetupReason)

    struct HostSnapshot {
        QString uuid;
        QString name;
        bool online = false;
        bool paired = false;
        bool supported = true;
        bool isNvidiaServerSoftware = false;
        NvAddress activeAddress;
        uint16_t activeHttpsPort = 0;
        QSslCertificate serverCert;
    };

    class Transport
    {
    public:
        virtual ~Transport() = default;

        virtual QString getPairedServerInfo(int timeoutMs) = 0;
        virtual QVector<NvApp> getAppList(bool requireComplete) = 0;
        virtual void quitApp() = 0;
        virtual void startApp(const QString& verb,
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
                              HostPhysicalDisplayMode physicalDisplayMode) = 0;
    };

    using CancelFlag = std::shared_ptr<std::atomic_bool>;
    using TransportFactory = std::function<std::unique_ptr<Transport>(const HostSnapshot&, const CancelFlag&)>;
    using HostSnapshotProvider = std::function<std::optional<HostSnapshot>(const QString& hostUuid)>;
    using ActiveSessionHostProvider = std::function<QString()>;
    using DisconnectLocalSessionCallback = std::function<void(const QString& hostUuid)>;
    using PreparePowerDisconnectCallback =
            std::function<void(const PowerDisconnectIntent::DisconnectRequest&, PowerDisconnectIntent::Completion)>;

    // 生产构造函数：默认通过 ComputerManager::visitDesktopHost() 抓取快照，并使用真实 NvHTTP 传输。
    explicit HostPowerController(ComputerManager* manager,
                                 QSettings* settings = nullptr,
                                 QObject* parent = nullptr);

    // 注入构造函数默认模拟本地空闲。带会话的测试需注入断开确认回调。
    explicit HostPowerController(QSettings* settings,
                                 TransportFactory transportFactory,
                                 HostSnapshotProvider snapshotProvider,
                                 QObject* parent = nullptr);

    ~HostPowerController() override;

    bool isBusy() const { return m_Busy; }
    QString busyHostUuid() const { return m_BusyHostUuid; }
    Action busyAction() const { return m_BusyAction; }

    void setTransportFactory(TransportFactory transportFactory);
    void setHostSnapshotProvider(HostSnapshotProvider snapshotProvider);
    // Source compatibility until RC4-06 replaces the legacy main.cpp wiring.
    // A fire-and-forget disconnect cannot authorize a power dispatch.
    void setActiveSessionHostProvider(ActiveSessionHostProvider) {}
    void setDisconnectLocalSessionCallback(DisconnectLocalSessionCallback) {}
    void setPreparePowerDisconnectCallback(PreparePowerDisconnectCallback callback, int timeoutMs = 15000);

    Q_INVOKABLE void executePowerAction(const QString& hostUuid, Action action);
    Q_INVOKABLE void restartHost(const QString& hostUuid);
    Q_INVOKABLE void shutdownHost(const QString& hostUuid);

    Q_INVOKABLE bool bindPowerAppAndRetry(const QString& hostUuid, Action action,
                                          int appId, const QString& appName);
    Q_INVOKABLE bool savePowerAppBinding(const QString& hostUuid, Action action,
                                         int appId, const QString& appName);
    Q_INVOKABLE QVariantMap getSavedPowerAppBinding(const QString& hostUuid, Action action) const;
    Q_INVOKABLE bool clearPowerAppBinding(const QString& hostUuid, Action action);
    Q_INVOKABLE void cancelCurrent();

    Q_INVOKABLE QString recommendedCommand(Action action) const;
    Q_INVOKABLE QString actionDisplayName(Action action) const;

    static STREAM_CONFIGURATION buildMinimalStreamConfiguration();
    static PowerCommandResolver::PowerAction toResolverAction(Action action);

signals:
    void busyChanged();
    void bindingSaved(const QString& hostUuid, HostPowerController::Action action,
                      int appId, const QString& appName);
    void setupGuideRequired(const QString& hostUuid,
                            const QString& hostName,
                            HostPowerController::Action action,
                            HostPowerController::SetupReason reason,
                            const QString& message,
                            const QVariantList& candidateApps,
                            const QString& recommendedCommand);
    void executionFinished(const QString& hostUuid,
                           const QString& hostName,
                           HostPowerController::Action action,
                           HostPowerController::ExecutionOutcome outcome,
                           const QString& message);

private:
    struct Stage1Result {
        bool cancelled = false;
        bool protocolFailed = false;
        QString errorMessage;
        bool serverBusy = false;
        PowerCommandResolver::Result resolveResult;
        std::shared_ptr<Transport> transport;
    };

    struct Stage2Result {
        bool cancelled = false;
        ExecutionOutcome outcome = Failed;
        QString message;
    };

    void beginDispatchStage(quint64 generation,
                            const HostSnapshot& snapshot,
                            Action action,
                            const NvApp& targetApp,
                            bool serverBusy,
                            std::shared_ptr<Transport> transport,
                            CancelFlag cancelFlag);
    void completePowerDisconnect(quint64 generation, const QString& displayName, bool disconnected);

    void finishExecution(quint64 generation,
                         const QString& hostUuid,
                         const QString& hostName,
                         Action action,
                         ExecutionOutcome outcome,
                         const QString& message);

    void setBusyState(bool busy, const QString& hostUuid = {}, Action action = Restart);

    std::optional<HostSnapshot> captureHostSnapshot(const QString& hostUuid) const;

    QPointer<ComputerManager> m_Manager;
    QSettings* m_Settings = nullptr;
    TransportFactory m_TransportFactory;
    HostSnapshotProvider m_SnapshotProvider;
    PreparePowerDisconnectCallback m_PreparePowerDisconnect;
    int m_DisconnectTimeoutMs = 15000;
    std::optional<PowerDisconnectIntent::DisconnectRequest> m_PowerIntent;
    std::function<void()> m_DispatchAfterDisconnect;
    bool m_Dispatching = false;

    QThreadPool m_WorkerPool;
    CancelFlag m_CancelFlag;
    quint64 m_RequestGeneration = 0;
    bool m_Busy = false;
    QString m_BusyHostUuid;
    Action m_BusyAction = Restart;
};
