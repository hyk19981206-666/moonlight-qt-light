#include "fakeuploadcompanionclient.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QThread>

namespace UploadCompanion {

namespace {

QString splitNameSuffix(const QString& name, bool isDirectory, QString* extOut)
{
    if (isDirectory) {
        if (extOut != nullptr) extOut->clear();
        return name;
    }
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0) {
        if (extOut != nullptr) extOut->clear();
        return name;
    }
    if (extOut != nullptr) *extOut = name.mid(dot);
    return name.left(dot);
}

bool isCancelledFlag(const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    return cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire);
}

} // namespace

FakeUploadCompanionClient::FakeUploadCompanionClient(Behavior behavior)
    : m_Behavior(std::move(behavior))
{
}

void FakeUploadCompanionClient::setBehavior(const Behavior& behavior)
{
    QMutexLocker locker(&m_Mutex);
    m_Behavior = behavior;
}

FakeUploadCompanionClient::Behavior FakeUploadCompanionClient::behavior() const
{
    QMutexLocker locker(&m_Mutex);
    return m_Behavior;
}

FakeUploadCompanionClient::CallCounters FakeUploadCompanionClient::counters() const
{
    QMutexLocker locker(&m_Mutex);
    return m_Counters;
}

QList<FakeUploadCompanionClient::CommittedFile> FakeUploadCompanionClient::committedFiles() const
{
    QMutexLocker locker(&m_Mutex);
    return m_CommittedFiles;
}

QStringList FakeUploadCompanionClient::createdDirectories(const QString& mappingId) const
{
    QMutexLocker locker(&m_Mutex);
    return m_CreatedDirsByMapping.value(mappingId);
}

QStringList FakeUploadCompanionClient::cancelledUploadIds() const
{
    QMutexLocker locker(&m_Mutex);
    return m_CancelledUploadIds;
}

void FakeUploadCompanionClient::bindTarget(const CompanionHostTarget& target,
                                           const CompanionClientIdentity& identity)
{
    QMutexLocker locker(&m_Mutex);
    const bool changed = (target.hostUuid != m_Target.hostUuid) ||
                         (target.generation != m_Target.generation) ||
                         (target.serverCert != m_Target.serverCert);
    m_Target = target;
    m_Identity = identity;
    if (changed) {
        ++m_Counters.cacheClears;
    }
}

QString FakeUploadCompanionClient::boundHostUuid() const
{
    QMutexLocker locker(&m_Mutex);
    return m_Target.hostUuid;
}

quint64 FakeUploadCompanionClient::boundGeneration() const
{
    QMutexLocker locker(&m_Mutex);
    return m_Target.generation;
}

void FakeUploadCompanionClient::clearConnectionCache()
{
    QMutexLocker locker(&m_Mutex);
    ++m_Counters.cacheClears;
}

bool FakeUploadCompanionClient::sleepWithCancel(
    int delayMs,
    int budgetMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag,
    bool* timedOut) const
{
    if (timedOut != nullptr) {
        *timedOut = false;
    }
    if (delayMs <= 0) {
        return !isCancelledFlag(cancelFlag);
    }

    const int waitLimit = budgetMs > 0 ? qMin(delayMs, budgetMs) : delayMs;
    QDeadlineTimer deadline(waitLimit);
    while (!deadline.hasExpired()) {
        if (isCancelledFlag(cancelFlag)) {
            return false;
        }
        const qint64 step = qMin<qint64>(15, qMax<qint64>(1, deadline.remainingTime()));
        QThread::msleep(static_cast<unsigned long>(step));
    }

    if (isCancelledFlag(cancelFlag)) {
        return false;
    }
    if (budgetMs > 0 && delayMs > budgetMs && timedOut != nullptr) {
        *timedOut = true;
    }
    return true;
}

QString FakeUploadCompanionClient::allocateUniquePathLocked(const QString& mappingId,
                                                            const QString& parentPath,
                                                            const QString& name,
                                                            bool isDirectory)
{
    QSet<QString>& existing = m_Behavior.existingPathsByMapping[mappingId];
    QString candidate = Protocol::joinRelativePath(parentPath, name);
    if (!existing.contains(candidate)) {
        existing.insert(candidate);
        return candidate;
    }

    QString ext;
    const QString stem = splitNameSuffix(name, isDirectory, &ext);
    for (int i = 1; i <= 10000; ++i) {
        const QString renamed = QStringLiteral("%1 (%2)%3").arg(stem).arg(i).arg(ext);
        candidate = Protocol::joinRelativePath(parentPath, renamed);
        if (!existing.contains(candidate)) {
            existing.insert(candidate);
            return candidate;
        }
    }
    return candidate;
}

CapabilityResponse FakeUploadCompanionClient::probeCapability(
    const ProbeOptions& options,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    Behavior cfg;
    QList<CompanionEndpointCandidate> candidates;
    {
        QMutexLocker locker(&m_Mutex);
        ++m_Counters.probeCalls;
        cfg = m_Behavior;
        candidates = m_Target.resolvedCandidates();
    }

    CapabilityResponse resp;
    const int budgetMs = options.manualRetry && options.totalBudgetMs == kDefaultProbeTotalBudgetMs
                             ? kDefaultManualRetryProbeBudgetMs
                             : options.totalBudgetMs;

    bool timedOut = false;
    if (!sleepWithCancel(cfg.probeDelayMs, budgetMs, cancelFlag, &timedOut)) {
        resp.error.kind = CompanionErrorKind::Cancelled;
        resp.error.message = QStringLiteral("Probe cancelled");
        return resp;
    }
    if (timedOut) {
        resp.error.kind = CompanionErrorKind::Timeout;
        resp.error.retryable = true;
        resp.error.message = QStringLiteral("Fake companion probe timed out");
        return resp;
    }

    if (cfg.forcedProbeError != CompanionErrorKind::None) {
        resp.error.kind = cfg.forcedProbeError;
        resp.error.message = cfg.forcedProbeErrorMessage.isEmpty()
                                 ? errorKindToString(cfg.forcedProbeError)
                                 : cfg.forcedProbeErrorMessage;
        return resp;
    }

    if (!cfg.available) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.retryable = true;
        resp.error.message = QStringLiteral("Fake companion unavailable");
        return resp;
    }

    resp.version = cfg.protocolVersion;
    resp.features = cfg.features;
    if (resp.version != kProtocolVersion || !Protocol::hasAllCoreFeatures(resp.features)) {
        resp.isWritableProtocolCompatible = false;
        resp.ok = false;
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.code = QStringLiteral("incompatible_capability");
        resp.error.message = QStringLiteral("Incompatible companion capability");
        return resp;
    }

    resp.writableMappingIds = cfg.writableMappingIds;
    resp.maxChunkBytes = cfg.maxChunkBytes;
    resp.mappingRevision = cfg.mappingRevision;
    resp.limits.maxFileSizeBytes = 34359738368ull;
    resp.limits.maxConcurrentUploadsPerClient = 2;
    resp.limits.maxConcurrentUploadsGlobal = 4;
    resp.limits.idleTimeoutSec = 60;
    resp.limits.sessionMaxLifetimeSec = 86400;
    resp.isWritableProtocolCompatible = true;
    if (!candidates.isEmpty()) {
        resp.selectedHost = candidates.first().host;
        resp.selectedPort = candidates.first().port;
    }
    resp.ok = true;
    return resp;
}

MkdirResponse FakeUploadCompanionClient::createDirectory(
    const MkdirRequest& request,
    int,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    MkdirResponse resp;
    if (isCancelledFlag(cancelFlag)) {
        resp.error.kind = CompanionErrorKind::Cancelled;
        return resp;
    }

    QMutexLocker locker(&m_Mutex);
    ++m_Counters.mkdirCalls;

    if (!m_Behavior.writableMappingIds.contains(request.mappingId)) {
        resp.error.kind = CompanionErrorKind::Forbidden;
        resp.error.httpStatus = 403;
        resp.error.code = QStringLiteral("mapping_not_writable");
        resp.error.message = QStringLiteral("Mapping is not writable");
        return resp;
    }

    if (m_MkdirRequestCache.contains(request.requestId)) {
        return m_MkdirRequestCache.value(request.requestId);
    }

    const QString desired = Protocol::joinRelativePath(request.parentPath, request.name);
    QSet<QString>& existing = m_Behavior.existingPathsByMapping[request.mappingId];

    if (existing.contains(desired)) {
        if (request.onConflict == QLatin1String("fail")) {
            resp.error.kind = CompanionErrorKind::Conflict;
            resp.error.httpStatus = 409;
            resp.error.code = QStringLiteral("name_conflict");
            resp.error.message = QStringLiteral("Directory already exists");
            return resp;
        }
        if (request.onConflict == QLatin1String("reuse")) {
            resp.ok = true;
            resp.path = desired;
            resp.created = false;
            m_MkdirRequestCache.insert(request.requestId, resp);
            return resp;
        }
    }

    const QString finalPath = allocateUniquePathLocked(
        request.mappingId, request.parentPath, request.name, true);
    m_CreatedDirsByMapping[request.mappingId].append(finalPath);
    resp.ok = true;
    resp.path = finalPath;
    resp.created = true;
    m_MkdirRequestCache.insert(request.requestId, resp);
    return resp;
}

CreateUploadResponse FakeUploadCompanionClient::createUpload(
    const CreateUploadRequest& request,
    int,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    CreateUploadResponse resp;
    if (isCancelledFlag(cancelFlag)) {
        resp.error.kind = CompanionErrorKind::Cancelled;
        return resp;
    }

    QMutexLocker locker(&m_Mutex);
    ++m_Counters.createUploadCalls;

    if (!m_Behavior.writableMappingIds.contains(request.mappingId)) {
        resp.error.kind = CompanionErrorKind::Forbidden;
        resp.error.httpStatus = 403;
        resp.error.code = QStringLiteral("mapping_not_writable");
        resp.error.message = QStringLiteral("Mapping is not writable");
        return resp;
    }

    if (!request.mappingRevision.isEmpty() && request.mappingRevision != m_Behavior.mappingRevision) {
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        resp.error.code = QStringLiteral("mapping_revision_mismatch");
        resp.error.message = QStringLiteral("Mapping revision changed");
        return resp;
    }

    if (m_CreateRequestToUploadId.contains(request.requestId)) {
        const UploadSession& existing = m_Sessions[m_CreateRequestToUploadId.value(request.requestId)];
        resp.ok = true;
        resp.id = existing.id;
        resp.nextOffset = existing.nextOffset;
        resp.maxChunkBytes = m_Behavior.maxChunkBytes;
        resp.expiresInSec = 60;
        return resp;
    }

    UploadSession session;
    session.id = QStringLiteral("fake-up-%1").arg(m_NextSessionSeq++);
    session.mappingId = request.mappingId;
    session.parentPath = request.parentPath;
    session.name = request.name;
    session.conflictPolicy = request.conflictPolicy;
    session.declaredSize = request.size;
    session.createRequestId = request.requestId;

    m_Sessions.insert(session.id, session);
    m_CreateRequestToUploadId.insert(request.requestId, session.id);

    resp.ok = true;
    resp.id = session.id;
    resp.nextOffset = 0;
    resp.maxChunkBytes = m_Behavior.maxChunkBytes;
    resp.expiresInSec = 60;
    return resp;
}

PutChunkResponse FakeUploadCompanionClient::uploadChunk(
    const QString& uploadId,
    quint64 offset,
    const QByteArray& chunkData,
    int idleTimeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    int delayMs = 0;
    {
        QMutexLocker locker(&m_Mutex);
        delayMs = m_Behavior.chunkDelayMs;
    }

    PutChunkResponse resp;
    bool timedOut = false;
    if (!sleepWithCancel(delayMs, idleTimeoutMs, cancelFlag, &timedOut)) {
        resp.error.kind = CompanionErrorKind::Cancelled;
        return resp;
    }
    if (timedOut) {
        resp.error.kind = CompanionErrorKind::Timeout;
        resp.error.retryable = true;
        return resp;
    }

    QMutexLocker locker(&m_Mutex);
    ++m_Counters.putChunkCalls;

    auto it = m_Sessions.find(uploadId);
    if (it == m_Sessions.end()) {
        resp.error.kind = CompanionErrorKind::NotFound;
        resp.error.httpStatus = 404;
        return resp;
    }

    UploadSession& session = it.value();
    if (session.state != QLatin1String("open")) {
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        resp.error.code = QStringLiteral("session_not_open");
        return resp;
    }

    if (offset != session.nextOffset) {
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        resp.error.code = QStringLiteral("offset_mismatch");
        resp.error.retryable = true;
        resp.error.nextOffset = session.nextOffset;
        return resp;
    }

    if (session.nextOffset + static_cast<quint64>(chunkData.size()) > session.declaredSize) {
        resp.error.kind = CompanionErrorKind::PayloadTooLarge;
        resp.error.httpStatus = 413;
        return resp;
    }

    session.buffer.append(chunkData);
    session.nextOffset += static_cast<quint64>(chunkData.size());

    if (m_Behavior.dropNextChunkAck) {
        m_Behavior.dropNextChunkAck = false;
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.retryable = true;
        resp.error.message = QStringLiteral("Simulated dropped chunk ACK");
        return resp;
    }

    resp.ok = true;
    resp.nextOffset = session.nextOffset;
    return resp;
}

UploadStatusResponse FakeUploadCompanionClient::getUploadStatus(
    const QString& uploadId,
    int,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    UploadStatusResponse resp;
    if (isCancelledFlag(cancelFlag)) {
        resp.error.kind = CompanionErrorKind::Cancelled;
        return resp;
    }

    QMutexLocker locker(&m_Mutex);
    ++m_Counters.getStatusCalls;

    if (m_Behavior.failStatusAfterDroppedCommit) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.retryable = true;
        resp.error.message = QStringLiteral("Simulated status check failure after dropped commit");
        return resp;
    }

    auto it = m_Sessions.find(uploadId);
    if (it == m_Sessions.end()) {
        resp.error.kind = CompanionErrorKind::NotFound;
        resp.error.httpStatus = 404;
        return resp;
    }

    const UploadSession& session = it.value();
    resp.ok = true;
    resp.state = session.state;
    resp.nextOffset = session.nextOffset;
    resp.mappingId = session.mappingId;
    resp.finalPath = session.finalPath;
    resp.size = session.declaredSize;
    resp.sha256 = session.sha256;
    return resp;
}

CommitUploadResponse FakeUploadCompanionClient::commitUpload(
    const QString& uploadId,
    const CommitUploadRequest& request,
    int,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    CommitUploadResponse resp;
    if (isCancelledFlag(cancelFlag)) {
        resp.error.kind = CompanionErrorKind::Cancelled;
        return resp;
    }

    QMutexLocker locker(&m_Mutex);
    ++m_Counters.commitCalls;

    auto it = m_Sessions.find(uploadId);
    if (it == m_Sessions.end()) {
        resp.error.kind = CompanionErrorKind::NotFound;
        resp.error.httpStatus = 404;
        return resp;
    }

    UploadSession& session = it.value();
    if (session.state == QLatin1String("committed")) {
        if (session.commitRequestId == request.requestId) {
            resp.ok = true;
            resp.state = session.state;
            resp.mappingId = session.mappingId;
            resp.finalPath = session.finalPath;
            resp.size = session.declaredSize;
            resp.sha256 = session.sha256;
            return resp;
        }
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        resp.error.code = QStringLiteral("already_committed");
        return resp;
    }

    if (session.state != QLatin1String("open")) {
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        return resp;
    }

    const QString actualSha =
        QString::fromLatin1(QCryptographicHash::hash(session.buffer, QCryptographicHash::Sha256).toHex())
            .toLower();
    if (static_cast<quint64>(session.buffer.size()) != request.size ||
        session.declaredSize != request.size ||
        actualSha != request.sha256.toLower()) {
        resp.error.kind = CompanionErrorKind::IntegrityMismatch;
        resp.error.httpStatus = 422;
        resp.error.code = QStringLiteral("integrity_mismatch");
        return resp;
    }

    const bool dropResp = m_Behavior.dropNextCommitResponse;
    if (dropResp) {
        m_Behavior.dropNextCommitResponse = false;
        if (!m_Behavior.commitStillPersistsOnDroppedResponse) {
            resp.error.kind = CompanionErrorKind::NetworkError;
            resp.error.retryable = true;
            resp.error.message = QStringLiteral("Simulated dropped commit before persist");
            return resp;
        }
    }

    const QString desired = Protocol::joinRelativePath(session.parentPath, session.name);
    if (session.conflictPolicy == QLatin1String("fail") &&
        m_Behavior.existingPathsByMapping[session.mappingId].contains(desired)) {
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        resp.error.code = QStringLiteral("name_conflict");
        return resp;
    }

    session.finalPath = allocateUniquePathLocked(
        session.mappingId, session.parentPath, session.name, false);
    session.state = QStringLiteral("committed");
    session.sha256 = actualSha;
    session.commitRequestId = request.requestId;

    CommittedFile committed;
    committed.mappingId = session.mappingId;
    committed.finalPath = session.finalPath;
    committed.data = session.buffer;
    committed.sha256 = actualSha;
    m_CommittedFiles.append(committed);

    if (dropResp) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.retryable = true;
        resp.error.message = QStringLiteral("Simulated dropped commit response after persist");
        return resp;
    }

    resp.ok = true;
    resp.state = session.state;
    resp.mappingId = session.mappingId;
    resp.finalPath = session.finalPath;
    resp.size = session.declaredSize;
    resp.sha256 = session.sha256;
    return resp;
}

CancelUploadResponse FakeUploadCompanionClient::cancelUpload(
    const QString& uploadId,
    int,
    const std::shared_ptr<std::atomic_bool>&)
{
    CancelUploadResponse resp;
    QMutexLocker locker(&m_Mutex);
    ++m_Counters.cancelCalls;

    auto it = m_Sessions.find(uploadId);
    if (it == m_Sessions.end()) {
        resp.ok = true; // Idempotent 204
        return resp;
    }

    UploadSession& session = it.value();
    if (session.state == QLatin1String("committed")) {
        resp.ok = false;
        resp.alreadyCommitted = true;
        resp.state = QStringLiteral("committed");
        resp.finalPath = session.finalPath;
        resp.error.kind = CompanionErrorKind::Conflict;
        resp.error.httpStatus = 409;
        resp.error.code = QStringLiteral("already_committed");
        resp.error.state = QStringLiteral("committed");
        resp.error.finalPath = session.finalPath;
        return resp;
    }

    session.state = QStringLiteral("cancelled");
    session.buffer.clear();
    m_CancelledUploadIds.append(uploadId);
    resp.ok = true;
    return resp;
}

UploadCompanionClientFactory FakeUploadCompanionClient::factoryForSharedInstance(
    const std::shared_ptr<FakeUploadCompanionClient>& sharedClient)
{
    return [sharedClient](const CompanionHostTarget& target, const CompanionClientIdentity& identity) {
        if (sharedClient) {
            sharedClient->bindTarget(target, identity);
        }
        return std::static_pointer_cast<IUploadCompanionClient>(sharedClient);
    };
}

UploadCompanionClientFactory FakeUploadCompanionClient::factoryFromBehavior(
    std::function<Behavior(const CompanionHostTarget&)> behaviorProvider)
{
    return [behaviorProvider = std::move(behaviorProvider)](
               const CompanionHostTarget& target, const CompanionClientIdentity& identity) {
        auto client = std::make_shared<FakeUploadCompanionClient>(
            behaviorProvider ? behaviorProvider(target) : Behavior{});
        client->bindTarget(target, identity);
        return std::static_pointer_cast<IUploadCompanionClient>(client);
    };
}

} // namespace UploadCompanion
