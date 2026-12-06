#include "uploadqueueengine.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QUuid>

#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace UploadCompanion {

namespace {

struct PlannedEntry
{
    UploadItemKind kind = UploadItemKind::File;
    QString localPath;
    QString name;
    QString requestedRelativePath;
    int parentPlanIndex = -1;
    bool isTopLevel = false;
    quint64 initialSize = 0;
    qint64 initialMtimeMs = 0;
    QString resolvedRemotePath;
    bool parentFailed = false;
};

QString newRequestId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool readFileFingerprint(const QString& localPath, quint64* outSize, qint64* outMtimeMs)
{
    QFileInfo info(localPath);
    info.refresh();
    if (!info.exists() || !info.isFile()) {
        return false;
    }
    if (outSize != nullptr) {
        *outSize = static_cast<quint64>(qMax<qint64>(0, info.size()));
    }
    if (outMtimeMs != nullptr) {
        *outMtimeMs = info.lastModified().toMSecsSinceEpoch();
    }
    return true;
}

bool verifySourceUnchanged(const QString& localPath,
                           const QFile& openFile,
                           quint64 expectedSize,
                           qint64 expectedMtimeMs,
                           QString* reason)
{
    const qint64 openSize = openFile.size();
    if (openSize < 0 || static_cast<quint64>(openSize) != expectedSize) {
        if (reason != nullptr) {
            *reason = QStringLiteral("Source file size changed during upload (expected %1, observed %2)")
                          .arg(expectedSize)
                          .arg(openSize);
        }
        return false;
    }

    quint64 currentSize = 0;
    qint64 currentMtimeMs = 0;
    if (!readFileFingerprint(localPath, &currentSize, &currentMtimeMs)) {
        if (reason != nullptr) {
            *reason = QStringLiteral("Source file disappeared or became unreadable during upload");
        }
        return false;
    }
    if (currentSize != expectedSize || currentMtimeMs != expectedMtimeMs) {
        if (reason != nullptr) {
            *reason = QStringLiteral("Source file changed on disk during upload (size or mtime mismatch)");
        }
        return false;
    }
    return true;
}

// Re-aligns incremental SHA-256 hasher to exact byte position [0 .. targetOffset)
// without ever holding more than chunkBufferCap bytes in memory.
bool syncHasherToOffset(QFile& file,
                        quint64 targetOffset,
                        quint32 chunkBufferCap,
                        QCryptographicHash& hasher,
                        quint64& hashedUpToOffset,
                        UploadEngineMetrics& metrics,
                        QString* errorOut)
{
    if (targetOffset == hashedUpToOffset) {
        return true;
    }

    const quint32 stepCap = qMax<quint32>(1, chunkBufferCap);
    quint64 cursor = hashedUpToOffset;
    if (targetOffset < hashedUpToOffset) {
        hasher.reset();
        cursor = 0;
    }

    if (!file.seek(static_cast<qint64>(cursor))) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Failed to seek local file while resynchronizing SHA-256");
        }
        return false;
    }

    QByteArray buffer;
    buffer.resize(static_cast<int>(qMin<quint64>(stepCap, targetOffset - cursor)));
    metrics.peakReadBufferBytes = qMax<quint64>(metrics.peakReadBufferBytes,
                                                static_cast<quint64>(buffer.size()));

    while (cursor < targetOffset) {
        const qint64 toRead = static_cast<qint64>(qMin<quint64>(stepCap, targetOffset - cursor));
        if (buffer.size() < toRead) {
            buffer.resize(static_cast<int>(toRead));
            metrics.peakReadBufferBytes = qMax<quint64>(metrics.peakReadBufferBytes,
                                                        static_cast<quint64>(buffer.size()));
        }
        const qint64 got = file.read(buffer.data(), toRead);
        if (got != toRead) {
            if (errorOut != nullptr) {
                *errorOut = QStringLiteral("Short read from local file while resynchronizing SHA-256");
            }
            return false;
        }
        hasher.addData(QByteArrayView(buffer.constData(), got));
        cursor += static_cast<quint64>(got);
    }

    hashedUpToOffset = targetOffset;
    return true;
}

bool isRetriableTransportLoss(CompanionErrorKind kind)
{
    return kind == CompanionErrorKind::NetworkError || kind == CompanionErrorKind::Timeout;
}

void recordAffectedParent(QStringList& parents, QSet<QString>& seen, const QString& parentPath)
{
    if (!seen.contains(parentPath)) {
        seen.insert(parentPath);
        parents.append(parentPath);
    }
}

void scanDirectoryTree(const QString& dirPath,
                       const QString& dirRelativePath,
                       int parentPlanIndex,
                       int depth,
                       int maxItems,
                       QList<PlannedEntry>& plan,
                       QList<SkippedLocalItem>& skipped,
                       quint64& totalBytes,
                       QString* fatalError)
{
    if (depth > kMaxRelativePathDepth) {
        SkippedLocalItem item;
        item.localPath = dirPath;
        item.relativePath = dirRelativePath;
        item.reason = QStringLiteral("Directory depth exceeded limit (%1)").arg(kMaxRelativePathDepth);
        skipped.append(item);
        return;
    }

    QDir dir(dirPath);
    const QFileInfoList children = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDir::DirsFirst | QDir::Name);

    for (const QFileInfo& childInfo : children) {
        if (plan.size() >= maxItems) {
            if (fatalError != nullptr) {
                *fatalError = QStringLiteral("Upload task exceeded maximum item limit (%1)").arg(maxItems);
            }
            return;
        }

        const QString childPath = childInfo.filePath();
        const QString childName = childInfo.fileName();
        const QString childRel = Protocol::joinRelativePath(dirRelativePath, childName);

        QString reparseReason;
        if (UploadQueueEngine::isReparseOrSymLink(childPath, &reparseReason)) {
            SkippedLocalItem skip;
            skip.localPath = childPath;
            skip.relativePath = childRel;
            skip.reason = reparseReason;
            skipped.append(skip);
            continue;
        }

        QString nameErr;
        if (!Protocol::validateEntryName(childName, &nameErr)) {
            SkippedLocalItem skip;
            skip.localPath = childPath;
            skip.relativePath = childRel;
            skip.reason = nameErr;
            skipped.append(skip);
            continue;
        }

        if (childInfo.isDir()) {
            PlannedEntry entry;
            entry.kind = UploadItemKind::Directory;
            entry.localPath = childPath;
            entry.name = childName;
            entry.requestedRelativePath = childRel;
            entry.parentPlanIndex = parentPlanIndex;
            entry.isTopLevel = false;
            const int thisIndex = plan.size();
            plan.append(entry);

            scanDirectoryTree(childPath, childRel, thisIndex, depth + 1, maxItems,
                              plan, skipped, totalBytes, fatalError);
            if (fatalError != nullptr && !fatalError->isEmpty()) {
                return;
            }
        } else if (childInfo.isFile()) {
            PlannedEntry entry;
            entry.kind = UploadItemKind::File;
            entry.localPath = childPath;
            entry.name = childName;
            entry.requestedRelativePath = childRel;
            entry.parentPlanIndex = parentPlanIndex;
            entry.isTopLevel = false;
            entry.initialSize = static_cast<quint64>(qMax<qint64>(0, childInfo.size()));
            entry.initialMtimeMs = childInfo.lastModified().toMSecsSinceEpoch();
            totalBytes += entry.initialSize;
            plan.append(entry);
        } else {
            SkippedLocalItem skip;
            skip.localPath = childPath;
            skip.relativePath = childRel;
            skip.reason = QStringLiteral("Unsupported special filesystem entry");
            skipped.append(skip);
        }
    }
}

} // namespace

QString uploadItemStateToString(UploadItemState state)
{
    switch (state) {
    case UploadItemState::Queued:        return QStringLiteral("queued");
    case UploadItemState::Scanning:      return QStringLiteral("scanning");
    case UploadItemState::Uploading:     return QStringLiteral("uploading");
    case UploadItemState::Committed:     return QStringLiteral("committed");
    case UploadItemState::PendingVerify: return QStringLiteral("pending_verify");
    case UploadItemState::Failed:        return QStringLiteral("failed");
    case UploadItemState::Cancelled:     return QStringLiteral("cancelled");
    case UploadItemState::Skipped:       return QStringLiteral("skipped");
    }
    return QStringLiteral("unknown");
}

UploadQueueEngine::UploadQueueEngine() = default;

UploadQueueEngine::~UploadQueueEngine()
{
    QMutexLocker locker(&m_Mutex);
    m_ShuttingDown = true;
    for (auto it = m_ActiveTasks.begin(); it != m_ActiveTasks.end(); ++it) {
        if (it.value().cancelFlag) {
            it.value().cancelFlag->store(true, std::memory_order_release);
        }
    }
    while (m_RunningTasks > 0) {
        m_IdleCondition.wait(&m_Mutex, 100);
    }
}

void UploadQueueEngine::setActiveGeneration(quint64 generation)
{
    QMutexLocker locker(&m_Mutex);
    if (generation == m_ActiveGeneration) {
        return;
    }
    m_ActiveGeneration = generation;
    for (auto it = m_ActiveTasks.begin(); it != m_ActiveTasks.end(); ++it) {
        if (it.value().generation != generation && it.value().cancelFlag) {
            it.value().cancelFlag->store(true, std::memory_order_release);
        }
    }
}

quint64 UploadQueueEngine::activeGeneration() const
{
    QMutexLocker locker(&m_Mutex);
    return m_ActiveGeneration;
}

void UploadQueueEngine::cancelTask(const QString& taskId)
{
    QMutexLocker locker(&m_Mutex);
    auto it = m_ActiveTasks.find(taskId);
    if (it != m_ActiveTasks.end() && it.value().cancelFlag) {
        it.value().cancelFlag->store(true, std::memory_order_release);
    }
}

void UploadQueueEngine::cancelAll()
{
    QMutexLocker locker(&m_Mutex);
    for (auto it = m_ActiveTasks.begin(); it != m_ActiveTasks.end(); ++it) {
        if (it.value().cancelFlag) {
            it.value().cancelFlag->store(true, std::memory_order_release);
        }
    }
}

bool UploadQueueEngine::isReparseOrSymLink(const QString& localPath, QString* reason)
{
#ifdef Q_OS_WIN
    const QString nativePath = QDir::toNativeSeparators(localPath);
    const std::wstring widePath = nativePath.toStdWString();
    const DWORD attrs = GetFileAttributesW(widePath.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        if (reason != nullptr) {
            *reason = QStringLiteral("Skipped symbolic link, junction, or reparse point");
        }
        return true;
    }
#endif

    const QFileInfo info(localPath);
    if (info.isSymLink() || info.isSymbolicLink()) {
        if (reason != nullptr) {
            *reason = QStringLiteral("Skipped symbolic link");
        }
        return true;
    }

    return false;
}

std::shared_ptr<std::atomic_bool> UploadQueueEngine::registerTask(
    const QString& taskId,
    quint64 generation,
    const std::shared_ptr<std::atomic_bool>& externalCancelFlag)
{
    auto internalFlag = std::make_shared<std::atomic_bool>(false);
    QMutexLocker locker(&m_Mutex);
    if (m_ShuttingDown) {
        internalFlag->store(true, std::memory_order_release);
        return internalFlag;
    }
    if (m_ActiveGeneration != 0 && generation != 0 && generation != m_ActiveGeneration) {
        internalFlag->store(true, std::memory_order_release);
    }
    if (externalCancelFlag && externalCancelFlag->load(std::memory_order_acquire)) {
        internalFlag->store(true, std::memory_order_release);
    }
    ++m_RunningTasks;
    m_ActiveTasks.insert(taskId, ActiveTaskEntry{generation, internalFlag});
    return internalFlag;
}

void UploadQueueEngine::unregisterTask(const QString& taskId,
                                       const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    QMutexLocker locker(&m_Mutex);
    auto it = m_ActiveTasks.find(taskId);
    if (it != m_ActiveTasks.end() && it.value().cancelFlag == cancelFlag) {
        m_ActiveTasks.erase(it);
    }
    if (m_RunningTasks > 0) {
        --m_RunningTasks;
    }
    if (m_RunningTasks == 0) {
        m_IdleCondition.wakeAll();
    }
}

bool UploadQueueEngine::isTaskCancelled(const std::shared_ptr<std::atomic_bool>& taskCancel,
                                        const std::shared_ptr<std::atomic_bool>& externalCancel,
                                        quint64 taskGeneration) const
{
    if (taskCancel && taskCancel->load(std::memory_order_acquire)) {
        return true;
    }
    if (externalCancel && externalCancel->load(std::memory_order_acquire)) {
        if (taskCancel) {
            taskCancel->store(true, std::memory_order_release);
        }
        return true;
    }
    QMutexLocker locker(&m_Mutex);
    if (m_ShuttingDown) {
        return true;
    }
    if (m_ActiveGeneration != 0 && taskGeneration != 0 && taskGeneration != m_ActiveGeneration) {
        if (taskCancel) {
            taskCancel->store(true, std::memory_order_release);
        }
        return true;
    }
    return false;
}

UploadTaskResult UploadQueueEngine::executeTask(
    IUploadCompanionClient& client,
    const UploadTaskRequest& request,
    const ProgressCallback& progressCallback,
    const std::shared_ptr<std::atomic_bool>& externalCancelFlag)
{
    UploadTaskResult result;
    result.taskId = request.taskId.isEmpty() ? newRequestId() : request.taskId;
    result.generation = request.generation;

    auto taskCancel = registerTask(result.taskId, request.generation, externalCancelFlag);
    struct TaskGuard
    {
        UploadQueueEngine* engine;
        QString id;
        std::shared_ptr<std::atomic_bool> flag;
        ~TaskGuard() { engine->unregisterTask(id, flag); }
    } guard{this, result.taskId, taskCancel};

    // Keep combined cancel flag in sync for transport-level abort responsiveness.
    auto checkCancelled = [&]() -> bool {
        return isTaskCancelled(taskCancel, externalCancelFlag, request.generation);
    };

    if (checkCancelled()) {
        result.finalState = UploadItemState::Cancelled;
        result.error.kind = CompanionErrorKind::Cancelled;
        result.error.message = QStringLiteral("Upload task cancelled before start");
        return result;
    }

    QString pathErr;
    if (request.mappingId.isEmpty() ||
        !Protocol::validateRelativePath(request.remoteParentPath, true, &pathErr)) {
        result.finalState = UploadItemState::Failed;
        result.error.kind = CompanionErrorKind::BadRequest;
        result.error.message = pathErr.isEmpty()
                                   ? QStringLiteral("Missing mappingId or invalid target remote parent path")
                                   : pathErr;
        return result;
    }

    if (request.localPaths.isEmpty()) {
        result.finalState = UploadItemState::Failed;
        result.error.kind = CompanionErrorKind::BadRequest;
        result.error.message = QStringLiteral("No local paths selected for upload");
        return result;
    }

    UploadProgressSnapshot progress;
    progress.taskId = result.taskId;
    progress.generation = request.generation;
    progress.mappingId = request.mappingId;
    progress.targetParentPath = request.remoteParentPath;
    progress.state = UploadItemState::Scanning;

    auto emitProgress = [&]() {
        if (progressCallback) {
            progressCallback(progress);
        }
    };

    emitProgress();

    // Phase 1: Safe pre-scan (parent-first order, skipping symlinks/junctions/reparse points).
    QList<PlannedEntry> plan;
    quint64 totalBytes = 0;
    QString scanFatalError;

    for (const QString& rawPath : request.localPaths) {
        if (checkCancelled()) {
            result.finalState = UploadItemState::Cancelled;
            result.error.kind = CompanionErrorKind::Cancelled;
            result.error.message = QStringLiteral("Upload task cancelled during scan");
            return result;
        }

        const QString cleanPath = QDir::cleanPath(rawPath);
        const QFileInfo info(cleanPath);
        const QString baseName = info.fileName();

        QString reparseReason;
        if (isReparseOrSymLink(cleanPath, &reparseReason)) {
            SkippedLocalItem skip;
            skip.localPath = cleanPath;
            skip.relativePath = baseName;
            skip.reason = reparseReason;
            result.skippedItems.append(skip);
            continue;
        }

        if (!info.exists()) {
            UploadSubItemResult missing;
            missing.localPath = cleanPath;
            missing.requestedRelativePath = baseName;
            missing.state = UploadItemState::Failed;
            missing.error.kind = CompanionErrorKind::LocalFileError;
            missing.error.message = QStringLiteral("Local path does not exist: %1").arg(baseName);
            result.items.append(missing);
            ++result.itemsFailed;
            continue;
        }

        QString nameErr;
        if (!Protocol::validateEntryName(baseName, &nameErr)) {
            SkippedLocalItem skip;
            skip.localPath = cleanPath;
            skip.relativePath = baseName;
            skip.reason = nameErr;
            result.skippedItems.append(skip);
            continue;
        }

        if (info.isDir()) {
            PlannedEntry entry;
            entry.kind = UploadItemKind::Directory;
            entry.localPath = cleanPath;
            entry.name = baseName;
            entry.requestedRelativePath = baseName;
            entry.parentPlanIndex = -1;
            entry.isTopLevel = true;
            const int dirIdx = plan.size();
            plan.append(entry);

            scanDirectoryTree(cleanPath, baseName, dirIdx, 1, request.maxDirectoryItems,
                              plan, result.skippedItems, totalBytes, &scanFatalError);
            if (!scanFatalError.isEmpty()) {
                result.finalState = UploadItemState::Failed;
                result.error.kind = CompanionErrorKind::BadRequest;
                result.error.message = scanFatalError;
                return result;
            }
        } else if (info.isFile()) {
            PlannedEntry entry;
            entry.kind = UploadItemKind::File;
            entry.localPath = cleanPath;
            entry.name = baseName;
            entry.requestedRelativePath = baseName;
            entry.parentPlanIndex = -1;
            entry.isTopLevel = true;
            entry.initialSize = static_cast<quint64>(qMax<qint64>(0, info.size()));
            entry.initialMtimeMs = info.lastModified().toMSecsSinceEpoch();
            totalBytes += entry.initialSize;
            plan.append(entry);
        } else {
            SkippedLocalItem skip;
            skip.localPath = cleanPath;
            skip.relativePath = baseName;
            skip.reason = QStringLiteral("Unsupported special filesystem entry");
            result.skippedItems.append(skip);
        }
    }

    result.totalBytes = totalBytes;
    progress.totalBytes = totalBytes;
    progress.itemsTotal = plan.size();
    progress.itemsSkipped = result.skippedItems.size();
    progress.itemsFailed = result.itemsFailed;

    if (plan.isEmpty()) {
        if (result.itemsFailed > 0) {
            result.finalState = UploadItemState::Failed;
            result.error = result.items.first().error;
        } else {
            result.finalState = UploadItemState::Skipped;
        }
        progress.state = result.finalState;
        progress.lastError = result.error;
        emitProgress();
        return result;
    }

    progress.state = UploadItemState::Uploading;
    emitProgress();

    QSet<QString> affectedParentSet;
    quint64 confirmedBytesBeforeCurrentFile = 0;

    auto issueCancelDelete = [&](const QString& uploadId, UploadSubItemResult& sub) {
        if (uploadId.isEmpty()) {
            return;
        }
        ++result.metrics.cancelDeletesIssued;
        // Pass nullptr cancelFlag so DELETE actually completes to clean up server temp file.
        const CancelUploadResponse delResp =
            client.cancelUpload(uploadId, request.cancelDeleteTimeoutMs, nullptr);
        if (delResp.alreadyCommitted) {
            // Never claim a committed file was rolled back; surface its committed state honestly.
            sub.state = UploadItemState::Committed;
            sub.remotePath = delResp.finalPath;
            sub.error = {};
        }
    };

    // Phase 2: Sequential execution (parent-first, at most 1 chunk in flight).
    for (int idx = 0; idx < plan.size(); ++idx) {
        PlannedEntry& entry = plan[idx];

        if (checkCancelled()) {
            UploadSubItemResult cancelledSub;
            cancelledSub.kind = entry.kind;
            cancelledSub.localPath = entry.localPath;
            cancelledSub.requestedRelativePath = entry.requestedRelativePath;
            cancelledSub.size = entry.initialSize;
            cancelledSub.state = UploadItemState::Cancelled;
            cancelledSub.error.kind = CompanionErrorKind::Cancelled;
            cancelledSub.error.message = QStringLiteral("Upload cancelled");
            result.items.append(cancelledSub);
            break;
        }

        if (entry.parentPlanIndex >= 0 && plan[entry.parentPlanIndex].parentFailed) {
            entry.parentFailed = true;
            UploadSubItemResult sub;
            sub.kind = entry.kind;
            sub.localPath = entry.localPath;
            sub.requestedRelativePath = entry.requestedRelativePath;
            sub.size = entry.initialSize;
            sub.state = UploadItemState::Failed;
            sub.error.kind = CompanionErrorKind::LocalFileError;
            sub.error.message = QStringLiteral("Skipped because parent remote directory failed to create");
            result.items.append(sub);
            ++result.itemsFailed;
            continue;
        }

        // Always use the authoritative server-returned parent directory path for children
        // so top-level directory renames never leak child items into an unrelated folder.
        const QString remoteParentPath = (entry.parentPlanIndex >= 0)
                                             ? plan[entry.parentPlanIndex].resolvedRemotePath
                                             : request.remoteParentPath;

        progress.currentLocalPath = entry.localPath;
        progress.currentRemotePath = Protocol::joinRelativePath(remoteParentPath, entry.name);
        emitProgress();

        if (entry.kind == UploadItemKind::Directory) {
            UploadSubItemResult sub;
            sub.kind = UploadItemKind::Directory;
            sub.localPath = entry.localPath;
            sub.requestedRelativePath = entry.requestedRelativePath;

            MkdirRequest mkdirReq;
            mkdirReq.mappingId = request.mappingId;
            mkdirReq.parentPath = remoteParentPath;
            mkdirReq.name = entry.name;
            mkdirReq.requestId = newRequestId();
            mkdirReq.onConflict = entry.isTopLevel ? request.topDirConflictPolicy
                                                   : QStringLiteral("reuse");

            const MkdirResponse mkdirResp =
                client.createDirectory(mkdirReq, request.controlTimeoutMs, taskCancel);

            if (mkdirResp.ok) {
                entry.resolvedRemotePath = mkdirResp.path;
                sub.remotePath = mkdirResp.path;
                sub.state = UploadItemState::Committed;
                ++result.directoriesCreated;
                ++progress.itemsCompleted;
                progress.lastCommittedRemotePath = mkdirResp.path;
                recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
            } else {
                entry.parentFailed = true;
                sub.error = mkdirResp.error;
                if (mkdirResp.error.kind == CompanionErrorKind::Cancelled || checkCancelled()) {
                    sub.state = UploadItemState::Cancelled;
                    result.items.append(sub);
                    break;
                }
                sub.state = UploadItemState::Failed;
                ++result.itemsFailed;
                progress.itemsFailed = result.itemsFailed;
                progress.lastError = sub.error;
            }

            result.items.append(sub);
            emitProgress();
            continue;
        }

        // File upload
        UploadSubItemResult sub;
        sub.kind = UploadItemKind::File;
        sub.localPath = entry.localPath;
        sub.requestedRelativePath = entry.requestedRelativePath;
        sub.size = entry.initialSize;

        QFile file(entry.localPath);
        if (!file.open(QIODevice::ReadOnly)) {
            sub.state = UploadItemState::Failed;
            sub.error.kind = CompanionErrorKind::LocalFileError;
            sub.error.message = QStringLiteral("Failed to open local file: %1").arg(file.errorString());
            result.items.append(sub);
            ++result.itemsFailed;
            progress.itemsFailed = result.itemsFailed;
            progress.lastError = sub.error;
            emitProgress();
            continue;
        }

        QString changeReason;
        if (!verifySourceUnchanged(entry.localPath, file, entry.initialSize, entry.initialMtimeMs, &changeReason)) {
            sub.state = UploadItemState::Failed;
            sub.error.kind = CompanionErrorKind::LocalFileError;
            sub.error.message = changeReason;
            result.items.append(sub);
            ++result.itemsFailed;
            progress.itemsFailed = result.itemsFailed;
            progress.lastError = sub.error;
            emitProgress();
            continue;
        }

        CreateUploadRequest createReq;
        createReq.mappingId = request.mappingId;
        createReq.parentPath = remoteParentPath;
        createReq.name = entry.name;
        createReq.size = entry.initialSize;
        createReq.requestId = newRequestId();
        createReq.conflictPolicy = request.conflictPolicy;
        createReq.mappingRevision = request.mappingRevision;

        const CreateUploadResponse createResp =
            client.createUpload(createReq, request.controlTimeoutMs, taskCancel);

        if (!createResp.ok) {
            sub.error = createResp.error;
            if (createResp.error.kind == CompanionErrorKind::Cancelled || checkCancelled()) {
                sub.state = UploadItemState::Cancelled;
                result.items.append(sub);
                break;
            }
            sub.state = UploadItemState::Failed;
            result.items.append(sub);
            ++result.itemsFailed;
            progress.itemsFailed = result.itemsFailed;
            progress.lastError = sub.error;
            emitProgress();
            continue;
        }

        const QString uploadId = createResp.id;
        quint32 effectiveChunkBytes = request.maxChunkBytes > 0
                                          ? request.maxChunkBytes
                                          : kDefaultMaxChunkBytes;
        if (createResp.maxChunkBytes > 0) {
            effectiveChunkBytes = qMin(effectiveChunkBytes, createResp.maxChunkBytes);
        }
        effectiveChunkBytes = qBound<quint32>(1, effectiveChunkBytes, kMaxSafeChunkBytes);

        quint64 offset = createResp.nextOffset;
        if (offset > entry.initialSize) {
            sub.state = UploadItemState::Failed;
            sub.error.kind = CompanionErrorKind::ProtocolError;
            sub.error.message = QStringLiteral("Server returned nextOffset beyond file size");
            issueCancelDelete(uploadId, sub);
            result.items.append(sub);
            ++result.itemsFailed;
            continue;
        }

        QCryptographicHash hasher(QCryptographicHash::Sha256);
        quint64 hashedUpToOffset = 0;

        if (offset > 0) {
            QString syncErr;
            if (!syncHasherToOffset(file, offset, effectiveChunkBytes, hasher,
                                    hashedUpToOffset, result.metrics, &syncErr)) {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::LocalFileError;
                sub.error.message = syncErr;
                issueCancelDelete(uploadId, sub);
                result.items.append(sub);
                ++result.itemsFailed;
                continue;
            }
        }

        QByteArray chunkBuffer;
        int conflictOrLossRetries = 0;
        bool fileAborted = false;
        bool alreadyCommittedByStatus = false;
        UploadStatusResponse recoveredCommittedStatus;

        // Streaming chunk loop: strictly sequential, <= effectiveChunkBytes buffer, 1 chunk in flight.
        while (offset < entry.initialSize) {
            if (checkCancelled()) {
                sub.state = UploadItemState::Cancelled;
                sub.error.kind = CompanionErrorKind::Cancelled;
                sub.error.message = QStringLiteral("Upload cancelled by user or generation switch");
                issueCancelDelete(uploadId, sub);
                fileAborted = true;
                break;
            }

            if (!verifySourceUnchanged(entry.localPath, file, entry.initialSize, entry.initialMtimeMs, &changeReason)) {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::LocalFileError;
                sub.error.message = changeReason;
                issueCancelDelete(uploadId, sub);
                fileAborted = true;
                break;
            }

            if (!file.seek(static_cast<qint64>(offset))) {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::LocalFileError;
                sub.error.message = QStringLiteral("Failed to seek local file to offset %1").arg(offset);
                issueCancelDelete(uploadId, sub);
                fileAborted = true;
                break;
            }

            const quint64 remaining = entry.initialSize - offset;
            const qint64 toRead = static_cast<qint64>(qMin<quint64>(effectiveChunkBytes, remaining));
            chunkBuffer.resize(static_cast<int>(toRead));
            result.metrics.peakReadBufferBytes = qMax<quint64>(
                result.metrics.peakReadBufferBytes,
                static_cast<quint64>(chunkBuffer.size()));

            const qint64 actualRead = file.read(chunkBuffer.data(), toRead);
            if (actualRead != toRead) {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::LocalFileError;
                sub.error.message = QStringLiteral("Source file read mismatch (expected %1 bytes, got %2)")
                                        .arg(toRead)
                                        .arg(actualRead);
                issueCancelDelete(uploadId, sub);
                fileAborted = true;
                break;
            }

            // Incremental SHA-256 on the sequential path with zero extra reads.
            if (offset == hashedUpToOffset) {
                hasher.addData(QByteArrayView(chunkBuffer.constData(), actualRead));
                hashedUpToOffset += static_cast<quint64>(actualRead);
            }

            result.metrics.maxInFlightChunks = qMax(result.metrics.maxInFlightChunks, 1);
            ++result.metrics.totalChunksSent;

            const PutChunkResponse putResp = client.uploadChunk(
                uploadId, offset, chunkBuffer, request.chunkIdleTimeoutMs, taskCancel);

            if (putResp.ok) {
                if (putResp.nextOffset < offset || putResp.nextOffset > entry.initialSize) {
                    sub.state = UploadItemState::Failed;
                    sub.error.kind = CompanionErrorKind::ProtocolError;
                    sub.error.message = QStringLiteral("Server returned out-of-range nextOffset %1")
                                            .arg(putResp.nextOffset);
                    issueCancelDelete(uploadId, sub);
                    fileAborted = true;
                    break;
                }

                offset = putResp.nextOffset;
                if (offset != hashedUpToOffset) {
                    QString syncErr;
                    if (!syncHasherToOffset(file, offset, effectiveChunkBytes, hasher,
                                            hashedUpToOffset, result.metrics, &syncErr)) {
                        sub.state = UploadItemState::Failed;
                        sub.error.kind = CompanionErrorKind::LocalFileError;
                        sub.error.message = syncErr;
                        issueCancelDelete(uploadId, sub);
                        fileAborted = true;
                        break;
                    }
                }

                sub.bytesConfirmed = offset;
                progress.bytesConfirmed = confirmedBytesBeforeCurrentFile + offset;
                emitProgress();
                continue;
            }

            // Handle cancellation first.
            if (putResp.error.kind == CompanionErrorKind::Cancelled || checkCancelled()) {
                sub.state = UploadItemState::Cancelled;
                sub.error.kind = CompanionErrorKind::Cancelled;
                sub.error.message = QStringLiteral("Upload cancelled during chunk transfer");
                issueCancelDelete(uploadId, sub);
                fileAborted = true;
                break;
            }

            // Handle 409 offset_mismatch with authoritative nextOffset.
            if (putResp.error.kind == CompanionErrorKind::Conflict &&
                putResp.error.nextOffset.has_value() &&
                conflictOrLossRetries < request.maxConflictRetries) {
                const quint64 authoritativeOffset = *putResp.error.nextOffset;
                if (authoritativeOffset <= entry.initialSize) {
                    ++conflictOrLossRetries;
                    ++result.metrics.offsetConflictsResolved;
                    QString syncErr;
                    if (!syncHasherToOffset(file, authoritativeOffset, effectiveChunkBytes, hasher,
                                            hashedUpToOffset, result.metrics, &syncErr)) {
                        sub.state = UploadItemState::Failed;
                        sub.error.kind = CompanionErrorKind::LocalFileError;
                        sub.error.message = syncErr;
                        issueCancelDelete(uploadId, sub);
                        fileAborted = true;
                        break;
                    }
                    offset = authoritativeOffset;
                    sub.bytesConfirmed = offset;
                    progress.bytesConfirmed = confirmedBytesBeforeCurrentFile + offset;
                    emitProgress();
                    continue;
                }
            }

            // Handle possible lost chunk ACK via GET /uploads/{id}.
            if (isRetriableTransportLoss(putResp.error.kind) &&
                conflictOrLossRetries < request.maxConflictRetries) {
                ++conflictOrLossRetries;
                ++result.metrics.statusVerifyCalls;
                const UploadStatusResponse statusResp =
                    client.getUploadStatus(uploadId, request.controlTimeoutMs, taskCancel);

                if (statusResp.ok) {
                    if (statusResp.state == QLatin1String("open") &&
                        statusResp.nextOffset <= entry.initialSize) {
                        QString syncErr;
                        if (!syncHasherToOffset(file, statusResp.nextOffset, effectiveChunkBytes,
                                                hasher, hashedUpToOffset, result.metrics, &syncErr)) {
                            sub.state = UploadItemState::Failed;
                            sub.error.kind = CompanionErrorKind::LocalFileError;
                            sub.error.message = syncErr;
                            issueCancelDelete(uploadId, sub);
                            fileAborted = true;
                            break;
                        }
                        offset = statusResp.nextOffset;
                        sub.bytesConfirmed = offset;
                        progress.bytesConfirmed = confirmedBytesBeforeCurrentFile + offset;
                        emitProgress();
                        continue;
                    }
                    if (statusResp.state == QLatin1String("committed")) {
                        alreadyCommittedByStatus = true;
                        recoveredCommittedStatus = statusResp;
                        break;
                    }
                }
            }

            // Unrecoverable chunk error.
            sub.state = UploadItemState::Failed;
            sub.error = putResp.error;
            if (putResp.error.kind != CompanionErrorKind::Expired &&
                putResp.error.kind != CompanionErrorKind::NotFound) {
                issueCancelDelete(uploadId, sub);
            }
            fileAborted = true;
            break;
        }

        if (fileAborted) {
            result.items.append(sub);
            if (sub.state == UploadItemState::Cancelled) {
                break;
            }
            if (sub.state == UploadItemState::Committed) {
                ++result.filesCommitted;
                ++progress.itemsCompleted;
                confirmedBytesBeforeCurrentFile += entry.initialSize;
                progress.bytesConfirmed = confirmedBytesBeforeCurrentFile;
                recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
            } else {
                ++result.itemsFailed;
                progress.itemsFailed = result.itemsFailed;
                progress.lastError = sub.error;
            }
            emitProgress();
            continue;
        }

        // Verify source file remained unmodified right before commit.
        if (!verifySourceUnchanged(entry.localPath, file, entry.initialSize, entry.initialMtimeMs, &changeReason)) {
            sub.state = UploadItemState::Failed;
            sub.error.kind = CompanionErrorKind::LocalFileError;
            sub.error.message = changeReason;
            issueCancelDelete(uploadId, sub);
            result.items.append(sub);
            ++result.itemsFailed;
            progress.itemsFailed = result.itemsFailed;
            progress.lastError = sub.error;
            emitProgress();
            continue;
        }

        // Ensure complete SHA-256 (covers 0-byte files and any post-recovery alignment).
        if (hashedUpToOffset != entry.initialSize) {
            QString syncErr;
            if (!syncHasherToOffset(file, entry.initialSize, effectiveChunkBytes, hasher,
                                    hashedUpToOffset, result.metrics, &syncErr)) {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::LocalFileError;
                sub.error.message = syncErr;
                issueCancelDelete(uploadId, sub);
                result.items.append(sub);
                ++result.itemsFailed;
                continue;
            }
        }

        const QString expectedSha256 = QString::fromLatin1(hasher.result().toHex()).toLower();
        sub.sha256 = expectedSha256;

        if (alreadyCommittedByStatus) {
            if (recoveredCommittedStatus.size == entry.initialSize &&
                recoveredCommittedStatus.sha256.compare(expectedSha256, Qt::CaseInsensitive) == 0 &&
                !recoveredCommittedStatus.finalPath.isEmpty()) {
                sub.state = UploadItemState::Committed;
                sub.remotePath = recoveredCommittedStatus.finalPath;
                sub.bytesConfirmed = entry.initialSize;
                ++result.filesCommitted;
                ++progress.itemsCompleted;
                confirmedBytesBeforeCurrentFile += entry.initialSize;
                progress.bytesConfirmed = confirmedBytesBeforeCurrentFile;
                progress.lastCommittedRemotePath = sub.remotePath;
                recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
            } else {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::IntegrityMismatch;
                sub.error.message = QStringLiteral("Recovered committed upload digest or size mismatch");
                ++result.itemsFailed;
                progress.itemsFailed = result.itemsFailed;
                progress.lastError = sub.error;
            }
            result.items.append(sub);
            emitProgress();
            continue;
        }

        CommitUploadRequest commitReq;
        commitReq.size = entry.initialSize;
        commitReq.sha256 = expectedSha256;
        commitReq.requestId = newRequestId();

        const CommitUploadResponse commitResp =
            client.commitUpload(uploadId, commitReq, request.controlTimeoutMs, taskCancel);

        if (commitResp.ok) {
            if (commitResp.size != entry.initialSize ||
                commitResp.sha256.compare(expectedSha256, Qt::CaseInsensitive) != 0) {
                sub.state = UploadItemState::Failed;
                sub.error.kind = CompanionErrorKind::IntegrityMismatch;
                sub.error.message = QStringLiteral("Server commit receipt size or SHA-256 mismatch");
                ++result.itemsFailed;
                progress.itemsFailed = result.itemsFailed;
                progress.lastError = sub.error;
            } else {
                sub.state = UploadItemState::Committed;
                sub.remotePath = commitResp.finalPath;
                sub.bytesConfirmed = entry.initialSize;
                ++result.filesCommitted;
                ++progress.itemsCompleted;
                confirmedBytesBeforeCurrentFile += entry.initialSize;
                progress.bytesConfirmed = confirmedBytesBeforeCurrentFile;
                progress.lastCommittedRemotePath = sub.remotePath;
                recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
            }
            result.items.append(sub);
            emitProgress();
            continue;
        }

        // If commit response was lost on the wire, NEVER assume success and NEVER blindly DELETE.
        // Verify authoritative state via GET /uploads/{id}; if still unreachable, mark PendingVerify.
        if (isRetriableTransportLoss(commitResp.error.kind)) {
            bool resolved = false;
            const int verifyAttempts = qMax(1, request.maxVerifyAttempts);
            for (int attempt = 0; attempt < verifyAttempts && !resolved; ++attempt) {
                if (checkCancelled()) {
                    break;
                }
                ++result.metrics.statusVerifyCalls;
                const UploadStatusResponse statusResp =
                    client.getUploadStatus(uploadId, request.controlTimeoutMs, taskCancel);
                if (!statusResp.ok) {
                    continue;
                }

                if (statusResp.state == QLatin1String("committed")) {
                    if (statusResp.size == entry.initialSize &&
                        statusResp.sha256.compare(expectedSha256, Qt::CaseInsensitive) == 0 &&
                        !statusResp.finalPath.isEmpty()) {
                        sub.state = UploadItemState::Committed;
                        sub.remotePath = statusResp.finalPath;
                        sub.bytesConfirmed = entry.initialSize;
                        ++result.filesCommitted;
                        ++progress.itemsCompleted;
                        confirmedBytesBeforeCurrentFile += entry.initialSize;
                        progress.bytesConfirmed = confirmedBytesBeforeCurrentFile;
                        progress.lastCommittedRemotePath = sub.remotePath;
                        recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
                    } else {
                        sub.state = UploadItemState::Failed;
                        sub.error.kind = CompanionErrorKind::IntegrityMismatch;
                        sub.error.message = QStringLiteral("Commit verification status digest or size mismatch");
                        ++result.itemsFailed;
                        progress.itemsFailed = result.itemsFailed;
                        progress.lastError = sub.error;
                    }
                    resolved = true;
                } else if (statusResp.state == QLatin1String("open")) {
                    // Server has not committed yet: idempotently retry commit with the exact same requestId.
                    const CommitUploadResponse retryCommit =
                        client.commitUpload(uploadId, commitReq, request.controlTimeoutMs, taskCancel);
                    if (retryCommit.ok) {
                        if (retryCommit.size == entry.initialSize &&
                            retryCommit.sha256.compare(expectedSha256, Qt::CaseInsensitive) == 0) {
                            sub.state = UploadItemState::Committed;
                            sub.remotePath = retryCommit.finalPath;
                            sub.bytesConfirmed = entry.initialSize;
                            ++result.filesCommitted;
                            ++progress.itemsCompleted;
                            confirmedBytesBeforeCurrentFile += entry.initialSize;
                            progress.bytesConfirmed = confirmedBytesBeforeCurrentFile;
                            progress.lastCommittedRemotePath = sub.remotePath;
                            recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
                        } else {
                            sub.state = UploadItemState::Failed;
                            sub.error.kind = CompanionErrorKind::IntegrityMismatch;
                            sub.error.message = QStringLiteral("Retry commit receipt mismatch");
                            ++result.itemsFailed;
                            progress.itemsFailed = result.itemsFailed;
                            progress.lastError = sub.error;
                        }
                        resolved = true;
                    } else if (!isRetriableTransportLoss(retryCommit.error.kind)) {
                        sub.state = UploadItemState::Failed;
                        sub.error = retryCommit.error;
                        ++result.itemsFailed;
                        progress.itemsFailed = result.itemsFailed;
                        progress.lastError = sub.error;
                        resolved = true;
                    }
                } else if (statusResp.state == QLatin1String("cancelled")) {
                    sub.state = UploadItemState::Cancelled;
                    sub.error.kind = CompanionErrorKind::Cancelled;
                    sub.error.message = QStringLiteral("Upload was cancelled on companion");
                    resolved = true;
                } else if (statusResp.state == QLatin1String("expired")) {
                    sub.state = UploadItemState::Failed;
                    sub.error.kind = CompanionErrorKind::Expired;
                    sub.error.message = QStringLiteral("Upload session expired before commit completed");
                    ++result.itemsFailed;
                    progress.itemsFailed = result.itemsFailed;
                    progress.lastError = sub.error;
                    resolved = true;
                }
            }

            if (!resolved) {
                sub.state = UploadItemState::PendingVerify;
                sub.error.kind = CompanionErrorKind::PendingVerify;
                sub.error.retryable = true;
                sub.error.message = QStringLiteral(
                    "Commit receipt was not received and status check did not return a terminal state; "
                    "refresh remote listing to verify delivery");
                ++result.itemsPendingVerify;
                progress.itemsPendingVerify = result.itemsPendingVerify;
                progress.lastError = sub.error;
            }

            result.items.append(sub);
            emitProgress();
            continue;
        }

        // Definite commit error or cancellation.
        sub.error = commitResp.error;
        if (commitResp.error.kind == CompanionErrorKind::Cancelled || checkCancelled()) {
            sub.state = UploadItemState::Cancelled;
            issueCancelDelete(uploadId, sub);
            result.items.append(sub);
            if (sub.state == UploadItemState::Committed) {
                ++result.filesCommitted;
                ++progress.itemsCompleted;
                confirmedBytesBeforeCurrentFile += entry.initialSize;
                progress.bytesConfirmed = confirmedBytesBeforeCurrentFile;
                recordAffectedParent(result.affectedRemoteParentDirs, affectedParentSet, remoteParentPath);
            }
            break;
        }

        sub.state = UploadItemState::Failed;
        result.items.append(sub);
        ++result.itemsFailed;
        progress.itemsFailed = result.itemsFailed;
        progress.lastError = sub.error;
        emitProgress();
    }

    result.bytesConfirmed = progress.bytesConfirmed;

    // Derive final task state honestly.
    const bool anyCancelled = checkCancelled() ||
                              std::any_of(result.items.begin(), result.items.end(),
                                          [](const UploadSubItemResult& s) {
                                              return s.state == UploadItemState::Cancelled;
                                          });
    if (anyCancelled) {
        result.finalState = UploadItemState::Cancelled;
        result.error.kind = CompanionErrorKind::Cancelled;
        result.error.message = QStringLiteral("Upload task cancelled");
    } else if (result.itemsPendingVerify > 0) {
        result.finalState = UploadItemState::PendingVerify;
        result.error.kind = CompanionErrorKind::PendingVerify;
        result.error.message = QStringLiteral("One or more uploads require verification");
    } else if (result.itemsFailed > 0) {
        result.finalState = UploadItemState::Failed;
        for (const UploadSubItemResult& s : result.items) {
            if (s.state == UploadItemState::Failed && !s.error.isOk()) {
                result.error = s.error;
                break;
            }
        }
    } else {
        result.finalState = UploadItemState::Committed;
    }

    progress.state = result.finalState;
    progress.lastError = result.error;
    emitProgress();
    return result;
}

} // namespace UploadCompanion
