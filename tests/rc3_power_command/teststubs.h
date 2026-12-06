#pragma once

#include "backend/nvcomputer.h"
#include "gui/desktoplaunchcontroller.h"

#include <QMap>
#include <QString>
#include <QStringList>

namespace PowerTestStubs {

void reset();
void registerDesktopHost(const QString& uuid, const NvComputer& computer);
QStringList visitedUuids();

class DesktopBackend final : public DesktopLaunchBackend
{
public:
    struct Counts {
        int sessions = 0;
        int launches = 0;
        int resumes = 0;
        int rtsp = 0;
        int liStartConnection = 0;
    };

    std::optional<Host> host(const QString& uuid) override;
    void setDiscovering(bool) override {}
    QString generatePin() override { return {}; }
    void pair(const QString&, quint64, const QString&, std::function<void(Failure)>) override;
    void fetch(const QString& uuid, quint64, std::function<void(Catalogue)> completed) override;
    void cancelWork() override {}
    QString localSessionHostUuid() override;
    QObject* localSessionForPower(const QString& uuid) override;
    void foregroundSession(const QString&) override {}
    QObject* createSession(const QString& uuid, quint64, const NvApp&, const QString&,
                           std::optional<bool>, int runningAppId) override;
    void invalidatePreparedSession(QObject* session) override;

    void setOnline(const QString& uuid, bool online);
    void initializeSession();
    void startSession();
    void requestPowerDisconnect(QObject* session, const PowerDisconnectIntent::DisconnectRequest& request,
                                PowerDisconnectIntent::Completion completion);
    void finishDisconnect();
    void retryInterruptedSession(qint64 elapsedMs, const QString& uuid, quint64 generation);

    QHash<QString, bool> online;
    QHash<QString, Counts> counts;
    QPointer<QObject> session;
    QString sessionHost;
    bool initialized = false;
    bool disconnecting = false;
    int teardownStarts = 0;
    bool resumeOnNextLaunch = false;
    bool deferFetch = false;
    std::function<void(Catalogue)> fetchReply;
    QVector<PowerDisconnectIntent::DisconnectRequest> disconnectRequests;

private:
    void startProtocol(const QString& uuid, bool resume);

    quint64 m_SessionGeneration = 0;
    bool m_Resume = false;
    PowerDisconnectIntent::Completion m_DisconnectCompletion;
};

} // namespace PowerTestStubs
