#include "desktoplaunchcontroller.h"

#include <QUrl>

namespace {
QString settingsKey(const QString& uuid, const QString& field)
{
    return QStringLiteral("DesktopLaunch/%1/%2").arg(QString::fromLatin1(QUrl::toPercentEncoding(uuid)), field);
}
}

DesktopLaunchController::DesktopLaunchController(DesktopLaunchBackend* backend, QSettings* settings,
                                                 QObject* parent, int timeoutMs)
    : QObject(parent), m_Backend(backend), m_Settings(settings), m_TimeoutMs(timeoutMs)
{
    m_Timer.setSingleShot(true);
    connect(&m_Timer, &QTimer::timeout, this, [this] { fail(TimedOut, tr("Desktop launch timed out.")); });
    connect(backend, &DesktopLaunchBackend::hostsChanged, this, [this] {
        if (m_State == Discovering || m_State == Pairing || m_State == Refreshing || m_State == AwaitingSelection ||
                (m_State == Starting && !m_SessionInitializing)) {
            inspectHost();
        }
    });
    connect(backend, &DesktopLaunchBackend::sessionInitializing, this, [this](QObject* session) {
        if (session == m_Session) {
            m_SessionInitializing = true;
            m_Timer.stop();
        }
    });
    connect(backend, &DesktopLaunchBackend::sessionConnected, this, [this](QObject* session) {
        if (session == m_Session && canStartPreparedSession(m_HostUuid, m_Token)) {
            setState(Streaming);
        }
    });
    connect(backend, &DesktopLaunchBackend::sessionHostBusy, this, [this](QObject* session, const QString& detail) {
        if (session == m_Session && canStartPreparedSession(m_HostUuid, m_Token)) {
            emit failed(m_HostUuid, m_Token, HostBusy, detail);
        }
    });
    connect(backend, &DesktopLaunchBackend::sessionEnded, this, [this](QObject* session) {
        if (session == m_Session) {
            reset();
        }
    });
}

void DesktopLaunchController::launchDesktopForHost(const QString& uuid, const QString& displayName,
                                                   const QVariant& useVdd)
{
    launch(uuid, displayName, useVdd, std::nullopt);
}

QString DesktopLaunchController::automaticReconnectGeneration(const QString& uuid) const
{
    const auto intent = PowerDisconnectIntent::state(uuid);
    return intent.blocked || uuid.isEmpty() ? QString() : QString::number(intent.generation);
}

bool DesktopLaunchController::canReconnectAutomatically(const QString& uuid, const QString& generation) const
{
    bool valid = false;
    const auto value = generation.toULongLong(&valid);
    return valid && PowerDisconnectIntent::allowsAutomaticConnection(uuid, value);
}

void DesktopLaunchController::launchAutomaticReconnect(const QString& uuid, const QString& generation,
                                                       const QString& displayName, const QVariant& useVdd)
{
    bool valid = false;
    const auto value = generation.toULongLong(&valid);
    if (valid) {
        launch(uuid, displayName, useVdd, value);
    }
}

bool DesktopLaunchController::canStartPreparedSession(const QString& uuid, qulonglong token) const
{
    return isCurrent(uuid, token, Starting);
}

void DesktopLaunchController::launch(const QString& uuid, const QString& displayName, const QVariant& useVdd,
                                     std::optional<quint64> automaticGeneration)
{
    if (uuid.isEmpty()) {
        emit failed(uuid, m_Token, HostRemoved, tr("The selected host was removed."));
        return;
    }
    if (automaticGeneration && !PowerDisconnectIntent::allowsAutomaticConnection(uuid, *automaticGeneration)) {
        return;
    }
    const auto intent = PowerDisconnectIntent::state(uuid);
    if (!automaticGeneration && intent.blocked &&
            (intent.powerInProgress || (m_State != Idle && uuid == m_HostUuid) ||
             m_Backend->localSessionHostUuid() == uuid)) {
        emit failed(uuid, m_Token, LocalSessionBusy, tr("Wait for the power operation and local disconnect to finish."));
        return;
    }
    if (m_State != Idle && uuid == m_HostUuid) {
        if (m_State == AwaitingSelection) {
            refresh(m_Token);
        } else {
            m_Backend->foregroundSession(uuid);
            emit requestCoalesced(uuid, m_Token);
        }
        return;
    }
    if (checkLocalSession(uuid)) {
        return;
    }
    if (m_State == Starting || m_State == Streaming) {
        emit failed(uuid, m_Token, LocalSessionBusy, tr("This client is already starting a stream."));
        return;
    }
    const auto generation = automaticGeneration ? automaticGeneration : PowerDisconnectIntent::beginExplicitConnection(uuid);
    if (!generation) {
        return;
    }
    m_PowerGeneration = *generation;
    if (useVdd.isValid() && !useVdd.isNull()) {
        begin(uuid, displayName, useVdd.toBool());
    } else if (displayName == QStringLiteral("vdd")) {
        begin(uuid, QString(), true);
    } else {
        begin(uuid, displayName, displayName.isEmpty() ? std::nullopt : std::optional<bool>(false));
    }
}

void DesktopLaunchController::begin(const QString& uuid, const QString& displayName, std::optional<bool> useVdd,
                                    const DesktopResolver::Selection& selection)
{
    m_Backend->cancelWork();
    m_HostUuid = uuid;
    m_HostInstance = 0;
    m_DisplayName = displayName;
    m_UseVdd = useVdd;
    m_ManualSelection = selection;
    const auto token = ++m_Token;
    m_State = Discovering;
    m_Timer.start(m_TimeoutMs);
    emit requestChanged();
    if (isCurrent(uuid, token, Discovering)) {
        inspectHost();
    }
}

void DesktopLaunchController::inspectHost()
{
    if (!PowerDisconnectIntent::allowsAutomaticConnection(m_HostUuid, m_PowerGeneration)) {
        return;
    }
    const auto host = m_Backend->host(m_HostUuid);
    if (!host || (m_HostInstance && host->instance != m_HostInstance)) {
        fail(HostRemoved, tr("The selected host was removed."));
        return;
    }
    m_HostInstance = host->instance;
    if (host->availability == DesktopLaunchBackend::Host::Offline) {
        const auto uuid = m_HostUuid;
        const auto token = m_Token;
        fail(Offline, tr("The host is offline."));
        emit hostOffline(uuid, token, host->wakeable);
        return;
    }
    if (m_State != Discovering) {
        return;
    }
    if (host->availability == DesktopLaunchBackend::Host::Unknown) {
        m_Backend->setDiscovering(true);
        return;
    }
    if (!host->supported) {
        fail(UnsupportedServer, tr("The host server version is unsupported."));
        return;
    }
    if (host->paired) {
        fetchApps();
        return;
    }

    const auto uuid = m_HostUuid;
    const auto token = m_Token;
    const auto pin = m_Backend->generatePin();
    setState(Pairing);
    if (!isCurrent(uuid, token, Pairing)) {
        return;
    }
    m_Timer.start(m_TimeoutMs);
    m_Backend->pair(uuid, host->instance, pin, [this, uuid, token](DesktopLaunchBackend::Failure result) {
        if (!isCurrent(uuid, token, Pairing)) {
            return;
        }
        if (result.error != None) {
            fail(result.error, result.detail);
            return;
        }
        inspectHost();
        if (isCurrent(uuid, token, Pairing)) {
            fetchApps();
        }
    });
    if (isCurrent(uuid, token, Pairing)) {
        emit pairingPin(uuid, token, pin);
    }
}

void DesktopLaunchController::fetchApps()
{
    const auto uuid = m_HostUuid;
    const auto token = m_Token;
    setState(Refreshing);
    if (!isCurrent(uuid, token, Refreshing)) {
        return;
    }
    m_Timer.start(m_TimeoutMs);
    m_Backend->fetch(uuid, m_HostInstance, [this, uuid, token](DesktopLaunchBackend::Catalogue catalogue) {
        if (!isCurrent(uuid, token, Refreshing)) {
            return;
        }
        inspectHost();
        if (!isCurrent(uuid, token, Refreshing)) {
            return;
        }
        if (catalogue.failure.error == FetchFailed) {
            requireSelection(FetchFailed, {}, catalogue.failure.detail);
            return;
        }
        if (catalogue.failure.error != None) {
            fail(catalogue.failure.error, catalogue.failure.detail);
            return;
        }

        using Status = DesktopResolver::Status;
        const bool manual = !m_ManualSelection.hostUuid.isEmpty();
        const auto result = manual && !catalogue.apps.isEmpty() ?
                DesktopResolver::resolveSelection(uuid, m_ManualSelection, catalogue.apps) :
                DesktopResolver::resolve(uuid, loadSelection(), catalogue.apps);
        switch (result.status) {
        case Status::EmptyAppList:
            requireSelection(EmptyAppList, {}, tr("The host returned an empty application list."));
            return;
        case Status::NotFound:
            requireSelection(manual ? InvalidSelection : DesktopNotFound, catalogue.apps,
                             tr("No matching desktop application was found."));
            return;
        case Status::Ambiguous:
            requireSelection(Ambiguous, catalogue.apps, tr("More than one application matches the desktop."));
            return;
        case Status::FetchFailed:
            requireSelection(FetchFailed, {}, tr("Could not refresh the host application list."));
            return;
        case Status::Found:
            break;
        }
        if (manual && !saveSelection(result.app)) {
            fail(SettingsWriteFailed, tr("Could not save the desktop selection."));
            return;
        }
        if (manual) {
            emit selectionSaved(uuid, token, result.app.id, result.app.name);
            if (!isCurrent(uuid, token, Refreshing)) {
                return;
            }
        }
        if (catalogue.busy && catalogue.runningAppId != result.app.id) {
            fail(HostBusy, tr("The host is busy with another application or client."));
            return;
        }
        const QString local = m_Backend->localSessionHostUuid();
        if (!local.isEmpty()) {
            reset();
            if (local == uuid) {
                m_Backend->foregroundSession(uuid);
                emit requestCoalesced(uuid, token);
            } else {
                emit failed(uuid, token, LocalSessionBusy, tr("This client already has a stream on another host."));
            }
            return;
        }

        const int runningAppId = catalogue.busy ? catalogue.runningAppId : 0;
        auto* session = m_Backend->createSession(uuid, m_HostInstance, result.app, m_DisplayName, m_UseVdd, runningAppId);
        if (!session) {
            fail(SessionUnavailable, tr("The selected host changed before the session could be started."));
            return;
        }
        session->setParent(this);
        m_Session = session;
        m_Timer.start(m_TimeoutMs);
        setState(Starting);
        if (isCurrent(uuid, token, Starting)) {
            emit sessionReady(uuid, token, session, result.app.name, runningAppId != 0);
        }
    });
}

void DesktopLaunchController::refresh(qulonglong token)
{
    if (isCurrent(m_HostUuid, token, AwaitingSelection)) {
        begin(hostUuid(), m_DisplayName, m_UseVdd);
    }
}

void DesktopLaunchController::specifyDesktop(qulonglong token, int appId, const QString& appName)
{
    if (isCurrent(m_HostUuid, token, AwaitingSelection)) {
        // Passing 0 selects by name. A blank title with a positive ID selects by ID.
        const QString name = appId > 0 && appName.isEmpty() ? QString() : appName;
        begin(hostUuid(), m_DisplayName, m_UseVdd, {m_HostUuid, appId, name});
    }
}

void DesktopLaunchController::cancel(qulonglong token)
{
    if (token == m_Token && m_State != Idle && m_State != Streaming && !m_SessionInitializing) {
        fail(Cancelled, tr("Desktop launch was cancelled."));
    }
}

QString DesktopLaunchController::activeSessionHostUuid() const
{
    if ((m_State == Starting || m_State == Streaming) && !m_HostUuid.isEmpty()) {
        return m_HostUuid;
    }
    return m_Backend ? m_Backend->localSessionHostUuid() : QString();
}

void DesktopLaunchController::foregroundActiveSession()
{
    const QString uuid = activeSessionHostUuid();
    if (!uuid.isEmpty() && m_Backend) {
        m_Backend->foregroundSession(uuid);
    }
}

void DesktopLaunchController::disconnectActiveSession()
{
    const QString uuid = activeSessionHostUuid();
    if (!uuid.isEmpty() && m_Backend) {
        m_Backend->disconnectSession(uuid);
    }
}

void DesktopLaunchController::setPowerSessionDisconnectHandler(PowerDisconnectIntent::SessionDisconnectHandler handler)
{
    m_PowerSessionDisconnect = std::move(handler);
}

void DesktopLaunchController::preparePowerDisconnect(const PowerDisconnectIntent::DisconnectRequest& request,
                                                     PowerDisconnectIntent::Completion completion)
{
    const auto intent = PowerDisconnectIntent::state(request.hostUuid);
    if (request.reason != PowerDisconnectIntent::DisconnectReason::PowerAction ||
            !intent.powerInProgress || intent.generation != request.generation) {
        completion(false);
        return;
    }

    emit powerIntentPublished(request.hostUuid);
    QPointer<QObject> target;
    if (request.hostUuid == m_HostUuid) {
        if (m_Session && (m_SessionInitializing || m_State == Streaming)) {
            target = m_Session;
            m_Timer.stop();
            m_Backend->cancelWork();
        } else {
            // Includes a prepared Session which has not entered initialize().
            reset();
        }
    }
    if (!target) {
        target = m_Backend->localSessionForPower(request.hostUuid);
    }
    if (!target) {
        completion(m_Backend->localSessionHostUuid() != request.hostUuid);
        return;
    }
    const auto disconnect = m_PowerSessionDisconnect;
    if (!disconnect) {
        completion(false);
        return;
    }
    QPointer<DesktopLaunchController> self(this);
    disconnect(target, request, [self, target, completion = std::move(completion)](bool disconnected) {
        if (!self) {
            completion(false);
            return;
        }
        // Let the existing sessionEnded/QML teardown handlers process the
        // completion signal before dispatching the remote command.
        QMetaObject::invokeMethod(self, [self, target, disconnected, completion] {
            if (disconnected && target && target == self->m_Session) {
                self->reset();
            }
            completion(disconnected);
        }, Qt::QueuedConnection);
    });
}

QVariantMap DesktopLaunchController::getSavedDesktopSelection(const QString& hostUuid) const
{
    QVariantMap result;
    if (hostUuid.isEmpty() || !m_Settings) {
        result.insert(QStringLiteral("appId"), 0);
        result.insert(QStringLiteral("appName"), QString());
        return result;
    }
    result.insert(QStringLiteral("appId"),
                  m_Settings->value(settingsKey(hostUuid, QStringLiteral("customDesktopAppId")), 0).toInt());
    result.insert(QStringLiteral("appName"),
                  m_Settings->value(settingsKey(hostUuid, QStringLiteral("customDesktopAppName")), QString()).toString());
    return result;
}

bool DesktopLaunchController::saveCustomDesktopSelection(const QString& hostUuid, int appId, const QString& appName)
{
    if (hostUuid.isEmpty() || !m_Settings) {
        return false;
    }
    const QString trimmedName = appName.trimmed();
    if (appId <= 0 && trimmedName.isEmpty()) {
        m_Settings->remove(settingsKey(hostUuid, QStringLiteral("customDesktopAppId")));
        m_Settings->remove(settingsKey(hostUuid, QStringLiteral("customDesktopAppName")));
    } else {
        m_Settings->setValue(settingsKey(hostUuid, QStringLiteral("customDesktopAppId")), appId > 0 ? appId : 0);
        m_Settings->setValue(settingsKey(hostUuid, QStringLiteral("customDesktopAppName")), trimmedName);
    }
    m_Settings->sync();
    return m_Settings->status() == QSettings::NoError;
}

void DesktopLaunchController::requireSelection(Error reason, const QVector<NvApp>& apps, const QString& detail)
{
    QVariantList choices;
    for (const auto& app : apps) {
        choices.append(QVariantMap{{QStringLiteral("id"), app.id}, {QStringLiteral("name"), app.name}});
    }
    const auto uuid = m_HostUuid;
    const auto token = m_Token;
    m_Timer.stop();
    setState(AwaitingSelection);
    emit failed(uuid, token, reason, detail);
    if (isCurrent(uuid, token, AwaitingSelection)) {
        emit selectionRequired(uuid, token, reason, choices);
    }
}

void DesktopLaunchController::setState(State state)
{
    if (m_State == Discovering && state != Discovering) {
        m_Backend->setDiscovering(false);
    }
    m_State = state;
    emit requestChanged();
}

void DesktopLaunchController::reset()
{
    m_Timer.stop();
    m_Backend->cancelWork();
    if (m_Session) {
        if (!m_SessionInitializing) {
            m_Backend->invalidatePreparedSession(m_Session);
        }
        m_Session->deleteLater();
        m_Session.clear();
    }
    m_SessionInitializing = false;
    m_HostUuid.clear();
    setState(Idle);
}

void DesktopLaunchController::fail(Error error, const QString& detail)
{
    const auto uuid = m_HostUuid;
    const auto token = m_Token;
    reset();
    emit failed(uuid, token, error, detail);
}

bool DesktopLaunchController::checkLocalSession(const QString& uuid)
{
    const QString local = m_Backend->localSessionHostUuid();
    if (local.isEmpty()) {
        return false;
    }
    if (local == uuid) {
        m_Backend->foregroundSession(uuid);
        emit requestCoalesced(uuid, m_Token);
    } else {
        emit failed(uuid, m_Token, LocalSessionBusy, tr("This client already has a stream on another host."));
    }
    return true;
}

bool DesktopLaunchController::isCurrent(const QString& uuid, qulonglong token, State state) const
{
    return m_Token == token && m_HostUuid == uuid && m_State == state &&
            PowerDisconnectIntent::allowsAutomaticConnection(uuid, m_PowerGeneration);
}

DesktopResolver::Selection DesktopLaunchController::loadSelection() const
{
    const auto id = m_Settings->value(settingsKey(m_HostUuid, QStringLiteral("customDesktopAppId"))).toInt();
    const auto key = settingsKey(m_HostUuid, QStringLiteral("customDesktopAppName"));
    QString name;
    if (m_Settings->contains(key)) {
        name = m_Settings->value(key, QStringLiteral("")).toString();
        if (name.isNull()) {
            name = QStringLiteral("");
        }
    }
    return {m_HostUuid, id, name};
}

bool DesktopLaunchController::saveSelection(const NvApp& app)
{
    const int id = m_ManualSelection.appId > 0 ? app.id : 0;
    m_Settings->setValue(settingsKey(m_HostUuid, QStringLiteral("customDesktopAppId")), id);
    m_Settings->setValue(settingsKey(m_HostUuid, QStringLiteral("customDesktopAppName")), app.name);
    m_Settings->sync();
    return m_Settings->status() == QSettings::NoError;
}
