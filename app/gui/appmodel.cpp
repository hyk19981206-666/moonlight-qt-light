#include "appmodel.h"
#include "../backend/nvhttp.h"

#include <QReadLocker>
#include <QWriteLocker>

namespace {
QString getAddressType(const NvAddress& address,
                       const NvAddress& localAddress,
                       const NvAddress& remoteAddress,
                       const NvAddress& manualAddress,
                       const NvAddress& ipv6Address)
{
    if (address == localAddress) {
        return AppModel::tr("Local network");
    }
    if (address == remoteAddress) {
        return AppModel::tr("Remote network");
    }
    if (address == manualAddress) {
        return AppModel::tr("Manual");
    }
    if (address == ipv6Address) {
        return AppModel::tr("IPv6 network");
    }

    return AppModel::tr("Other network");
}
}

AppModel::AppModel(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(&m_BoxArtManager, &BoxArtManager::boxArtLoadComplete,
            this, &AppModel::handleBoxArtLoaded);
}

void AppModel::initialize(ComputerManager* computerManager, int computerIndex, bool showHiddenGames)
{
    const auto computers = computerManager->getComputers();
    initializeForHost(computerManager,
                      computerIndex >= 0 && computerIndex < computers.size() ? computers.at(computerIndex)->uuid : QString(),
                      showHiddenGames);
}

bool AppModel::initializeForHost(ComputerManager* computerManager, const QString& hostUuid, bool showHiddenGames)
{
    if (m_ComputerManager) {
        disconnect(m_ComputerManager, nullptr, this, nullptr);
    }
    updateAppList({});
    m_ComputerManager = computerManager;
    m_HostUuid = hostUuid;
    m_HostInstance = 0;
    m_CurrentGameId = 0;
    m_ShowHiddenGames = showHiddenGames;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &AppModel::handleComputerStateChanged);
    connect(m_ComputerManager, &ComputerManager::hostRemovalStarted,
            this, &AppModel::handleHostRemoval);

    const auto* host = m_ComputerManager->getComputerByUuid(m_HostUuid);
    if (!host) {
        return false;
    }
    m_HostInstance = host->instanceId();
    QReadLocker lock(&host->lock);
    m_CurrentGameId = host->currentGameId;
    const auto apps = host->appList;
    lock.unlock();
    updateAppList(apps);
    return true;
}

NvComputer* AppModel::computer() const
{
    auto* host = m_HostInstance ? m_ComputerManager->getComputerByUuid(m_HostUuid) : nullptr;
    return host && host->instanceId() == m_HostInstance ? host : nullptr;
}

bool AppModel::isAppRow(int row) const
{
    return row >= 0 && row < m_VisibleApps.size();
}

void AppModel::handleHostRemoval()
{
    if (m_HostInstance && !computer()) {
        m_HostInstance = 0;
        m_CurrentGameId = 0;
        updateAppList({});
        emit computerLost();
    }
}

int AppModel::getRunningAppId()
{
    return m_CurrentGameId;
}

QString AppModel::getRunningAppName()
{
    if (m_CurrentGameId != 0) {
        for (int i = 0; i < m_AllApps.count(); i++) {
            if (m_AllApps[i].id == m_CurrentGameId) {
                return m_AllApps[i].name;
            }
        }
    }

    return nullptr;
}

Session* AppModel::createSessionForApp(int appIndex, const QString& displayId)
{
    auto* host = computer();
    if (!host || !isAppRow(appIndex)) {
        return nullptr;
    }
    NvApp app = m_VisibleApps.at(appIndex);

    if (displayId == QStringLiteral("vdd")) {
        return new Session(host, app, nullptr, QString(), true);
    }
    if (!displayId.isEmpty()) {
        return new Session(host, app, nullptr, displayId, false);
    }

    return new Session(host, app);
}

int AppModel::getPhysicalDisplayMode() const
{
    auto* host = computer();
    if (!host) {
        return static_cast<int>(HostPhysicalDisplayMode::FollowHost);
    }
    QReadLocker lock(&host->lock);
    return static_cast<int>(host->physicalDisplayMode);
}

QVariantList AppModel::getDisplayList()
{
    QVariantList displays;

    auto* host = computer();
    if (!host) {
        return displays;
    }

    try {
        QReadLocker lock(&host->lock);
        if (host->activeAddress.isNull()) {
            return displays;
        }
        NvHTTP http(host);
        lock.unlock();
        displays = http.getDisplays();
    } catch (...) {
        qWarning() << "Failed to get display list";
    }

    return displays;
}

int AppModel::getDirectLaunchAppIndex()
{
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        if (m_VisibleApps[i].directLaunch) {
            return i;
        }
    }

    return -1;
}

int AppModel::rowCount(const QModelIndex &parent) const
{
    // For list models only the root node (an invalid parent) should return the list's size. For all
    // other (valid) parents, rowCount() should return 0 so that it does not become a tree model.
    if (parent.isValid())
        return 0;

    return m_VisibleApps.count();
}

QVariant AppModel::data(const QModelIndex &index, int role) const
{
    if (index.model() != this || index.column() != 0 || !isAppRow(index.row()))
        return QVariant();

    NvApp app = m_VisibleApps.at(index.row());

    switch (role)
    {
    case NameRole:
        return app.name;
    case RunningRole: {
        const auto* host = computer();
        if (!host) {
            return false;
        }
        QReadLocker lock(&host->lock);
        return host->currentGameId == app.id;
    }
    case BoxArtRole: {
        auto* host = computer();
        // FIXME: const-correctness
        return host ? const_cast<BoxArtManager&>(m_BoxArtManager).loadBoxArt(host, app) : QUrl();
    }
    case HiddenRole:
        return app.hidden;
    case AppIdRole:
        return app.id;
    case DirectLaunchRole:
        return app.directLaunch;
    case AppCollectorGameRole:
        return app.isAppCollectorGame;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> AppModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[RunningRole] = "running";
    names[BoxArtRole] = "boxart";
    names[HiddenRole] = "hidden";
    names[AppIdRole] = "appid";
    names[DirectLaunchRole] = "directLaunch";
    names[AppCollectorGameRole] = "appCollectorGame";

    return names;
}

void AppModel::quitRunningApp()
{
    if (auto* host = computer()) {
        m_ComputerManager->quitRunningApp(host);
    }
}

bool AppModel::isAppCurrentlyVisible(const NvApp& app)
{
    for (const NvApp& visibleApp : std::as_const(m_VisibleApps)) {
        if (app.id == visibleApp.id) {
            return true;
        }
    }

    return false;
}

QVector<NvApp> AppModel::getVisibleApps(const QVector<NvApp>& appList)
{
    QVector<NvApp> visibleApps;

    for (const NvApp& app : appList) {
        // Don't immediately hide games that were previously visible. This
        // allows users to easily uncheck the "Hide App" checkbox if they
        // check it by mistake.
        if (m_ShowHiddenGames || !app.hidden || isAppCurrentlyVisible(app)) {
            visibleApps.append(app);
        }
    }

    return visibleApps;
}

void AppModel::updateAppList(QVector<NvApp> newList)
{
    m_AllApps = newList;

    QVector<NvApp> newVisibleList = getVisibleApps(newList);

    // Preserve server-provided ordering by resetting the model
    // when the list content or order changes.
    if (m_VisibleApps != newVisibleList) {
        beginResetModel();
        m_VisibleApps = newVisibleList;
        endResetModel();
    }
}

void AppModel::setAppHidden(int appIndex, bool hidden)
{
    auto* host = computer();
    if (!host || !isAppRow(appIndex)) {
        return;
    }
    int appId = m_VisibleApps.at(appIndex).id;

    {
        QWriteLocker lock(&host->lock);

        for (NvApp& app : host->appList) {
            if (app.id == appId) {
                app.hidden = hidden;
                break;
            }
        }
    }

    m_ComputerManager->clientSideAttributeUpdated(host);
}

void AppModel::setAppDirectLaunch(int appIndex, bool directLaunch)
{
    auto* host = computer();
    if (!host || !isAppRow(appIndex)) {
        return;
    }
    int appId = m_VisibleApps.at(appIndex).id;

    {
        QWriteLocker lock(&host->lock);

        for (NvApp& app : host->appList) {
            if (directLaunch) {
                // We must clear direct launch from all other apps
                // to set it on the new app.
                app.directLaunch = app.id == appId;
            }
            else if (app.id == appId) {
                // If we're clearing direct launch, we're done once we
                // find our matching app ID.
                app.directLaunch = false;
                break;
            }
        }
    }

    m_ComputerManager->clientSideAttributeUpdated(host);
}

QVariantList AppModel::getConnectionAddresses()
{
    return buildConnectionAddressList(computer());
}

QVariantList AppModel::buildConnectionAddressList(NvComputer* computer)
{
    QVariantList addresses;
    if (!computer) {
        return addresses;
    }

    QVector<NvAddress> allAddresses = computer->uniqueAddresses();

    NvAddress localAddress;
    NvAddress remoteAddress;
    NvAddress manualAddress;
    NvAddress ipv6Address;
    NvAddress pinnedAddress;

    {
        QReadLocker lock(&computer->lock);
        localAddress = computer->localAddress;
        remoteAddress = computer->remoteAddress;
        manualAddress = computer->manualAddress;
        ipv6Address = computer->ipv6Address;
        pinnedAddress = computer->pinnedAddress;
    }

    // Add "Auto (default)" option
    QVariantMap autoItem;
    autoItem["address"] = "";
    autoItem["port"] = 0;
    autoItem["display"] = tr("Auto (default)");
    autoItem["type"] = tr("Automatic selection with fallback");
    // 没固定地址就是自动模式。这一位是弹窗预选的依据 —— 光看 activeAddress
    // 分不出「自动选中的」和「用户固定的」。
    autoItem["isActive"] = pinnedAddress.isNull();
    autoItem["isAuto"] = true;
    addresses.append(autoItem);

    for (const NvAddress& address : allAddresses) {
        QVariantMap item;
        item["address"] = address.address();
        item["port"] = static_cast<int>(address.port());
        item["display"] = address.toString();
        item["type"] = getAddressType(address, localAddress, remoteAddress, manualAddress, ipv6Address);
        // 具体条目只在「被固定」时算选中；自动模式下选中的是上面的「自动」项，
        // 实际生效的地址交给轮询，不在这里标。
        item["isActive"] = !pinnedAddress.isNull() && address == pinnedAddress;
        item["isAuto"] = false;
        item["isTested"] = computer->hasAddressTestSucceeded(address);
        addresses.append(item);
    }

    return addresses;
}

bool AppModel::hasMultipleConnectionAddresses()
{
    auto* host = computer();
    return host && host->uniqueAddresses().count() > 1;
}

bool AppModel::setActiveAddress(QString address, int port)
{
    auto* host = computer();
    if (!host || address.isEmpty() || port <= 0 || port > 65535) {
        return false;
    }

    NvAddress selectedAddress(address, static_cast<uint16_t>(port));

    // Verify the address is one of the known addresses
    bool found = false;
    for (const NvAddress& addr : host->uniqueAddresses()) {
        if (addr == selectedAddress) {
            found = true;
            break;
        }
    }
    if (!found) {
        qWarning() << "Address is not a known address:" << selectedAddress.toString();
        return false;
    }

    host->pinAddress(selectedAddress);

    return true;
}

bool AppModel::resetToAutomaticAddress()
{
    auto* host = computer();
    return host && host->resetToAutomaticAddress();
}

void AppModel::handleComputerStateChanged(NvComputer* computer)
{
    // Ignore updates for computers that aren't ours
    if (computer != this->computer()) {
        return;
    }

    QReadLocker lock(&computer->lock);
    // If the computer has gone offline or we've been unpaired,
    // signal the UI so we can go back to the PC view.
    if (computer->state == NvComputer::CS_OFFLINE ||
            computer->pairState == NvComputer::PS_NOT_PAIRED) {
        lock.unlock();
        emit computerLost();
        return;
    }

    // First, process additions/removals from the app list. This
    // is required because the new game may now be running, so
    // we can't check that first.
    const auto apps = computer->appList;
    lock.unlock();
    if (apps != m_AllApps) {
        updateAppList(apps);
    }
    forceSyncCurrentGame();
}

void AppModel::forceSyncCurrentGame()
{
    // Re-read currentGameId directly from the shared NvComputer state and
    // run the same dataChanged emit logic as handleComputerStateChanged
    // when it differs from our cache. This is a defensive self-heal for
    // cases where the polling thread updated NvComputer through a path
    // that didn't reach our slot (e.g. mDNS PendingAddTask fold or a
    // signal dropped due to receiver-side lifecycle timing).
    const auto* host = computer();
    if (!host) {
        return;
    }

    int currentGameId;
    {
        QReadLocker lock(&host->lock);
        currentGameId = host->currentGameId;
    }

    if (currentGameId == m_CurrentGameId) {
        return;
    }

    // Invalidate the running state of the newly running game
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        if (m_VisibleApps[i].id == currentGameId) {
            emit dataChanged(createIndex(i, 0),
                             createIndex(i, 0),
                             QVector<int>() << RunningRole);
            break;
        }
    }

    // Invalidate the running state of the previously running game (if any)
    if (m_CurrentGameId != 0) {
        for (int i = 0; i < m_VisibleApps.count(); i++) {
            if (m_VisibleApps[i].id == m_CurrentGameId) {
                emit dataChanged(createIndex(i, 0),
                                 createIndex(i, 0),
                                 QVector<int>() << RunningRole);
                break;
            }
        }
    }

    m_CurrentGameId = currentGameId;
}

void AppModel::handleBoxArtLoaded(NvComputer* computer, NvApp app, QUrl /* image */)
{
    if (computer != this->computer()) {
        return;
    }

    int index = m_VisibleApps.indexOf(app);

    // Make sure we're not delivering a callback to an app that's already been removed
    if (index >= 0) {
        // Let our view know the box art data has changed for this app
        emit dataChanged(createIndex(index, 0),
                         createIndex(index, 0),
                         QVector<int>() << BoxArtRole);
    }
    else {
        qWarning() << "App not found for box art callback:" << app.name;
    }
}
