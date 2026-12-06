#include "desktoplaunchbackend.h"
#include "desktoplaunchcontroller.h"
#include "backend/computermanager.h"
#include "backend/nvpairingmanager.h"
#include "streaming/session.h"

#include <QFutureWatcher>
#include <QQmlEngine>
#include <QThreadPool>
#include <QtConcurrentRun>

namespace {
using Error = DesktopLaunchController::Error;
using Failure = DesktopLaunchBackend::Failure;
using CancelFlag = std::shared_ptr<std::atomic_bool>;

Failure networkFailure(const QtNetworkReplyException& e, Error fallback)
{
    switch (e.getError()) {
    case QNetworkReply::OperationCanceledError:
        return {Error::Cancelled, e.toQString()};
    case QNetworkReply::SslHandshakeFailedError:
        return {Error::CertificateMismatch, e.toQString()};
    case QNetworkReply::TimeoutError:
        // A directory timeout is a failed fetch. Pairing has its own PIN timeout.
        return {fallback == Error::PairingFailed ? Error::TimedOut : fallback, e.toQString()};
    default:
        return {fallback, e.toQString()};
    }
}

bool sameConnection(const NvComputer& a, const NvComputer& b)
{
    return a.instanceId() == b.instanceId() && a.activeAddress == b.activeAddress &&
            a.activeHttpsPort == b.activeHttpsPort && a.serverCert == b.serverCert;
}

class MoonlightDesktopLaunchBackend final : public DesktopLaunchBackend
{
public:
    explicit MoonlightDesktopLaunchBackend(ComputerManager* manager) : m_Manager(manager)
    {
        connect(manager, &ComputerManager::computerStateChanged, this, [this] { emit hostsChanged(); });
        connect(manager, &ComputerManager::hostRemovalStarted, this, &DesktopLaunchBackend::hostsChanged,
                Qt::QueuedConnection);
        m_PairPool.setMaxThreadCount(1);
    }

    ~MoonlightDesktopLaunchBackend() override
    {
        cancelWork();
        setDiscovering(false);
    }

    std::optional<Host> host(const QString& uuid) override
    {
        std::optional<Host> result;
        if (m_Manager) {
            m_Manager->visitDesktopHost(uuid, [&](NvComputer& computer) {
                QReadLocker lock(&computer.lock);
                Host::Availability availability = Host::Unknown;
                if (computer.state == NvComputer::CS_ONLINE) {
                    availability = Host::Online;
                } else if (computer.state == NvComputer::CS_OFFLINE) {
                    availability = Host::Offline;
                }
                result = Host{availability, computer.instanceId(),
                              computer.pairState == NvComputer::PS_PAIRED && !computer.serverCert.isNull(),
                              computer.isSupportedServerVersion, !computer.macAddress.isEmpty()};
            });
        }
        return result;
    }

    void setDiscovering(bool active) override
    {
        if (active == m_Discovering || !m_Manager) {
            return;
        }
        m_Discovering = active;
        if (active) {
            m_Manager->startPolling();
        } else {
            m_Manager->stopPollingAsync();
        }
    }

    QString generatePin() override { return m_Manager->generatePinString(); }

    void pair(const QString& uuid, quint64 instance, const QString& pin,
              std::function<void(Failure)> completed) override
    {
        const auto computer = snapshot(uuid, instance);
        if (!computer || computer->activeAddress.isNull() || !computer->activeHttpsPort) {
            completed({Error::HostChanged, tr("The selected host address is no longer available.")});
            return;
        }
        struct Result {
            Failure failure;
            std::optional<QSslCertificate> certificate;
            QString pairName;
        };
        const auto cancel = startWork();
        auto future = QtConcurrent::run(&m_PairPool, [computer, pin, cancel]() -> Result {
            try {
                NvHTTP http(computer.get());
                http.setCancelFlag(cancel);
                const auto info = http.getServerInfo(NvHTTP::NVLL_ERROR);
                if (NvHTTP::getXmlString(info, "uniqueid") != computer->uuid) {
                    return {{Error::HostChanged, tr("The host at this address has a different UUID.")}, {}, {}};
                }
                NvPairingManager pairing(computer.get());
                auto certificate = computer->serverCert;
                NvPairingManager::DesktopRequest request{120000, cancel, {}};
                switch (pairing.pair(NvHTTP::getXmlString(info, "appversion"), pin, certificate, &request)) {
                case NvPairingManager::PAIRED:
                    return {{}, certificate, request.pairName};
                case NvPairingManager::CERTIFICATE_MISMATCH:
                    return {{Error::CertificateMismatch, tr("The host certificate did not match.")}, {}, {}};
                case NvPairingManager::PIN_WRONG:
                    return {{Error::PairingFailed, tr("The host PIN did not match.")}, {}, {}};
                case NvPairingManager::ALREADY_IN_PROGRESS:
                    return {{Error::PairingFailed, tr("Another pairing attempt is in progress.")}, {}, {}};
                case NvPairingManager::FAILED:
                    break;
                }
                return {{Error::PairingFailed, tr("Pairing failed.")}, {}, {}};
            } catch (const QtNetworkReplyException& e) {
                return {networkFailure(e, Error::PairingFailed), {}, {}};
            } catch (const std::exception& e) {
                return {{Error::PairingFailed, QString::fromUtf8(e.what())}, {}, {}};
            }
        });
        watch(std::move(future), cancel, [this, computer, completed = std::move(completed)](Result result) {
            if (result.failure.error == Error::None && (!m_Manager || !result.certificate ||
                    !m_Manager->saveDesktopPairing(*computer, *result.certificate, result.pairName))) {
                completed({Error::HostChanged, tr("The selected host changed during pairing.")});
                return;
            }
            completed(result.failure);
        });
    }

    void fetch(const QString& uuid, quint64 instance, std::function<void(Catalogue)> completed) override
    {
        const auto computer = snapshot(uuid, instance);
        if (!computer || computer->activeAddress.isNull() || !computer->activeHttpsPort || computer->serverCert.isNull()) {
            completed({{Error::HostChanged, tr("The selected host no longer has a paired address.")}, {}});
            return;
        }
        const auto cancel = startWork();
        auto future = QtConcurrent::run([computer, cancel]() -> Catalogue {
            try {
                NvHTTP http(computer.get());
                http.setCancelFlag(cancel);
                const auto apps = http.getAppList(true);
                const auto info = http.getPairedServerInfo(NvHTTP::NVLL_ERROR, 5000);
                if (NvHTTP::getXmlString(info, "uniqueid") != computer->uuid ||
                        NvHTTP::getXmlString(info, "PairStatus") != "1") {
                    return {{Error::HostChanged, tr("The selected host's paired identity changed.")}, {}};
                }
                if (NvHTTP::getXmlString(info, "state").isEmpty()) {
                    return {{Error::FetchFailed, tr("The host did not report its streaming status.")}, {}};
                }
                return {{}, apps, NvHTTP::isServerBusy(info), NvHTTP::getCurrentGame(info)};
            } catch (const QtNetworkReplyException& e) {
                return {networkFailure(e, Error::FetchFailed), {}};
            } catch (const std::exception& e) {
                return {{Error::FetchFailed, QString::fromUtf8(e.what())}, {}};
            }
        });
        watch(std::move(future), cancel, [this, computer, completed = std::move(completed)](Catalogue result) {
            const auto current = snapshot(computer->uuid, computer->instanceId());
            if (!current || !sameConnection(*current, *computer)) {
                completed({{Error::HostChanged, tr("The selected host changed during refresh.")}, {}});
                return;
            }
            if (result.failure.error == Error::None) {
                m_CatalogueHost = computer;
            }
            completed(std::move(result));
        });
    }

    void cancelWork() override
    {
        if (m_Cancelled) {
            m_Cancelled->store(true);
            m_Cancelled.reset();
        }
        m_CatalogueHost.reset();
    }

    QString localSessionHostUuid() override
    {
        const auto* session = Session::startingOrActiveSession();
        return session ? session->hostUuid() : QString();
    }

    QObject* localSessionForPower(const QString& uuid) override
    {
        auto* session = Session::startingOrActiveSession();
        return session && session->hostUuid() == uuid ? session : nullptr;
    }

    void foregroundSession(const QString& uuid) override
    {
        auto* session = Session::startingOrActiveSession();
        if (session && session->hostUuid() == uuid) {
            session->raiseStreamingWindow();
        }
    }

    void disconnectSession(const QString& uuid) override
    {
        auto* session = Session::startingOrActiveSession();
        if (session && session->hostUuid() == uuid) {
            session->requestDisconnect();
        }
    }

    QObject* createSession(const QString& uuid, quint64 instance, const NvApp& app,
                           const QString& displayName, std::optional<bool> useVdd, int runningAppId) override
    {
        const auto intent = PowerDisconnectIntent::state(uuid);
        if (intent.blocked) {
            return nullptr;
        }
        const auto current = snapshot(uuid, instance);
        if (!current || current->state != NvComputer::CS_ONLINE || !m_CatalogueHost ||
                !sameConnection(*current, *m_CatalogueHost)) {
            return nullptr;
        }
        auto computer = std::make_unique<NvComputer>(*current);
        computer->currentGameId = runningAppId;
        auto revalidateHost = [manager = m_Manager, generation = intent.generation](NvComputer& snapshot) {
            bool valid = false;
            if (manager && PowerDisconnectIntent::allowsAutomaticConnection(snapshot.uuid, generation)) {
                manager->visitDesktopHost(snapshot.uuid, [&](NvComputer& live) {
                    QReadLocker lock(&live.lock);
                    if (live.state == NvComputer::CS_ONLINE && live.isSupportedServerVersion &&
                            sameConnection(live, snapshot)) {
                        snapshot.physicalDisplayMode = live.physicalDisplayMode;
                        valid = true;
                    }
                });
            }
            return valid;
        };
        auto* session = Session::createDesktopSession(std::move(computer), app, displayName, useVdd,
                                                      std::move(revalidateHost));
        QQmlEngine::setObjectOwnership(session, QQmlEngine::CppOwnership);
        connect(session, &Session::initializing, this, [this, session] { emit sessionInitializing(session); });
        connect(session, &Session::connectionStarted, this, [this, session] { emit sessionConnected(session); });
        connect(session, &Session::desktopHostBusy, this, [this, session](const QString& detail) {
            emit sessionHostBusy(session, detail);
        });
        const auto ended = [this, session] { emit sessionEnded(session); };
        connect(session, &Session::initializationFailed, this, ended, Qt::QueuedConnection);
        connect(session, &Session::readyForDeletion, this, ended, Qt::QueuedConnection);
        return session;
    }

    void invalidatePreparedSession(QObject* session) override
    {
        static_cast<Session*>(session)->invalidatePreparedDesktopLaunch();
    }

private:
    std::shared_ptr<NvComputer> snapshot(const QString& uuid, quint64 instance)
    {
        std::shared_ptr<NvComputer> result;
        if (m_Manager) {
            m_Manager->visitDesktopHost(uuid, [&](NvComputer& computer) {
                QReadLocker lock(&computer.lock);
                if (computer.instanceId() == instance) {
                    result = std::make_shared<NvComputer>(computer);
                }
            });
        }
        return result;
    }

    CancelFlag startWork()
    {
        cancelWork();
        m_Cancelled = std::make_shared<std::atomic_bool>(false);
        return m_Cancelled;
    }

    template<typename Result, typename Completed>
    void watch(QFuture<Result> future, const CancelFlag& cancel, Completed completed)
    {
        auto* watcher = new QFutureWatcher<Result>(this);
        connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, cancel, completed] {
            watcher->deleteLater();
            if (!cancel->load()) {
                m_Cancelled.reset();
                completed(watcher->result());
            }
        });
        watcher->setFuture(future);
    }

    QPointer<ComputerManager> m_Manager;
    QThreadPool m_PairPool;
    CancelFlag m_Cancelled;
    std::shared_ptr<NvComputer> m_CatalogueHost;
    bool m_Discovering = false;
};
}

DesktopLaunchController* createDesktopLaunchController(ComputerManager* manager, QObject* parent)
{
    auto* settings = new QSettings;
    auto* backend = new MoonlightDesktopLaunchBackend(manager);
    auto* controller = new DesktopLaunchController(backend, settings, parent);
    backend->setParent(controller);
    settings->setParent(controller);
    return controller;
}
