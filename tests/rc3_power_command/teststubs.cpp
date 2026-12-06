#include "teststubs.h"

#include "backend/computermanager.h"
#include "backend/nvhttp.h"

#include <QMutex>
#include <QMutexLocker>
#include <utility>

namespace {

QMutex s_StubMutex;
QMap<QString, NvComputer> s_Hosts;
QStringList s_VisitedUuids;
std::atomic<quint64> s_NextInstanceId{1};

} // namespace

namespace PowerTestStubs {

void reset()
{
    QMutexLocker locker(&s_StubMutex);
    s_Hosts.clear();
    s_VisitedUuids.clear();
}

void registerDesktopHost(const QString& uuid, const NvComputer& computer)
{
    QMutexLocker locker(&s_StubMutex);
    s_Hosts.insert(uuid, computer);
}

QStringList visitedUuids()
{
    QMutexLocker locker(&s_StubMutex);
    return s_VisitedUuids;
}

std::optional<DesktopBackend::Host> DesktopBackend::host(const QString& uuid)
{
    const auto it = online.constFind(uuid);
    if (it == online.cend()) {
        return std::nullopt;
    }
    return Host{*it ? Host::Online : Host::Offline, 1, true, true, false};
}

void DesktopBackend::pair(const QString&, quint64, const QString&, std::function<void(Failure)>)
{
    qFatal("The desktop power regression should only use paired mock hosts");
}

void DesktopBackend::fetch(const QString&, quint64, std::function<void(Catalogue)> completed)
{
    if (deferFetch) {
        fetchReply = std::move(completed);
        return;
    }
    NvApp desktop;
    desktop.id = 1;
    desktop.name = QStringLiteral("Desktop");
    completed({{}, {desktop}, resumeOnNextLaunch, resumeOnNextLaunch ? desktop.id : 0});
}

QString DesktopBackend::localSessionHostUuid()
{
    return session && initialized ? sessionHost : QString();
}

QObject* DesktopBackend::localSessionForPower(const QString& uuid)
{
    return localSessionHostUuid() == uuid ? session.data() : nullptr;
}

QObject* DesktopBackend::createSession(const QString& uuid, quint64, const NvApp&, const QString&,
                                      std::optional<bool>, int runningAppId)
{
    ++counts[uuid].sessions;
    session = new QObject;
    sessionHost = uuid;
    m_SessionGeneration = PowerDisconnectIntent::state(uuid).generation;
    m_Resume = runningAppId != 0;
    initialized = false;
    return session;
}

void DesktopBackend::invalidatePreparedSession(QObject* prepared)
{
    if (session == prepared) {
        session.clear();
        sessionHost.clear();
    }
}

void DesktopBackend::setOnline(const QString& uuid, bool available)
{
    online.insert(uuid, available);
    emit hostsChanged();
}

void DesktopBackend::initializeSession()
{
    initialized = true;
    emit sessionInitializing(session);
}

void DesktopBackend::startSession()
{
    if (session && PowerDisconnectIntent::allowsAutomaticConnection(sessionHost, m_SessionGeneration)) {
        startProtocol(sessionHost, m_Resume);
        emit sessionConnected(session);
    }
}

void DesktopBackend::requestPowerDisconnect(QObject* target, const PowerDisconnectIntent::DisconnectRequest& request,
                                            PowerDisconnectIntent::Completion completion)
{
    if (target != session || request.hostUuid != sessionHost) {
        qFatal("Power disconnect targeted the wrong mock session");
    }
    disconnectRequests.append(request);
    if (!disconnecting) {
        ++teardownStarts;
        disconnecting = true;
    }
    m_DisconnectCompletion = std::move(completion);
}

void DesktopBackend::finishDisconnect()
{
    const auto ended = session;
    session.clear();
    sessionHost.clear();
    disconnecting = false;
    initialized = false;
    if (ended) {
        emit sessionEnded(ended);
    }
    if (auto completion = std::exchange(m_DisconnectCompletion, {})) {
        completion(true);
    }
}

void DesktopBackend::retryInterruptedSession(qint64 elapsedMs, const QString& uuid, quint64 generation)
{
    // Virtual clock stands in for the Session-owned 60 second retry window.
    if (elapsedMs < 60000 && online.value(uuid) &&
            PowerDisconnectIntent::allowsAutomaticConnection(uuid, generation)) {
        startProtocol(uuid, true);
    }
}

void DesktopBackend::startProtocol(const QString& uuid, bool resume)
{
    auto& traffic = counts[uuid];
    if (resume) {
        ++traffic.resumes;
    } else {
        ++traffic.launches;
    }
    ++traffic.rtsp;
    ++traffic.liStartConnection;
}

} // namespace PowerTestStubs

quint64 NvComputer::nextInstanceId()
{
    return s_NextInstanceId.fetch_add(1, std::memory_order_relaxed);
}

// 仅用于链接默认 NvHttpPowerTransport 与 ComputerManager::visitDesktopHost 符号。
// 测试全部注入 Mock Transport，严禁触碰真实网络或真实主机！
NvHTTP::NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert,
               bool useTrueUid, QNetworkAccessManager* nam, QString uuid)
    : QObject(nullptr),
      m_Address(std::move(address)),
      m_Nam(nam),
      m_ServerCert(std::move(serverCert)),
      m_UseTrueUid(useTrueUid),
      m_Uuid(std::move(uuid))
{
    Q_UNUSED(httpsPort);
    qFatal("rc3_power_command must never construct real NvHTTP transport!");
}

QString NvHTTP::getPairedServerInfo(NvLogLevel, int)
{
    qFatal("rc3_power_command must never call real NvHTTP::getPairedServerInfo!");
    return {};
}

QVector<NvApp> NvHTTP::getAppList(bool)
{
    qFatal("rc3_power_command must never call real NvHTTP::getAppList!");
    return {};
}

void NvHTTP::quitApp()
{
    qFatal("rc3_power_command must never call real NvHTTP::quitApp!");
}

void NvHTTP::startApp(QString, bool, int, PSTREAM_CONFIGURATION, bool, bool, int, bool,
                      QString&, int, const std::optional<bool>&, const QString&,
                      RemoteStreamConfig&, HostPhysicalDisplayMode)
{
    qFatal("rc3_power_command must never call real NvHTTP::startApp!");
}

ComputerManager::ComputerManager(StreamingPreferences* prefs)
    : QObject(nullptr),
      m_Prefs(prefs),
      m_PollingRef(0),
      m_MdnsBrowser(nullptr),
      m_DelayedFlushThread(nullptr),
      m_NeedsDelayedFlush(false)
{
}

ComputerManager::~ComputerManager() = default;

bool ComputerManager::visitDesktopHost(const QString& uuid, const std::function<void(NvComputer&)>& visitor)
{
    QMutexLocker locker(&s_StubMutex);
    s_VisitedUuids.append(uuid);
    auto it = s_Hosts.find(uuid);
    if (it == s_Hosts.end()) {
        return false;
    }
    visitor(it.value());
    return true;
}

void ComputerManager::startPolling() {}
void ComputerManager::stopPollingAsync() {}
void ComputerManager::addNewHostManually(QString) {}
void ComputerManager::handleAboutToQuit() {}
void ComputerManager::handleComputerStateChanged(NvComputer*) {}
void ComputerManager::handleMdnsServiceResolved(MdnsPendingComputer*, QVector<QHostAddress>&) {}

void DelayedFlushThread::run() {}

CompatFetcher::CompatFetcher(QObject* parent) : QObject(parent), m_Nam(nullptr) {}
void CompatFetcher::handleCompatInfoFetched(QNetworkReply*) {}
