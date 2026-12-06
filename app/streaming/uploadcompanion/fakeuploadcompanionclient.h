#pragma once

#include "uploadcompanionclient.h"

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QSet>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

namespace UploadCompanion {

// Controllable in-memory fake/mock companion client for unit tests and card-C
// controller integration tests (rc3_file_transfer). Never replaces real loopback
// mTLS verification in rc5_upload_transport.
class FakeUploadCompanionClient : public IUploadCompanionClient
{
public:
    struct CommittedFile
    {
        QString mappingId;
        QString finalPath;
        QByteArray data;
        QString sha256;
    };

    struct Behavior
    {
        bool available = true;
        int probeDelayMs = 0;
        CompanionErrorKind forcedProbeError = CompanionErrorKind::None;
        QString forcedProbeErrorMessage;
        int protocolVersion = kProtocolVersion;
        QStringList features = Protocol::requiredCoreFeatures();
        QStringList writableMappingIds = {QStringLiteral("m1")};
        quint32 maxChunkBytes = 256 * 1024;
        QString mappingRevision = QStringLiteral("rev-1");

        // Optional fault injection counters/switches:
        bool dropNextChunkAck = false;
        bool dropNextCommitResponse = false;
        bool failStatusAfterDroppedCommit = false;
        bool commitStillPersistsOnDroppedResponse = true;
        int chunkDelayMs = 0;

        // Pre-existing paths per mappingId to trigger server-side rename/fail conflict handling.
        QHash<QString, QSet<QString>> existingPathsByMapping;
    };

    struct CallCounters
    {
        int probeCalls = 0;
        int mkdirCalls = 0;
        int createUploadCalls = 0;
        int putChunkCalls = 0;
        int getStatusCalls = 0;
        int commitCalls = 0;
        int cancelCalls = 0;
        int cacheClears = 0;
    };

    explicit FakeUploadCompanionClient(Behavior behavior = {});
    ~FakeUploadCompanionClient() override = default;

    void setBehavior(const Behavior& behavior);
    Behavior behavior() const;
    CallCounters counters() const;

    QList<CommittedFile> committedFiles() const;
    QStringList createdDirectories(const QString& mappingId) const;
    QStringList cancelledUploadIds() const;

    void bindTarget(const CompanionHostTarget& target,
                    const CompanionClientIdentity& identity) override;
    QString boundHostUuid() const override;
    quint64 boundGeneration() const override;
    void clearConnectionCache() override;

    CapabilityResponse probeCapability(
        const ProbeOptions& options = {},
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    MkdirResponse createDirectory(
        const MkdirRequest& request,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    CreateUploadResponse createUpload(
        const CreateUploadRequest& request,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    PutChunkResponse uploadChunk(
        const QString& uploadId,
        quint64 offset,
        const QByteArray& chunkData,
        int idleTimeoutMs = kDefaultChunkIdleTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    UploadStatusResponse getUploadStatus(
        const QString& uploadId,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    CommitUploadResponse commitUpload(
        const QString& uploadId,
        const CommitUploadRequest& request,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    CancelUploadResponse cancelUpload(
        const QString& uploadId,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) override;

    // Convenience factory returning a shared_ptr to the same fake client (or newly created ones).
    static UploadCompanionClientFactory factoryForSharedInstance(
        const std::shared_ptr<FakeUploadCompanionClient>& sharedClient);

    static UploadCompanionClientFactory factoryFromBehavior(
        std::function<Behavior(const CompanionHostTarget&)> behaviorProvider);

private:
    struct UploadSession
    {
        QString id;
        QString mappingId;
        QString parentPath;
        QString name;
        QString conflictPolicy;
        quint64 declaredSize = 0;
        quint64 nextOffset = 0;
        QString state = QStringLiteral("open");
        QString finalPath;
        QString sha256;
        QByteArray buffer;
        QString createRequestId;
        QString commitRequestId;
    };

    bool sleepWithCancel(int delayMs,
                         int budgetMs,
                         const std::shared_ptr<std::atomic_bool>& cancelFlag,
                         bool* timedOut) const;
    QString allocateUniquePathLocked(const QString& mappingId,
                                     const QString& parentPath,
                                     const QString& name,
                                     bool isDirectory);

    mutable QMutex m_Mutex;
    Behavior m_Behavior;
    CallCounters m_Counters;
    CompanionHostTarget m_Target;
    CompanionClientIdentity m_Identity;
    QHash<QString, UploadSession> m_Sessions;
    QHash<QString, QString> m_CreateRequestToUploadId;
    QHash<QString, MkdirResponse> m_MkdirRequestCache;
    QHash<QString, QStringList> m_CreatedDirsByMapping;
    QList<CommittedFile> m_CommittedFiles;
    QStringList m_CancelledUploadIds;
    quint64 m_NextSessionSeq = 1;
};

} // namespace UploadCompanion
