#pragma once

#include "backend/desktopresolver.h"
#include "powerdisconnectintent.h"

#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QVariant>
#include <functional>

class DesktopLaunchBackend;

class DesktopLaunchController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY requestChanged)
    Q_PROPERTY(QString hostUuid READ hostUuid NOTIFY requestChanged)
    Q_PROPERTY(qulonglong requestToken READ requestToken NOTIFY requestChanged)
    Q_PROPERTY(QString activeSessionHostUuid READ activeSessionHostUuid NOTIFY requestChanged)
    Q_PROPERTY(bool sessionConnected READ isSessionConnected NOTIFY requestChanged)

public:
    enum State { Idle, Discovering, Pairing, Refreshing, AwaitingSelection, Starting, Streaming };
    Q_ENUM(State)

    enum Error {
        None, HostRemoved, Offline, UnsupportedServer, Cancelled, TimedOut,
        CertificateMismatch, PairingFailed, FetchFailed, EmptyAppList, DesktopNotFound,
        Ambiguous, InvalidSelection, SettingsWriteFailed, HostBusy, LocalSessionBusy,
        HostChanged, SessionUnavailable
    };
    Q_ENUM(Error)

    explicit DesktopLaunchController(DesktopLaunchBackend* backend, QSettings* settings,
                                     QObject* parent = nullptr, int timeoutMs = 120000);

    State state() const { return m_State; }
    QString hostUuid() const { return m_HostUuid; }
    qulonglong requestToken() const { return m_Token; }
    QString activeSessionHostUuid() const;
    bool isSessionConnected() const { return m_State == Streaming; }

    Q_INVOKABLE void launchDesktopForHost(const QString& hostUuid, const QString& launchDisplayName = {},
                                          const QVariant& launchUseVdd = {});
    Q_INVOKABLE QString automaticReconnectGeneration(const QString& hostUuid) const;
    Q_INVOKABLE bool canReconnectAutomatically(const QString& hostUuid, const QString& generation) const;
    Q_INVOKABLE void launchAutomaticReconnect(const QString& hostUuid, const QString& generation,
                                             const QString& launchDisplayName, const QVariant& launchUseVdd);
    Q_INVOKABLE bool canStartPreparedSession(const QString& hostUuid, qulonglong requestToken) const;
    Q_INVOKABLE void refresh(qulonglong requestToken);
    Q_INVOKABLE void specifyDesktop(qulonglong requestToken, int appId, const QString& appName);
    Q_INVOKABLE void cancel(qulonglong requestToken);
    Q_INVOKABLE void foregroundActiveSession();
    Q_INVOKABLE void disconnectActiveSession();
    Q_INVOKABLE QVariantMap getSavedDesktopSelection(const QString& hostUuid) const;
    Q_INVOKABLE bool saveCustomDesktopSelection(const QString& hostUuid, int appId, const QString& appName);
    void setPowerSessionDisconnectHandler(PowerDisconnectIntent::SessionDisconnectHandler handler);
    void preparePowerDisconnect(const PowerDisconnectIntent::DisconnectRequest& request,
                                PowerDisconnectIntent::Completion completion);

signals:
    void requestChanged();
    void powerIntentPublished(const QString& hostUuid);
    void pairingPin(const QString& hostUuid, qulonglong requestToken, const QString& pin);
    void hostOffline(const QString& hostUuid, qulonglong requestToken, bool wakeable);
    void failed(const QString& hostUuid, qulonglong requestToken, Error error, const QString& detail);
    void selectionRequired(const QString& hostUuid, qulonglong requestToken, Error reason,
                           const QVariantList& apps);
    void selectionSaved(const QString& hostUuid, qulonglong requestToken, int appId, const QString& appName);
    void requestCoalesced(const QString& hostUuid, qulonglong requestToken);
    // Push the existing StreamSegue with this Session, appName and isResume.
    void sessionReady(const QString& hostUuid, qulonglong requestToken, QObject* session,
                      const QString& appName, bool isResume);

private:
    void launch(const QString& hostUuid, const QString& displayName, const QVariant& useVdd,
                std::optional<quint64> automaticGeneration);
    void begin(const QString& hostUuid, const QString& displayName, std::optional<bool> useVdd,
               const DesktopResolver::Selection& selection = {});
    void inspectHost();
    void fetchApps();
    void requireSelection(Error reason, const QVector<NvApp>& apps, const QString& detail = {});
    void setState(State state);
    void reset();
    void fail(Error error, const QString& detail = {});
    bool checkLocalSession(const QString& uuid);
    bool isCurrent(const QString& uuid, qulonglong token, State state) const;
    DesktopResolver::Selection loadSelection() const;
    bool saveSelection(const NvApp& app);

    DesktopLaunchBackend* m_Backend;
    QSettings* m_Settings;
    QTimer m_Timer;
    int m_TimeoutMs;
    State m_State = Idle;
    QString m_HostUuid;
    qulonglong m_Token = 0;
    quint64 m_PowerGeneration = 0;
    quint64 m_HostInstance = 0;
    QString m_DisplayName;
    std::optional<bool> m_UseVdd;
    DesktopResolver::Selection m_ManualSelection;
    QPointer<QObject> m_Session;
    bool m_SessionInitializing = false;
    PowerDisconnectIntent::SessionDisconnectHandler m_PowerSessionDisconnect;
};

class DesktopLaunchBackend : public QObject
{
    Q_OBJECT
public:
    using Error = DesktopLaunchController::Error;
    struct Host {
        enum Availability { Unknown, Offline, Online } availability;
        quint64 instance;
        bool paired;
        bool supported;
        bool wakeable;
    };
    struct Failure {
        Error error = DesktopLaunchController::None;
        QString detail;
    };
    struct Catalogue {
        Failure failure;
        QVector<NvApp> apps;
        bool busy = false;
        int runningAppId = 0;
    };

    using QObject::QObject;
    virtual std::optional<Host> host(const QString& uuid) = 0;
    virtual void setDiscovering(bool active) = 0;
    virtual QString generatePin() = 0;
    virtual void pair(const QString& uuid, quint64 instance, const QString& pin,
                      std::function<void(Failure)> completed) = 0;
    virtual void fetch(const QString& uuid, quint64 instance, std::function<void(Catalogue)> completed) = 0;
    virtual void cancelWork() = 0;
    virtual QString localSessionHostUuid() = 0;
    virtual QObject* localSessionForPower(const QString& /*uuid*/) { return nullptr; }
    virtual void foregroundSession(const QString& uuid) = 0;
    virtual void disconnectSession(const QString& /*uuid*/) {}
    virtual QObject* createSession(const QString& uuid, quint64 instance, const NvApp& app,
                                   const QString& displayName, std::optional<bool> useVdd,
                                   int runningAppId) = 0;
    virtual void invalidatePreparedSession(QObject* session) = 0;

signals:
    void hostsChanged();
    void sessionInitializing(QObject* session);
    void sessionConnected(QObject* session);
    void sessionHostBusy(QObject* session, const QString& detail);
    void sessionEnded(QObject* session);
};
