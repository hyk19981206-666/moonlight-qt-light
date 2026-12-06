#include "computermanager.h"
#include "boxartmanager.h"
#include "nvcomputer.h"
#include "nvhttp.h"
#include "nvpairingmanager.h"

#include <Limelight.h>
#include <QtEndian>

#include <QThread>
#include <QThreadPool>
#include <QCoreApplication>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <algorithm>
#include <memory>

#define SER_HOSTS "hosts"
#define SER_HOSTS_BACKUP "hostsbackup"
#define SER_HOSTS_BACKUP_ALIAS "hosts_backup"

QHostAddress LocalHostAddresses::normalize(QHostAddress address)
{
    // Qt's tolerant conversions also accept IPv4-compatible IPv6. Only
    // ::ffff/96 maps to the same endpoint as a native IPv4 literal.
    if (address.protocol() == QAbstractSocket::IPv6Protocol) {
        const auto bytes = address.toIPv6Address();
        if (std::all_of(bytes.c, bytes.c + 10, [](quint8 byte) { return byte == 0; }) &&
                bytes[10] == 0xff && bytes[11] == 0xff) {
            return QHostAddress(address.toIPv4Address());
        }
    }
    return address;
}

QString LocalHostAddresses::key(QHostAddress address) const
{
    address = normalize(address);
    if (address.protocol() == QAbstractSocket::IPv6Protocol &&
            address.isInSubnet(QHostAddress(QStringLiteral("fe80::")), 10)) {
        const QString scope = address.scopeId();
        if (scope.isEmpty()) {
            return {};
        }
        bool numeric;
        const uint index = scope.toUInt(&numeric);
        address.setScopeId(numeric ? QString::number(index) : m_Scopes.value(scope, scope));
    }
    else {
        address.setScopeId({});
    }
    return address.toString();
}

void LocalHostAddresses::add(QHostAddress address, int interfaceIndex, const QString& interfaceName, const QByteArray& mac)
{
    address = normalize(address);
    if (address.isNull() || address.isMulticast() || address == QHostAddress::AnyIPv4 ||
            address == QHostAddress::AnyIPv6 || address == QHostAddress::Broadcast) {
        return;
    }
    const QString scope = QString::number(interfaceIndex);
    m_Scopes.insert(interfaceName, scope);
    if (!address.scopeId().isEmpty()) {
        m_Scopes.insert(address.scopeId(), scope);
    }
    address.setScopeId(scope);
    const QString addressKey = key(address);
    m_Addresses.insert(addressKey);
    if (mac.size() == 6 && mac != QByteArray(6, '\0')) {
        m_AdapterMacs.insert(addressKey, mac);
    }
}

LocalHostAddresses LocalHostAddresses::snapshot()
{
    LocalHostAddresses result;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        if (!iface.flags().testFlag(QNetworkInterface::IsUp)) {
            continue;
        }
        const auto mac = QByteArray::fromHex(iface.hardwareAddress().toLatin1());
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip() != entry.broadcast()) {
                result.add(entry.ip(), iface.index(), iface.name(), mac);
            }
        }
    }
    return result;
}

bool LocalHostAddresses::matchesAdapter(const QString& address, const QByteArray& mac) const
{
    return !address.isEmpty() && !mac.isEmpty() && m_AdapterMacs.contains(key(QHostAddress(address)), mac);
}

bool LocalHostAddresses::contains(const QString& address) const
{
    const QHostAddress ip = normalize(QHostAddress(address));
    return address.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0 ||
            address.compare(QStringLiteral("localhost."), Qt::CaseInsensitive) == 0 ||
            ip.isLoopback() ||
            (ip.protocol() == QAbstractSocket::IPv4Protocol && (ip.toIPv4Address() >> 24) == 127) ||
            (!ip.isNull() && m_Addresses.contains(key(ip)));
}

static QVector<NvAddress> resolveEndpoints(const NvAddress& address)
{
    const QHostAddress literal(address.address());
    const auto addresses = literal.isNull() ? QHostInfo::fromName(address.address()).addresses() :
                                             QList<QHostAddress>{literal};
    QVector<NvAddress> endpoints;
    for (const auto& ip : addresses) {
        if (ip.isInSubnet(QHostAddress(QStringLiteral("fe80::")), 10) && ip.scopeId().isEmpty()) {
            continue;
        }
        const NvAddress endpoint(LocalHostAddresses::normalize(ip), address.port());
        if (!endpoints.contains(endpoint)) {
            endpoints.append(endpoint);
        }
    }
    return endpoints;
}

class PcMonitorThread : public QThread
{
    Q_OBJECT

#define TRIES_BEFORE_OFFLINING 2
#define POLLS_PER_APPLIST_FETCH 10

public:
    PcMonitorThread(ComputerManager* manager, NvComputer* computer)
        : m_Manager(manager), m_Computer(computer)
    {
        setObjectName("Polling thread for " + computer->name);
    }

private:
    bool tryPollComputer(QNetworkAccessManager* nam, const NvAddress& address, bool direct, bool& changed)
    {
        QReadLocker lock(&m_Computer->lock);
        NvHTTP http(address, 0, m_Computer->serverCert, !m_Computer->isNvidiaServerSoftware, nam, m_Computer->uuid);
        lock.unlock();

        QString serverInfo;
        try {
            serverInfo = http.getServerInfo(NvHTTP::NvLogLevel::NVLL_NONE, true);
        } catch (...) {
            return false;
        }

        NvComputer newState(http, serverInfo);

        // Ensure the machine that responded is the one we intended to contact
        if (m_Computer->uuid != newState.uuid) {
            qInfo() << "Found unexpected PC" << newState.name << "looking for" << m_Computer->name;
            return false;
        }

        return m_Manager->acceptPoll(m_Computer->uuid, m_Computer->instanceId(), newState,
                                     direct && !newState.isWanAddress(address.address()), changed);
    }

    bool updateAppList(QNetworkAccessManager* nam, bool& changed)
    {
        QReadLocker readLock(&m_Computer->lock);
        NvHTTP http(m_Computer, nam);
        readLock.unlock();

        QVector<NvApp> appList;

        try {
            appList = http.getAppList();
            if (appList.isEmpty()) {
                return false;
            }
        } catch (...) {
            return false;
        }

        QWriteLocker lock(&m_Computer->lock);
        changed = m_Computer->updateAppList(appList);
        return true;
    }

    void run() override
    {
        // Reduce the power and performance impact of our
        // computer status polling while it's running.
        setPriority(QThread::LowPriority);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        setServiceLevel(QThread::QualityOfService::Eco);
#endif

        // Share the QNetworkAccessManager to conserve resources when polling.
        // Each instance creates a worker thread, so sharing them ensures that
        // we are not spamming a new thread for every single polling attempt.
        //
        // Since QThread inherit the priority of the current thread, this also
        // ensures that the NAM's worker thread will inherit our lower priority.
        QNetworkAccessManager nam;

        // Always fetch the applist the first time
        int pollsSinceLastAppListFetch = POLLS_PER_APPLIST_FETCH;
        while (!isInterruptionRequested()) {
            bool stateChanged = false;
            bool online = false;
            bool wasOnline = m_Computer->state == NvComputer::CS_ONLINE;
            for (int i = 0; i < (wasOnline ? TRIES_BEFORE_OFFLINING : 1) && !online; i++) {
                for (const auto& address : m_Computer->uniqueAddresses()) {
                    if (isInterruptionRequested()) {
                        return;
                    }

                    const auto local = m_Manager->m_AddressSource();
                    for (const auto& endpoint : resolveEndpoints(address)) {
                        if (isInterruptionRequested()) {
                            return;
                        }
                        bool direct;
                        bool verifyLegacyIdentity;
                        {
                            QReadLocker lock(&m_Computer->lock);
                            direct = !m_Computer->isWanAddress(address.address()) &&
                                    !m_Computer->isWanAddress(endpoint.address());
                            // LocalIP in old configurations lacked provenance. A
                            // read-only serverinfo request must confirm the stored UUID
                            // before that route can identify an IPv4-only self host.
                            verifyLegacyIdentity = direct && address.address() == m_Computer->m_LegacyLocalAddress;
                        }
                        if ((!local.contains(endpoint.address()) || verifyLegacyIdentity) &&
                                tryPollComputer(&nam, endpoint, direct, stateChanged)) {
                            if (!wasOnline) {
                                qInfo() << m_Computer->name << "is now online at" << endpoint.toString();
                            }
                            online = true;
                            break;
                        }
                    }
                    if (online) {
                        break;
                    }
                }
            }

            if (isInterruptionRequested()) {
                return;
            }
            if (!online) {
                QWriteLocker lock(&m_Computer->lock);
                if (m_Computer->state != NvComputer::CS_OFFLINE) {
                    qInfo() << m_Computer->name << "is now offline";
                    m_Computer->state = NvComputer::CS_OFFLINE;
                    stateChanged = true;
                }
            }

            // Grab the applist if it's empty or it's been long enough that we need to refresh
            pollsSinceLastAppListFetch++;
            if (m_Computer->state == NvComputer::CS_ONLINE &&
                    m_Computer->pairState == NvComputer::PS_PAIRED &&
                    (m_Computer->appList.isEmpty() || pollsSinceLastAppListFetch >= POLLS_PER_APPLIST_FETCH)) {
                // Notify prior to the app list poll since it may take a while, and we don't
                // want to delay onlining of a machine, especially if we already have a cached list.
                if (stateChanged) {
                    emit computerStateChanged(m_Computer->uuid, m_Computer->instanceId());
                    stateChanged = false;
                }

                if (updateAppList(&nam, stateChanged)) {
                    pollsSinceLastAppListFetch = 0;
                }
            }

            if (stateChanged) {
                // Tell anyone listening that we've changed state
                emit computerStateChanged(m_Computer->uuid, m_Computer->instanceId());
            }

            // Wait a bit to poll again, but do it in 100 ms chunks
            // so we can be interrupted reasonably quickly.
            // FIXME: QWaitCondition would be better.
            for (int i = 0; i < 30 && !isInterruptionRequested(); i++) {
                QThread::msleep(100);
            }
        }
    }

signals:
   void computerStateChanged(const QString& uuid, quint64 instance);

private:
    ComputerManager* m_Manager;
    NvComputer* m_Computer;
};

ComputerManager::ComputerManager(StreamingPreferences* prefs)
    : ComputerManager(prefs, &LocalHostAddresses::snapshot)
{
}

ComputerManager::ComputerManager(StreamingPreferences* prefs,
                                 std::function<LocalHostAddresses()> addressSource)
    : m_Prefs(prefs),
      m_AddressSource(std::move(addressSource)),
      m_PollingRef(0),
      m_MdnsBrowser(nullptr),
      m_CompatFetcher(nullptr),
      m_NeedsDelayedFlush(false)
{
    QSettings settings;

    // If there's a hosts backup copy, we must have failed to commit
    // a previous update before exiting. Restore the backup now.
    int hosts = settings.beginReadArray(SER_HOSTS_BACKUP);
    if (hosts == 0) {
        settings.endArray();
        hosts = settings.beginReadArray(SER_HOSTS_BACKUP_ALIAS);
    }
    if (hosts == 0) {
        // If there's no host backup, read from the primary location.
        settings.endArray();
        hosts = settings.beginReadArray(SER_HOSTS);
    }

    // Inflate our hosts from QSettings
    for (int i = 0; i < hosts; i++) {
        settings.setArrayIndex(i);
        NvComputer* computer = new NvComputer(settings);
        delete m_KnownHosts.take(computer->uuid);
        m_KnownHosts.insert(computer->uuid, computer);
        m_LastSerializedHosts[computer->uuid] = *computer;
    }
    settings.endArray();

    // The crash-recovery array may omit cached apps. Restore them from the
    // primary table only for matching UUIDs, leaving the backup credentials authoritative.
    const int primaryHosts = settings.beginReadArray(SER_HOSTS);
    for (int i = 0; i < primaryHosts; i++) {
        settings.setArrayIndex(i);
        auto* host = m_KnownHosts.value(settings.value(QStringLiteral("uuid")).toString());
        if (host && host->appList.isEmpty()) {
            const NvComputer primary(settings);
            host->appList = primary.appList;
            m_LastSerializedHosts[host->uuid] = *host;
        }
    }
    settings.endArray();

    // Fetch latest compatibility data asynchronously
    m_CompatFetcher.start();

    // Start the delayed flush thread to handle saveHosts() calls
    m_DelayedFlushThread = new DelayedFlushThread(this);
    m_DelayedFlushThread->start();

    refreshLocalAddresses();
    {
        QWriteLocker lock(&m_Lock);
        rebuildVisibleHosts();
    }
    connect(&m_LocalAddressRefresh, &QTimer::timeout, this, &ComputerManager::refreshLocalAddresses);
    m_LocalAddressRefresh.start(2000);

    // To quit in a timely manner, we must block additional requests
    // after we receive the aboutToQuit() signal. This is necessary
    // because NvHTTP uses aboutToQuit() to abort requests in progress
    // while quitting, however this is a one time signal - additional
    // requests would not be aborted and block termination.
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &ComputerManager::handleAboutToQuit);
}

ComputerManager::~ComputerManager()
{
    m_LocalAddressRefresh.stop();
    handleAboutToQuit();
    m_HostTasks.waitForDone();
    // Polling replies acquire m_Lock to validate the current UUID.
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        delete entry;
    }
    m_PollEntries.clear();

    // Stop the delayed flush thread before acquiring the lock in write mode
    // to avoid deadlocking with a flush that needs the lock in read mode.
    {
        // Wake the delayed flush thread
        {
            QMutexLocker lock(&m_DelayedFlushMutex);
            m_DelayedFlushThread->requestInterruption();
            m_DelayedFlushCondition.wakeOne();
        }

        // Wait for it to terminate (and finish any pending flush)
        m_DelayedFlushThread->wait();
        delete m_DelayedFlushThread;

        // Delayed flushes should have completed by now
        Q_ASSERT(!m_NeedsDelayedFlush);
    }

    QWriteLocker lock(&m_Lock);

    // Delete machines that haven't been resolved yet
    while (!m_PendingResolution.isEmpty()) {
        MdnsPendingComputer* computer = m_PendingResolution.first();
        delete computer;
        m_PendingResolution.removeFirst();
    }

    // Delete the browser to stop discovery
    delete m_MdnsBrowser;
    m_MdnsBrowser = nullptr;

    // Destroy all NvComputer objects now that polling is halted
    for (NvComputer* computer : std::as_const(m_KnownHosts)) {
        delete computer;
    }
}

void DelayedFlushThread::run() {
    for (;;) {
        // Wait for a delayed flush request or an interruption
        {
            QMutexLocker locker(&m_ComputerManager->m_DelayedFlushMutex);

            while (!QThread::currentThread()->isInterruptionRequested() && !m_ComputerManager->m_NeedsDelayedFlush) {
                m_ComputerManager->m_DelayedFlushCondition.wait(&m_ComputerManager->m_DelayedFlushMutex);
            }

            // Bail without flushing if we woke up for an interruption alone.
            // If we have both an interruption and a flush request, do the flush.
            if (!m_ComputerManager->m_NeedsDelayedFlush) {
                Q_ASSERT(QThread::currentThread()->isInterruptionRequested());
                break;
            }

            // Reset the delayed flush flag to ensure any racing saveHosts() call will set it again
            m_ComputerManager->m_NeedsDelayedFlush = false;

            // Update the last serialized hosts map under the delayed flush mutex
            QReadLocker lock(&m_ComputerManager->m_Lock);
            m_ComputerManager->m_LastSerializedHosts.clear();
            for (const NvComputer* computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                // Copy the current state of the NvComputer to allow us to check later if we need
                // to serialize it again when attribute updates occur.
                QReadLocker computerLock(&computer->lock);
                m_ComputerManager->m_LastSerializedHosts[computer->uuid] = *computer;
            }
        }

        // Perform the flush
        {
            QSettings settings;

            // First, write to the backup location
            settings.beginWriteArray(SER_HOSTS_BACKUP);
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                int i = 0;
                for (const NvComputer* computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    settings.setArrayIndex(i++);
                    computer->serialize(settings, false);
                }
            }
            settings.endArray();

            // Next, write to the primary location
            settings.remove(SER_HOSTS);
            settings.beginWriteArray(SER_HOSTS);
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                int i = 0;
                for (const NvComputer* computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    settings.setArrayIndex(i++);
                    computer->serialize(settings, true);
                }
            }
            settings.endArray();

            // Finally, delete the backup copy
            settings.remove(SER_HOSTS_BACKUP);
            settings.remove(SER_HOSTS_BACKUP_ALIAS);
        }
    }
}

void ComputerManager::saveHosts()
{
    Q_ASSERT(m_DelayedFlushThread != nullptr && m_DelayedFlushThread->isRunning());

    // Punt to a worker thread because QSettings on macOS can take ages (> 500 ms)
    // to persist our host list to disk (especially when a host has a bunch of apps).
    QMutexLocker locker(&m_DelayedFlushMutex);
    m_NeedsDelayedFlush = true;
    m_DelayedFlushCondition.wakeOne();
}

QHostAddress ComputerManager::getBestGlobalAddressV6(const QVector<QHostAddress>& addresses)
{
    for (const QHostAddress& address : addresses) {
        if (address.protocol() == QAbstractSocket::IPv6Protocol) {
            if (address.isInSubnet(QHostAddress("fe80::"), 10)) {
                // Link-local
                continue;
            }

            if (address.isInSubnet(QHostAddress("fec0::"), 10)) {
                qInfo() << "Ignoring site-local address:" << address;
                continue;
            }

            if (address.isInSubnet(QHostAddress("fc00::"), 7)) {
                qInfo() << "Ignoring ULA:" << address;
                continue;
            }

            if (address.isInSubnet(QHostAddress("2002::"), 16)) {
                qInfo() << "Ignoring 6to4 address:" << address;
                continue;
            }

            if (address.isInSubnet(QHostAddress("2001::"), 32)) {
                qInfo() << "Ignoring Teredo address:" << address;
                continue;
            }

            return address;
        }
    }

    return QHostAddress();
}

void ComputerManager::startPolling()
{
    QWriteLocker lock(&m_Lock);

    if (++m_PollingRef > 1) {
        return;
    }

    if (m_Prefs->enableMdns) {
        // Start an MDNS query for GameStream hosts
        m_MdnsServer.reset(new QMdnsEngine::Server());
        m_MdnsBrowser = new QMdnsEngine::Browser(m_MdnsServer.data(), "_nvstream._tcp.local.");
        connect(m_MdnsBrowser, &QMdnsEngine::Browser::serviceAdded,
                this, [this](const QMdnsEngine::Service& service) {
            qInfo() << "Discovered mDNS host:" << service.hostname();

            MdnsPendingComputer* pendingComputer = new MdnsPendingComputer(m_MdnsServer, service);
            connect(pendingComputer, &MdnsPendingComputer::resolvedHost,
                    this, &ComputerManager::handleMdnsServiceResolved);
            m_PendingResolution.append(pendingComputer);
        });
    }
    else {
        qWarning() << "mDNS is disabled by user preference";
    }

    // Start polling threads for each known host
    QMapIterator<QString, NvComputer*> i(m_KnownHosts);
    while (i.hasNext()) {
        i.next();
        startPollingComputer(i.value());
    }
}

// Must hold m_Lock for write
void ComputerManager::startPollingComputer(NvComputer* computer)
{
    if (m_PollingRef == 0 || m_SelfHostUuids.contains(computer->uuid) || m_RemovingHosts.contains(computer)) {
        return;
    }

    ComputerPollingEntry* pollingEntry;

    if (!m_PollEntries.contains(computer->uuid)) {
        pollingEntry = m_PollEntries[computer->uuid] = new ComputerPollingEntry();
    }
    else {
        pollingEntry = m_PollEntries[computer->uuid];
    }

    if (!pollingEntry->isActive()) {
        PcMonitorThread* thread = new PcMonitorThread(this, computer);
        connect(thread, &PcMonitorThread::computerStateChanged,
                this, &ComputerManager::handlePolledStateChanged);
        pollingEntry->setActiveThread(thread);
        thread->start();
    }
}

void ComputerManager::handleMdnsServiceResolved(MdnsPendingComputer* computer,
                                                QVector<QHostAddress>& addresses)
{
    if (!m_PendingResolution.removeOne(computer)) {
        return;
    }
    refreshLocalAddresses();
    QVector<QHostAddress> candidates;
    for (const auto& address : addresses) {
        const auto normalized = LocalHostAddresses::normalize(address);
        if (!m_LocalAddresses.contains(normalized.toString())) {
            candidates.append(normalized);
        }
    }
    const QHostAddress v6Global = getBestGlobalAddressV6(candidates);
    std::stable_partition(candidates.begin(), candidates.end(), [](const auto& address) {
        return address.protocol() == QAbstractSocket::IPv4Protocol;
    });
    QVector<NvAddress> endpoints;
    for (const auto& candidate : candidates) {
        endpoints.append(NvAddress(candidate, computer->port()));
    }
    if (!endpoints.isEmpty()) {
        queueAdd(std::move(endpoints), true, computer->hostname(), NvAddress(v6Global, computer->port()));
    }

    computer->deleteLater();
}

void ComputerManager::refreshLocalAddresses()
{
    m_LocalAddresses = m_AddressSource();
    bool changed = false;
    {
        QWriteLocker lock(&m_Lock);
        for (auto* computer : std::as_const(m_KnownHosts)) {
            if (!m_RemovingHosts.contains(computer)) {
                changed |= hideLocalHost(computer);
            }
        }
        if (changed) {
            rebuildVisibleHosts();
        }
    }
    if (changed) {
        saveHosts();
        emit hostRemovalStarted();
    }
}

// Caller holds m_Lock for write. Hidden hosts keep their saved pairing and
// address records, but never participate in discovery, polling, or the UI.
bool ComputerManager::hideLocalHost(NvComputer* computer)
{
    if (m_SelfHostUuids.contains(computer->uuid)) {
        return false;
    }
    {
        QWriteLocker lock(&computer->lock);
        if (!computer->m_IsSelfHost &&
                !m_LocalAddresses.matchesAdapter(computer->m_LegacyLocalAddress, computer->macAddress) &&
                std::none_of(computer->m_DirectAddresses.cbegin(), computer->m_DirectAddresses.cend(),
                             [this](const QString& address) { return m_LocalAddresses.contains(address); })) {
            return false;
        }
        computer->m_IsSelfHost = true;
    }
    m_SelfHostUuids.insert(computer->uuid);
    if (auto* entry = m_PollEntries.value(computer->uuid)) {
        entry->interrupt();
    }
    return true;
}

bool ComputerManager::acceptPoll(const QString& uuid, quint64 instance, const NvComputer& state,
                                 bool direct, bool& changed)
{
    const QString endpoint = state.activeAddress.address();
    if (m_AddressSource().contains(endpoint)) {
        if (direct) {
            QMetaObject::invokeMethod(this, [this, uuid, instance, endpoint] {
                refreshLocalAddresses();
                bool hidden = false;
                {
                    QWriteLocker lock(&m_Lock);
                    auto* host = m_KnownHosts.value(uuid);
                    if (host && host->instanceId() == instance && !m_RemovingHosts.contains(host)) {
                        {
                            QWriteLocker hostLock(&host->lock);
                            if (host->isWanAddress(endpoint)) {
                                return;
                            }
                            host->m_DirectAddresses = {endpoint};
                            host->m_IsSelfHost = true;
                        }
                        hidden = hideLocalHost(host);
                        if (hidden) {
                            rebuildVisibleHosts();
                        }
                    }
                }
                if (hidden) {
                    saveHosts();
                    emit hostRemovalStarted();
                }
            }, Qt::QueuedConnection);
        }
        return false;
    }
    bool accepted = false;
    visitDesktopHost(uuid, [&](NvComputer& host) {
        if (host.instanceId() != instance) {
            return;
        }
        host.markAddressTestSucceeded(state.activeAddress);
        if (direct) {
            QWriteLocker lock(&host.lock);
            const QStringList directAddresses{endpoint};
            changed |= host.m_DirectAddresses != directAddresses || !host.m_LegacyLocalAddress.isEmpty();
            host.m_DirectAddresses = directAddresses;
            host.m_LegacyLocalAddress.clear();
        }
        changed |= host.update(state);
        accepted = true;
    });
    return accepted;
}

void ComputerManager::handlePolledStateChanged(const QString& uuid, quint64 instance)
{
    auto* host = getComputerByUuid(uuid);
    if (host && host->instanceId() == instance) {
        handleComputerStateChanged(host);
    }
}

void ComputerManager::saveHost(NvComputer *computer)
{
    // If no serializable properties changed, don't bother saving hosts
    QMutexLocker lock(&m_DelayedFlushMutex);
    QReadLocker computerLock(&computer->lock);
    const auto previous = m_LastSerializedHosts.constFind(computer->uuid);
    if (previous == m_LastSerializedHosts.cend() || !previous->isEqualSerialized(*computer)) {
        // Queue a request for a delayed flush to QSettings outside of the lock
        computerLock.unlock();
        lock.unlock();
        saveHosts();
    }
}

void ComputerManager::handleComputerStateChanged(NvComputer* computer)
{
    {
        QWriteLocker lock(&m_Lock);
        if (m_KnownHosts.value(computer->uuid) != computer || m_SelfHostUuids.contains(computer->uuid) ||
                m_RemovingHosts.contains(computer)) {
            return;
        }
        rebuildVisibleHosts();
    }
    bool quitCompleted = false;
    {
        QWriteLocker lock(&computer->lock);
        if (computer->pendingQuit && computer->currentGameId == 0) {
            computer->pendingQuit = false;
            quitCompleted = true;
        }
    }

    // Save updates to this host
    saveHost(computer);
    emit computerStateChanged(computer);
    if (quitCompleted) {
        emit quitAppCompleted(QVariant());
    }
}

QVector<NvComputer*> ComputerManager::getComputers()
{
    QReadLocker lock(&m_Lock);
    return m_VisibleHosts;
}

// Publish row ordering on the manager thread, immediately before notifying its
// consumers. Workers can update names without changing the meaning of a row.
// Caller holds m_Lock for write.
void ComputerManager::rebuildVisibleHosts()
{
    // Return a sorted host list
    QVector<QPair<QString, NvComputer*>> sortedHosts;
    for (auto* computer : std::as_const(m_KnownHosts)) {
        if (!m_SelfHostUuids.contains(computer->uuid) && !m_RemovingHosts.contains(computer)) {
            QReadLocker hostLock(&computer->lock);
            sortedHosts.append({computer->name.toLower(), computer});
        }
    }
    std::stable_sort(sortedHosts.begin(), sortedHosts.end(), [](const auto& first, const auto& second) {
        return first.first < second.first;
    });
    m_VisibleHosts.clear();
    m_VisibleHosts.reserve(sortedHosts.size());
    for (const auto& entry : sortedHosts) {
        m_VisibleHosts.append(entry.second);
    }
}

NvComputer* ComputerManager::getComputerByUuid(const QString& uuid)
{
    QReadLocker lock(&m_Lock);
    auto* computer = m_KnownHosts.value(uuid);
    return m_SelfHostUuids.contains(uuid) || m_RemovingHosts.contains(computer) ? nullptr : computer;
}

bool ComputerManager::visitDesktopHost(const QString& uuid, const std::function<void(NvComputer&)>& visitor)
{
    QReadLocker lock(&m_Lock);
    auto* computer = m_KnownHosts.value(uuid);
    if (!computer || m_SelfHostUuids.contains(uuid) || m_RemovingHosts.contains(computer)) {
        return false;
    }
    visitor(*computer);
    return true;
}

std::unique_ptr<NvComputer> ComputerManager::snapshotHost(const QString& uuid, quint64 instance)
{
    std::unique_ptr<NvComputer> snapshot;
    if (m_ShuttingDown) {
        return snapshot;
    }
    visitDesktopHost(uuid, [&](NvComputer& computer) {
        if (computer.instanceId() == instance) {
            QReadLocker lock(&computer.lock);
            snapshot = std::make_unique<NvComputer>(computer);
        }
    });
    return snapshot;
}

bool ComputerManager::saveDesktopPairing(const NvComputer& expected, const QSslCertificate& certificate,
                                        const QString& pairName)
{
    bool saved = false;
    visitDesktopHost(expected.uuid, [&](NvComputer& computer) {
        QWriteLocker lock(&computer.lock);
        if (computer.instanceId() != expected.instanceId() || computer.activeAddress != expected.activeAddress ||
                computer.activeHttpsPort != expected.activeHttpsPort || computer.serverCert != expected.serverCert) {
            return;
        }
        computer.serverCert = certificate;
        saved = true;
    });
    if (saved) {
        if (!pairName.isEmpty()) {
            NvComputer::savePairname(expected.uuid, pairName);
        }
        saveHosts();
    }
    return saved;
}

class DeferredHostDeletionTask : public QRunnable
{
public:
    DeferredHostDeletionTask(ComputerManager* cm, NvComputer* computer)
        : m_Computer(computer),
          m_ComputerManager(cm) {}

    void run()
    {
        ComputerPollingEntry* pollingEntry;

        // Only do the minimum amount of work while holding the writer lock.
        // We must release it before calling saveHosts().
        {
            QWriteLocker lock(&m_ComputerManager->m_Lock);

            pollingEntry = m_ComputerManager->m_PollEntries.take(m_Computer->uuid);

            m_ComputerManager->m_KnownHosts.remove(m_Computer->uuid);
            m_ComputerManager->m_RemovingHosts.remove(m_Computer);
        }

        // Persist the new host list with this computer deleted
        m_ComputerManager->saveHosts();

        // Delete the polling entry first. This will stop all polling threads too.
        delete pollingEntry;

        // Delete cached box art
        BoxArtManager::deleteBoxArt(m_Computer);

        // Delete pairname mapping
        NvComputer::savePairname(m_Computer->uuid, QString());

        // Finally, delete the computer itself. This must be done
        // last because the polling thread might be using it.
        delete m_Computer;
    }

private:
    NvComputer* m_Computer;
    ComputerManager* m_ComputerManager;
};

void ComputerManager::deleteHost(NvComputer* computer)
{
    {
        QWriteLocker lock(&m_Lock);
        if (m_KnownHosts.value(computer->uuid) != computer || m_SelfHostUuids.contains(computer->uuid) ||
                m_RemovingHosts.contains(computer)) {
            return;
        }
        m_RemovingHosts.insert(computer);
        rebuildVisibleHosts();
    }
    emit hostRemovalStarted();
    // Punt to a worker thread to avoid stalling the
    // UI while waiting for the polling thread to die
    m_HostTasks.start(new DeferredHostDeletionTask(this, computer));
}

void ComputerManager::renameHost(NvComputer* computer, QString name)
{
    {
        QWriteLocker lock(&computer->lock);

        computer->name = name;
        computer->hasCustomName = true;
    }

    // Notify the UI of the state change
    handleComputerStateChanged(computer);
}

void ComputerManager::clientSideAttributeUpdated(NvComputer* computer)
{
    // Notify the UI of the state change
    handleComputerStateChanged(computer);
}

void ComputerManager::handleAboutToQuit()
{
    m_ShuttingDown = true;
    m_LocalAddressRefresh.stop();
    QWriteLocker lock(&m_Lock);

    // Interrupt polling threads immediately, so they
    // avoid making additional requests while quitting
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }
}

class PendingPairingTask : public QRunnable
{
public:
    PendingPairingTask(ComputerManager* computerManager, NvComputer* computer, QString pin)
        : m_ComputerManager(computerManager),
          m_Uuid(computer->uuid),
          m_Instance(computer->instanceId()),
          m_Pin(std::move(pin)) {}

private:
    void run() override
    {
        auto computer = m_ComputerManager->snapshotHost(m_Uuid, m_Instance);
        QString error;
        QSslCertificate certificate;
        QString pairName;
        if (!computer || computer->activeAddress.isNull() ||
                m_ComputerManager->m_AddressSource().contains(computer->activeAddress.address())) {
            error = ComputerManager::tr("The selected host is no longer available.");
        }
        else {
            error = pair(*computer, certificate, pairName);
        }
        QMetaObject::invokeMethod(m_ComputerManager, [manager = m_ComputerManager, uuid = m_Uuid,
                                                      instance = m_Instance, error, certificate, pairName,
                                                      expected = std::shared_ptr<NvComputer>(std::move(computer))]() mutable {
            manager->refreshLocalAddresses();
            auto* host = manager->getComputerByUuid(uuid);
            if (!host || host->instanceId() != instance) {
                emit manager->pairingCompleted(nullptr, ComputerManager::tr("The selected host is no longer available."));
                return;
            }
            if (error.isEmpty() && !manager->saveDesktopPairing(*expected, certificate, pairName)) {
                error = ComputerManager::tr("The selected host address is no longer available.");
            }
            emit manager->pairingCompleted(host, error);
        }, Qt::QueuedConnection);
    }

    QString pair(NvComputer& computer, QSslCertificate& certificate, QString& pairName)
    {
        try {
            NvHTTP http(&computer);
            const auto info = http.getServerInfo(NvHTTP::NVLL_ERROR);
            if (NvHTTP::getXmlString(info, "uniqueid") != computer.uuid ||
                    m_ComputerManager->m_AddressSource().contains(computer.activeAddress.address())) {
                return ComputerManager::tr("The selected host address is no longer available.");
            }
            NvPairingManager pairingManager(&computer);
            certificate = computer.serverCert;
            NvPairingManager::DesktopRequest request{120000, {}, {}};
            switch (pairingManager.pair(computer.appVersion, m_Pin, certificate, &request)) {
            case NvPairingManager::PIN_WRONG:
                return ComputerManager::tr("The PIN from the PC didn't match. Please try again.");
            case NvPairingManager::FAILED:
                if (computer.currentGameId != 0) {
                    return ComputerManager::tr("You cannot pair while a previous session is still running on the host PC. Quit any running games or reboot the host PC, then try pairing again.");
                }
                break;
            case NvPairingManager::ALREADY_IN_PROGRESS:
                return ComputerManager::tr("Another pairing attempt is already in progress.");
            case NvPairingManager::CERTIFICATE_MISMATCH:
                return ComputerManager::tr("The server certificate did not match.");
            case NvPairingManager::PAIRED:
                pairName = request.pairName;
                return {};
            }
        } catch (const GfeHttpResponseException& e) {
            return ComputerManager::tr("GeForce Experience returned error: %1").arg(e.toQString());
        } catch (const QtNetworkReplyException& e) {
            return e.toQString();
        }
        return ComputerManager::tr("Pairing failed. Please try again.");
    }

    ComputerManager* m_ComputerManager;
    QString m_Uuid;
    quint64 m_Instance;
    QString m_Pin;
};

void ComputerManager::pairHost(NvComputer* computer, QString pin)
{
    // Punt to a worker thread to avoid stalling the
    // UI while waiting for pairing to complete
    PendingPairingTask* pairing = new PendingPairingTask(this, computer, pin);
    m_HostTasks.start(pairing);
}

void ComputerManager::wakeHost(NvComputer* computer)
{
    m_HostTasks.start([this, uuid = computer->uuid, instance = computer->instanceId()] {
        if (auto host = snapshotHost(uuid, instance)) {
            host->wake();
        }
    });
}
class PendingQuitTask : public QRunnable
{
public:
    PendingQuitTask(ComputerManager* manager, NvComputer* computer)
        : m_Manager(manager), m_Uuid(computer->uuid), m_Instance(computer->instanceId()) {}

private:
    void fail(const QString& error)
    {
        QMetaObject::invokeMethod(m_Manager, [manager = m_Manager, uuid = m_Uuid, instance = m_Instance, error] {
            auto* host = manager->getComputerByUuid(uuid);
            if (host && host->instanceId() == instance) {
                QWriteLocker lock(&host->lock);
                host->pendingQuit = false;
            }
            emit manager->quitAppCompleted(error);
        }, Qt::QueuedConnection);
    }

    void run() override
    {
        auto computer = m_Manager->snapshotHost(m_Uuid, m_Instance);
        if (!computer || computer->activeAddress.isNull() ||
                m_Manager->m_AddressSource().contains(computer->activeAddress.address())) {
            fail(ComputerManager::tr("The selected host is no longer available."));
            return;
        }
        NvHTTP http(computer.get());
        try {
            if (computer->currentGameId != 0) {
                http.quitApp();
            }
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 599) {
                // 599 is a special code we make a custom message for
                fail(ComputerManager::tr("The running game wasn't started by this PC. "
                                         "You must quit the game on the host PC manually or use the device that originally started the game."));
            }
            else {
                fail(e.toQString());
            }
        } catch (const QtNetworkReplyException& e) {
            fail(e.toQString());
        }
    }

    ComputerManager* m_Manager;
    QString m_Uuid;
    quint64 m_Instance;
};

void ComputerManager::quitRunningApp(NvComputer* computer)
{
    QWriteLocker lock(&computer->lock);
    computer->pendingQuit = true;

    PendingQuitTask* quit = new PendingQuitTask(this, computer);
    m_HostTasks.start(quit);
}

void ComputerManager::stopPollingAsync()
{
    QWriteLocker lock(&m_Lock);

    Q_ASSERT(m_PollingRef > 0);
    if (--m_PollingRef > 0) {
        return;
    }

    // Delete machines that haven't been resolved yet
    while (!m_PendingResolution.isEmpty()) {
        MdnsPendingComputer* computer = m_PendingResolution.first();
        computer->deleteLater();
        m_PendingResolution.removeFirst();
    }

    // Delete the browser and server to stop discovery and refresh polling
    delete m_MdnsBrowser;
    m_MdnsBrowser = nullptr;
    m_MdnsServer.reset();

    // Interrupt all threads, but don't wait for them to terminate
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }
}

void ComputerManager::addNewHostManually(QString address)
{
    QUrl url = QUrl::fromUserInput("moonlight://" + address);
    if (url.isValid() && !url.host().isEmpty() && url.scheme() == "moonlight") {
        // If there wasn't a port specified, use the default
        addNewHost(NvAddress(url.host(), url.port(DEFAULT_HTTP_PORT)), false);
    }
    else if (QHostAddress(address).protocol() == QAbstractSocket::IPv6Protocol) {
        // The user specified an IPv6 literal without URL escaping, so use the default port
        addNewHost(NvAddress(address, DEFAULT_HTTP_PORT), false);
    }
    else {
        emit computerAddCompleted(false, false);
    }
}

bool ComputerManager::completeAdd(NvComputer& candidate)
{
    if (m_ShuttingDown || candidate.uuid.isEmpty()) {
        return false;
    }
    refreshLocalAddresses();
    if (m_LocalAddresses.contains(candidate.ipv6Address.address())) {
        candidate.ipv6Address = NvAddress();
    }

    NvComputer* host;
    bool hidden = false;
    bool changed = false;
    {
        QWriteLocker lock(&m_Lock);
        if (m_SelfHostUuids.contains(candidate.uuid)) {
            return false;
        }
        host = m_KnownHosts.value(candidate.uuid);
        if (m_RemovingHosts.contains(host)) {
            return false;
        }
        const QString endpoint = candidate.activeAddress.address();
        bool wanOnly = candidate.isWanAddress(endpoint);
        if (host) {
            QReadLocker hostLock(&host->lock);
            wanOnly |= host->isWanAddress(endpoint);
        }
        if (candidate.m_IsSelfHost || m_LocalAddresses.contains(endpoint)) {
            if (wanOnly) {
                return false;
            }
            if (!host) {
                host = new NvComputer(candidate);
                m_KnownHosts.insert(host->uuid, host);
            }
            {
                QWriteLocker hostLock(&host->lock);
                host->m_DirectAddresses = {endpoint};
                host->m_IsSelfHost = true;
            }
            hidden = hideLocalHost(host);
            if (hidden) {
                rebuildVisibleHosts();
            }
        }
        else {
            candidate.m_DirectAddresses = wanOnly ? QStringList() : QStringList{endpoint};
            if (host) {
                changed = host->update(candidate);
                if (!wanOnly) {
                    QWriteLocker hostLock(&host->lock);
                    changed |= host->m_DirectAddresses != candidate.m_DirectAddresses || !host->m_LegacyLocalAddress.isEmpty();
                    host->m_DirectAddresses = candidate.m_DirectAddresses;
                    host->m_LegacyLocalAddress.clear();
                }
            }
            else {
                host = new NvComputer(candidate);
                m_KnownHosts.insert(host->uuid, host);
                startPollingComputer(host);
                changed = true;
            }
        }
    }
    if (hidden) {
        saveHosts();
        emit hostRemovalStarted();
        return false;
    }
    if (changed) {
        handleComputerStateChanged(host);
    }
    return true;
}

class PendingAddTask : public QRunnable
{
public:
    PendingAddTask(ComputerManager* manager, QVector<NvAddress> addresses, bool mdns, QString name,
                   NvAddress ipv6, NvAddress manualAddress = {})
        : m_Manager(manager), m_Addresses(std::move(addresses)), m_Mdns(mdns),
          m_Name(std::move(name)), m_Ipv6(std::move(ipv6)),
          m_ManualAddress(!mdns && manualAddress.isNull() ? m_Addresses.value(0) : std::move(manualAddress)) {}

private:
    QString fetchServerInfo(NvHTTP& http)
    {
        if (m_Manager->m_ShuttingDown) {
            return {};
        }
        try {
            try {
                return http.getServerInfo(NvHTTP::NVLL_VERBOSE);
            } catch (const QtNetworkReplyException& e) {
                if (e.getError() != QNetworkReply::ServiceUnavailableError) {
                    throw;
                }
                qWarning() << "Retrying request in 5 seconds after ServiceUnavailableError";
                QThread::sleep(5);
                return m_Manager->m_ShuttingDown ? QString() : http.getServerInfo(NvHTTP::NVLL_VERBOSE);
            }
        } catch (...) {
            return {};
        }
    }

    void submit(std::shared_ptr<NvComputer> candidate, QVector<NvAddress> fallback = {}, bool portBlocking = false)
    {
        QMetaObject::invokeMethod(m_Manager, [manager = m_Manager, candidate = std::move(candidate),
                                              mdns = m_Mdns, name = m_Name, ipv6 = m_Ipv6, manual = m_ManualAddress,
                                              fallback = std::move(fallback), portBlocking]() mutable {
            const bool added = candidate && manager->completeAdd(*candidate);
            if (!added && !fallback.isEmpty() && !manager->m_ShuttingDown) {
                manager->m_HostTasks.start(new PendingAddTask(manager, std::move(fallback), mdns, name, ipv6, manual));
            }
            else if (!mdns) {
                emit manager->computerAddCompleted(added, portBlocking);
            }
        }, Qt::QueuedConnection);
    }

    void run() override
    {
        QVector<NvAddress> endpoints;
        for (const auto& requested : std::as_const(m_Addresses)) {
            if (!m_Manager->m_ShuttingDown && !m_Manager->m_AddressSource().contains(requested.address())) {
                endpoints.append(resolveEndpoints(requested));
            }
        }
        bool triedNetwork = false;
        for (qsizetype i = 0; i < endpoints.size(); ++i) {
            const auto& endpoint = endpoints.at(i);
            if (m_Manager->m_ShuttingDown || m_Manager->m_AddressSource().contains(endpoint.address())) {
                continue;
            }
            triedNetwork = true;
            qInfo() << "Processing new PC" << m_Name << "at" << endpoint.toString();
            NvHTTP http(endpoint, 0, QSslCertificate(), false);
            const auto info = fetchServerInfo(http);
            if (info.isEmpty()) {
                continue;
            }
            auto candidate = std::make_shared<NvComputer>(http, info);
            if (candidate->uuid.isEmpty()) {
                continue;
            }
            if (m_Manager->m_AddressSource().contains(endpoint.address())) {
                candidate->m_IsSelfHost = true;
                submit(std::move(candidate), endpoints.sliced(i + 1));
                return;
            }
            http.setTrueUid(!candidate->isNvidiaServerSoftware);
            http.setHostUuid(candidate->uuid);

            bool existing;
            {
                QReadLocker mapLock(&m_Manager->m_Lock);
                if (m_Manager->m_SelfHostUuids.contains(candidate->uuid)) {
                    continue;
                }
                auto* computer = m_Manager->m_KnownHosts.value(candidate->uuid);
                existing = computer != nullptr;
                if (existing) {
                    QReadLocker hostLock(&computer->lock);
                    http.setServerCert(computer->serverCert);
                }
            }
            if (existing) {
                const auto verifiedInfo = fetchServerInfo(http);
                if (verifiedInfo.isEmpty()) {
                    continue;
                }
                NvComputer verified(http, verifiedInfo);
                if (verified.uuid != candidate->uuid) {
                    continue;
                }
                candidate->update(verified);
            }

            if (m_Mdns) {
                if (QHostAddress(endpoint.address()).protocol() == QAbstractSocket::IPv4Protocol ||
                        m_Ipv6.isNull() || endpoint != m_Ipv6) {
                    candidate->localAddress = endpoint;
                }
                if (!m_Manager->m_AddressSource().contains(m_Ipv6.address())) {
                    candidate->ipv6Address = m_Ipv6;
                }
            }
            else {
                candidate->manualAddress = m_ManualAddress;
            }

            const QHostAddress ip(endpoint.address());
            const bool privateV4 = ip.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
                    ip.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
                    ip.isInSubnet(QHostAddress("192.168.0.0"), 16);
            if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
                    !m_Manager->m_AddressSource().contains(endpoint.address()) &&
                    (m_Mdns || (!existing && privateV4 &&
                                 candidate->getActiveAddressReachability() != NvComputer::RI_VPN))) {
                quint32 addr;
                const int err = LiFindExternalAddressIP4("stun.moonlight-stream.org", 3478, &addr);
                if (err == 0) {
                    candidate->setRemoteAddress(QHostAddress(qFromBigEndian(addr)));
                }
                else {
                    qWarning() << "STUN failed to get WAN address:" << err;
                }
            }

            submit(std::move(candidate), endpoints.sliced(i + 1));
            return;
        }
        if (!m_Mdns && !m_Manager->m_ShuttingDown) {
            unsigned int ports = 0;
            if (triedNetwork && m_Manager->m_Prefs->detectNetworkBlocking) {
                ports = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443,
                                                  ML_PORT_FLAG_TCP_47984 | ML_PORT_FLAG_TCP_47989);
            }
            submit({}, {}, ports != 0 && ports != ML_TEST_RESULT_INCONCLUSIVE);
        }
    }

    ComputerManager* m_Manager;
    QVector<NvAddress> m_Addresses;
    bool m_Mdns;
    QString m_Name;
    NvAddress m_Ipv6;
    NvAddress m_ManualAddress;
};

void ComputerManager::queueAdd(QVector<NvAddress> addresses, bool mdns, QString name, NvAddress ipv6Address)
{
    m_HostTasks.start(new PendingAddTask(this, std::move(addresses), mdns, std::move(name), std::move(ipv6Address)));
}

void ComputerManager::addNewHost(NvAddress address, bool mdns, QString name, NvAddress mdnsIpv6Address)
{
    refreshLocalAddresses();
    QVector<NvAddress> addresses;
    for (const auto& candidate : {address, mdnsIpv6Address}) {
        if (!candidate.isNull() && !m_LocalAddresses.contains(candidate.address()) && !addresses.contains(candidate)) {
            addresses.append(candidate);
        }
    }
    if (!addresses.isEmpty()) {
        queueAdd(std::move(addresses), mdns, std::move(name), std::move(mdnsIpv6Address));
    }
    else if (!mdns) {
        emit computerAddCompleted(false, false);
    }
}
QString ComputerManager::generatePinString()
{
    return QString::asprintf("%04u", QRandomGenerator::system()->bounded(10000));
}

#include "computermanager.moc"
