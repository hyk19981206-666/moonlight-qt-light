#include "computermodel.h"
#include "appmodel.h"
#include "backend/nvcomputer.h"

#include <QDebug>
#include <QReadLocker>
#include <QThreadPool>
#include <QWriteLocker>
#include <utility>

ComputerModel::ComputerModel(QObject* object)
    : QAbstractListModel(object) {}

void ComputerModel::initialize(ComputerManager* computerManager)
{
    if (m_ComputerManager) {
        disconnect(m_ComputerManager, nullptr, this, nullptr);
    }
    m_ComputerManager = computerManager;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &ComputerModel::handleComputerStateChanged);
    connect(m_ComputerManager, &ComputerManager::pairingCompleted,
            this, &ComputerModel::handlePairingCompleted);
    connect(m_ComputerManager, &ComputerManager::hostRemovalStarted,
            this, [this] { handleComputerStateChanged(nullptr); });

    handleComputerStateChanged(nullptr);
}

NvComputer* ComputerModel::computerAt(int row) const
{
    if (row < 0 || row >= m_Computers.size()) {
        return nullptr;
    }
    auto* computer = m_Computers.at(row);
    return m_ComputerManager->getComputerByUuid(computer->uuid) == computer ? computer : nullptr;
}

QVariant ComputerModel::data(const QModelIndex& index, int role) const
{
    if (index.model() != this || index.column() != 0 || index.row() < 0 || index.row() >= m_Computers.size()) {
        return QVariant();
    }

    NvComputer* computer = m_Computers[index.row()];
    QReadLocker lock(&computer->lock);

    switch (role) {
    case NameRole:
        return computer->name;
    case OnlineRole:
        return computer->state == NvComputer::CS_ONLINE;
    case PairedRole:
        return computer->pairState == NvComputer::PS_PAIRED;
    case BusyRole:
        return computer->currentGameId != 0;
    case WakeableRole:
        return !computer->macAddress.isEmpty();
    case StatusUnknownRole:
        return computer->state == NvComputer::CS_UNKNOWN;
    case ServerSupportedRole:
        return computer->isSupportedServerVersion;
    case HostUuidRole:
        return computer->uuid;
    case PhysicalDisplayModeRole:
        return static_cast<int>(computer->physicalDisplayMode);
    case SupportsPhysicalDisplayModeRole:
        return computer->supportsPhysicalDisplayMode;
    case ActiveAddressRole:
        return computer->activeAddress.toString();
    case DetailsRole: {
        QString state, pairState;

        switch (computer->state) {
        case NvComputer::CS_ONLINE:
            state = tr("Online");
            break;
        case NvComputer::CS_OFFLINE:
            state = tr("Offline");
            break;
        default:
            state = tr("Unknown");
            break;
        }

        switch (computer->pairState) {
        case NvComputer::PS_PAIRED:
            pairState = tr("Paired");
            break;
        case NvComputer::PS_NOT_PAIRED:
            pairState = tr("Unpaired");
            break;
        default:
            pairState = tr("Unknown");
            break;
        }

        QString pairname = NvComputer::getPairname(computer->uuid);
        QString pairnameInfo = pairname.isEmpty() ? tr("Unknown") : pairname;
        
        return tr("Name: %1").arg(computer->name) + '\n' +
               tr("Status: %1").arg(state) + '\n' +
               tr("Active Address: %1").arg(computer->activeAddress.toString()) + '\n' +
               tr("UUID: %1").arg(computer->uuid) + '\n' +
               tr("Pair Name: %1").arg(pairnameInfo) + '\n' +
               tr("Local Address: %1").arg(computer->localAddress.toString()) + '\n' +
               tr("Remote Address: %1").arg(computer->remoteAddress.toString()) + '\n' +
               tr("IPv6 Address: %1").arg(computer->ipv6Address.toString()) + '\n' +
               tr("Manual Address: %1").arg(computer->manualAddress.toString()) + '\n' +
               tr("MAC Address: %1").arg(computer->macAddress.isEmpty() ? tr("Unknown") : QString(computer->macAddress.toHex(':'))) + '\n' +
               tr("Pair State: %1").arg(pairState) + '\n' +
               tr("Running Game ID: %1").arg(computer->state == NvComputer::CS_ONLINE ? QString::number(computer->currentGameId) : tr("Unknown")) + '\n' +
               tr("HTTPS Port: %1").arg(computer->state == NvComputer::CS_ONLINE ? QString::number(computer->activeHttpsPort) : tr("Unknown"));
    }
    default:
        return QVariant();
    }
}

int ComputerModel::rowCount(const QModelIndex& parent) const
{
    // We should not return a count for valid index values,
    // only the parent (which will not have a "valid" index).
    if (parent.isValid()) {
        return 0;
    }

    return m_Computers.count();
}

QHash<int, QByteArray> ComputerModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[OnlineRole] = "online";
    names[PairedRole] = "paired";
    names[BusyRole] = "busy";
    names[WakeableRole] = "wakeable";
    names[StatusUnknownRole] = "statusUnknown";
    names[ServerSupportedRole] = "serverSupported";
    names[DetailsRole] = "details";
    names[HostUuidRole] = "hostUuid";
    names[PhysicalDisplayModeRole] = "physicalDisplayMode";
    names[SupportsPhysicalDisplayModeRole] = "supportsPhysicalDisplayMode";
    names[ActiveAddressRole] = "activeAddress";

    return names;
}

Session* ComputerModel::createSessionForCurrentGame(int computerIndex)
{
    if (auto* computer = computerAt(computerIndex)) {
        NvApp runningApp;
        {
            QReadLocker lock(&computer->lock);
            for (const auto& app : std::as_const(computer->appList)) {
                if (computer->currentGameId != 0 && app.id == computer->currentGameId) {
                    runningApp = app;
                    break;
                }
            }
        }
        if (runningApp.id > 0) {
            return new Session(computer, runningApp);
        }
    }
    return nullptr;
}

QVariantList ComputerModel::getConnectionAddressesForComputer(int computerIndex) const
{
    // 和 AppView 那边共用一份构造逻辑：两边喂的是同一个 QML 组件，
    // 条目形状和「哪一项算选中」的判定必须一致。
    return AppModel::buildConnectionAddressList(computerAt(computerIndex));
}

bool ComputerModel::hasMultipleConnectionAddresses(int computerIndex) const
{
    // 数的是全部已知地址，不只是验证过的 —— 用户应该总能从所有地址里挑。
    auto* computer = computerAt(computerIndex);
    return computer && computer->uniqueAddresses().count() > 1;
}

bool ComputerModel::setActiveAddressForComputer(int computerIndex, QString address, int port)
{
    auto* computer = computerAt(computerIndex);
    if (!computer) {
        return false;
    }

    if (address.isEmpty() || port <= 0 || port > 65535) {
        qWarning() << "Invalid address for setActiveAddressForComputer:" << address << port;
        return false;
    }

    NvAddress selectedAddress(address, static_cast<uint16_t>(port));

    // Verify the address is one of the known addresses
    bool found = false;
    for (const NvAddress& addr : computer->uniqueAddresses()) {
        if (addr == selectedAddress) {
            found = true;
            break;
        }
    }
    if (!found) {
        qWarning() << "Address is not a known address:" << selectedAddress.toString();
        return false;
    }

    computer->pinAddress(selectedAddress);

    emit dataChanged(createIndex(computerIndex, 0), createIndex(computerIndex, 0));
    emit computersSnapshotChanged();
    return true;
}

bool ComputerModel::resetToAutomaticAddressForComputer(int computerIndex)
{
    auto* computer = computerAt(computerIndex);
    if (!computer || !computer->resetToAutomaticAddress()) {
        return false;
    }

    emit dataChanged(createIndex(computerIndex, 0), createIndex(computerIndex, 0));
    emit computersSnapshotChanged();
    return true;
}

QVariantMap ComputerModel::getComputerInfo(int computerIndex) const
{
    QVariantMap map;
    auto* computer = computerAt(computerIndex);
    if (!computer) {
        return map;
    }

    QReadLocker lock(&computer->lock);
    map.insert(QStringLiteral("index"), computerIndex);
    map.insert(QStringLiteral("id"), computer->uuid);
    map.insert(QStringLiteral("hostUuid"), computer->uuid);
    map.insert(QStringLiteral("name"), computer->name);
    map.insert(QStringLiteral("online"), computer->state == NvComputer::CS_ONLINE);
    map.insert(QStringLiteral("paired"), computer->pairState == NvComputer::PS_PAIRED);
    map.insert(QStringLiteral("busy"), computer->currentGameId != 0);
    map.insert(QStringLiteral("wakeable"), !computer->macAddress.isEmpty());
    map.insert(QStringLiteral("statusUnknown"), computer->state == NvComputer::CS_UNKNOWN);
    map.insert(QStringLiteral("serverSupported"), computer->isSupportedServerVersion);
    map.insert(QStringLiteral("physicalDisplayMode"), static_cast<int>(computer->physicalDisplayMode));
    map.insert(QStringLiteral("supportsPhysicalDisplayMode"), computer->supportsPhysicalDisplayMode);
    QString addr = computer->activeAddress.toString();
    if (addr.isEmpty()) {
        addr = computer->localAddress.toString();
    }
    if (addr.isEmpty()) {
        addr = computer->manualAddress.toString();
    }
    map.insert(QStringLiteral("address"), addr);
    lock.unlock();
    map.insert(QStringLiteral("details"), data(createIndex(computerIndex, 0), DetailsRole).toString());
    return map;
}

QVariantList ComputerModel::getAllComputers() const
{
    QVariantList list;
    list.reserve(m_Computers.count());
    for (int i = 0; i < m_Computers.count(); ++i) {
        const auto info = getComputerInfo(i);
        if (!info.isEmpty()) {
            list.append(info);
        }
    }
    return list;
}

int ComputerModel::indexOfHostUuid(const QString& hostUuid) const
{
    if (hostUuid.isEmpty()) {
        return -1;
    }
    for (int i = 0; i < m_Computers.count(); ++i) {
        if (m_Computers[i]->uuid == hostUuid && computerAt(i)) {
            return i;
        }
    }
    return -1;
}

void ComputerModel::deleteComputer(int computerIndex)
{
    if (auto* computer = computerAt(computerIndex)) {
        m_ComputerManager->deleteHost(computer);
    }
}

void ComputerModel::wakeComputer(int computerIndex)
{
    if (auto* computer = computerAt(computerIndex)) {
        m_ComputerManager->wakeHost(computer);
    }
}

void ComputerModel::renameComputer(int computerIndex, QString name)
{
    if (auto* computer = computerAt(computerIndex)) {
        m_ComputerManager->renameHost(computer, name);
    }
}

bool ComputerModel::setPhysicalDisplayMode(const QString& hostUuid, int value)
{
    const auto mode = hostPhysicalDisplayModeFromInt(value);
    if (static_cast<int>(mode) != value || hostUuid.isEmpty()) {
        return false;
    }

    // Host discovery can reorder the grid while the dialog is open.
    if (auto* computer = computerAt(indexOfHostUuid(hostUuid))) {
        QWriteLocker lock(&computer->lock);
        if (mode != HostPhysicalDisplayMode::FollowHost &&
            (!computer->supportsPhysicalDisplayMode || computer->state != NvComputer::CS_ONLINE ||
             computer->pairState != NvComputer::PS_PAIRED)) {
            return false;
        }
        if (computer->physicalDisplayMode != mode) {
            computer->physicalDisplayMode = mode;
            lock.unlock();
            m_ComputerManager->clientSideAttributeUpdated(computer);
        }
        return true;
    }
    return false;
}

QString ComputerModel::generatePinString()
{
    return m_ComputerManager ? m_ComputerManager->generatePinString() : QString();
}

class DeferredTestConnectionTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    void run()
    {
        unsigned int portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443, ML_PORT_FLAG_ALL);
        if (portTestResult == ML_TEST_RESULT_INCONCLUSIVE) {
            emit connectionTestCompleted(-1, QString());
        }
        else {
            char blockedPorts[512];
            LiStringifyPortFlags(portTestResult, "\n", blockedPorts, sizeof(blockedPorts));
            emit connectionTestCompleted(portTestResult, QString(blockedPorts));
        }
    }

signals:
    void connectionTestCompleted(int result, QString blockedPorts);
};

void ComputerModel::testConnectionForComputer(int computerIndex)
{
    if (!computerAt(computerIndex)) {
        return;
    }
    DeferredTestConnectionTask* testConnectionTask = new DeferredTestConnectionTask();
    QObject::connect(testConnectionTask, &DeferredTestConnectionTask::connectionTestCompleted,
                     this, &ComputerModel::connectionTestCompleted);
    QThreadPool::globalInstance()->start(testConnectionTask);
}

void ComputerModel::pairComputer(int computerIndex, QString pin)
{
    if (auto* computer = computerAt(computerIndex)) {
        m_ComputerManager->pairHost(computer, pin);
    }
    else {
        emit pairingCompleted(tr("The selected host is no longer available."));
    }
}

void ComputerModel::handlePairingCompleted(NvComputer*, QString error)
{
    emit pairingCompleted(error.isEmpty() ? QVariant() : error);
}

void ComputerModel::handleComputerStateChanged(NvComputer* computer)
{
    QVector<NvComputer*> newComputerList = m_ComputerManager->getComputers();

    // Reset the model if the structural layout of the list has changed
    if (m_Computers != newComputerList) {
        beginResetModel();
        m_Computers = newComputerList;
        endResetModel();
    }
    else {
        // Let the view know that this specific computer changed
        const int row = m_Computers.indexOf(computer);
        if (row < 0) {
            return;
        }
        emit dataChanged(index(row, 0), index(row, 0));
    }
    emit computersSnapshotChanged();
}

#include "computermodel.moc"
