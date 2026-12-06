#pragma once

#include "uploadcompanionclient.h"

#include <QHash>
#include <QList>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QWaitCondition>

#include <atomic>
#include <functional>
#include <memory>

namespace UploadCompanion {

enum class UploadItemKind
{
    File,
    Directory
};

enum class UploadItemState
{
    Queued,
    Scanning,
    Uploading,
    Committed,
    PendingVerify,
    Failed,
    Cancelled,
    Skipped
};

QString uploadItemStateToString(UploadItemState state);

struct SkippedLocalItem
{
    QString localPath;
    QString relativePath;
    QString reason;
};

struct UploadSubItemResult
{
    UploadItemKind kind = UploadItemKind::File;
    QString localPath;
    QString requestedRelativePath;
    QString remotePath;
    quint64 size = 0;
    quint64 bytesConfirmed = 0;
    QString sha256;
    UploadItemState state = UploadItemState::Queued;
    CompanionError error;
};

struct UploadProgressSnapshot
{
    QString taskId;
    quint64 generation = 0;
    QString mappingId;
    QString targetParentPath;
    UploadItemState state = UploadItemState::Queued;
    quint64 bytesConfirmed = 0;
    quint64 totalBytes = 0;
    int itemsCompleted = 0;
    int itemsTotal = 0;
    int itemsFailed = 0;
    int itemsPendingVerify = 0;
    int itemsSkipped = 0;
    QString currentLocalPath;
    QString currentRemotePath;
    QString lastCommittedRemotePath;
    CompanionError lastError;
};

struct UploadEngineMetrics
{
    quint64 peakReadBufferBytes = 0;
    int maxInFlightChunks = 0;
    quint64 totalChunksSent = 0;
    int offsetConflictsResolved = 0;
    int statusVerifyCalls = 0;
    int cancelDeletesIssued = 0;
};

struct UploadTaskRequest
{
    QString taskId;
    quint64 generation = 0;
    QString mappingId;
    QString remoteParentPath;
    QString mappingRevision;
    QStringList localPaths;
    quint32 maxChunkBytes = kDefaultMaxChunkBytes;
    QString conflictPolicy = QStringLiteral("rename");       // "rename" | "fail"
    QString topDirConflictPolicy = QStringLiteral("rename"); // "rename" | "fail"
    int maxConflictRetries = 4;
    int maxVerifyAttempts = 2;
    int controlTimeoutMs = kDefaultControlTimeoutMs;
    int chunkIdleTimeoutMs = kDefaultChunkIdleTimeoutMs;
    int cancelDeleteTimeoutMs = 3000;
    int maxDirectoryItems = 100000;
};

struct UploadTaskResult
{
    QString taskId;
    quint64 generation = 0;
    UploadItemState finalState = UploadItemState::Failed;
    quint64 bytesConfirmed = 0;
    quint64 totalBytes = 0;
    int filesCommitted = 0;
    int directoriesCreated = 0;
    int itemsFailed = 0;
    int itemsPendingVerify = 0;
    QList<UploadSubItemResult> items;
    QList<SkippedLocalItem> skippedItems;
    QStringList affectedRemoteParentDirs;
    UploadEngineMetrics metrics;
    CompanionError error;
};

class UploadQueueEngine
{
public:
    using ProgressCallback = std::function<void(const UploadProgressSnapshot&)>;

    UploadQueueEngine();
    ~UploadQueueEngine();

    UploadQueueEngine(const UploadQueueEngine&) = delete;
    UploadQueueEngine& operator=(const UploadQueueEngine&) = delete;

    // Generation tracking: advancing the generation cancels all in-flight tasks
    // belonging to previous generations.
    void setActiveGeneration(quint64 generation);
    quint64 activeGeneration() const;

    void cancelTask(const QString& taskId);
    void cancelAll();

    // Runs a single upload task sequentially on the calling thread (designed to be
    // called from a dedicated worker thread). Thread-safe with respect to cancelTask(),
    // cancelAll(), and setActiveGeneration() called from the UI thread.
    UploadTaskResult executeTask(IUploadCompanionClient& client,
                                 const UploadTaskRequest& request,
                                 const ProgressCallback& progressCallback = nullptr,
                                 const std::shared_ptr<std::atomic_bool>& externalCancelFlag = nullptr);

    static bool isReparseOrSymLink(const QString& localPath, QString* reason = nullptr);

private:
    struct ActiveTaskEntry
    {
        quint64 generation = 0;
        std::shared_ptr<std::atomic_bool> cancelFlag;
    };

    std::shared_ptr<std::atomic_bool> registerTask(const QString& taskId,
                                                   quint64 generation,
                                                   const std::shared_ptr<std::atomic_bool>& externalCancelFlag);
    void unregisterTask(const QString& taskId, const std::shared_ptr<std::atomic_bool>& cancelFlag);
    bool isTaskCancelled(const std::shared_ptr<std::atomic_bool>& taskCancel,
                         const std::shared_ptr<std::atomic_bool>& externalCancel,
                         quint64 taskGeneration) const;

    mutable QMutex m_Mutex;
    QWaitCondition m_IdleCondition;
    quint64 m_ActiveGeneration = 0;
    bool m_ShuttingDown = false;
    int m_RunningTasks = 0;
    QHash<QString, ActiveTaskEntry> m_ActiveTasks;
};

} // namespace UploadCompanion
