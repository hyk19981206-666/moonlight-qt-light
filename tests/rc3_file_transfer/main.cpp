#include "gui/filetransfercontroller.h"
#include "streaming/uploadcompanion/fakeuploadcompanionclient.h"

#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QWaitCondition>
#include <QtTest>
#include <rhi/qrhi.h>

#include <atomic>
#include <functional>
#include <memory>

// Provide minimal link symbol required by NvComputer default member initializer.
quint64 NvComputer::nextInstanceId()
{
    static std::atomic<quint64> next{1};
    return next.fetch_add(1);
}

namespace {

struct MockRemoteNode {
    bool isDirectory = false;
    QByteArray content;
    QDateTime modifiedAt = QDateTime(QDate(2026, 12, 6), QTime(10, 30, 0));
};

struct MockHostState {
    QMutex mutex;
    QWaitCondition cond;

    FileMapping::Capability capability;
    FileMapping::Error connectError;
    QList<FileMapping::RemoteMapping> mappings;

    // key: mappingId + ":" + normalizedPath
    QHash<QString, MockRemoteNode> nodes;
    QHash<QString, QStringList> childrenByDir; // key: mappingId + ":" + normalizedDirPath -> child names

    // Telemetry & hooks for deterministic concurrency tests
    std::atomic<int> fetchCount{0};
    std::atomic<int> connectCount{0};
    std::atomic<int> listCount{0};
    std::atomic<int> readCount{0};
    std::atomic<quint32> maxReadLengthSeen{0};

    // Optional list fault injection & live companion mirror for RC5 tests
    bool failNextList = false;
    FileMapping::Error nextListError = FileMapping::Error::make(
        FileMapping::ErrorKind::Timeout, QStringLiteral("Simulated 48020 list timeout after upload"));
    std::shared_ptr<UploadCompanion::FakeUploadCompanionClient> syncedCompanion;

    // Pause hook on Nth read call (1-based) to test mid-download cancellation cleanly
    int pauseOnReadIndex = 0;
    bool pausedInRead = false;
    bool releaseReadPause = false;

    void addMapping(const QString& id, const QString& displayName)
    {
        QMutexLocker locker(&mutex);
        FileMapping::RemoteMapping m;
        m.id = id;
        m.displayName = displayName;
        m.side = QStringLiteral("host");
        m.mode = QStringLiteral("read-only");
        m.capabilities = { QStringLiteral("list"), QStringLiteral("stat"), QStringLiteral("read") };
        mappings.append(m);
        childrenByDir.insert(id + QLatin1Char(':'), {});
    }

    void addDir(const QString& mappingId, const QString& relPath)
    {
        QMutexLocker locker(&mutex);
        const QString norm = FileTransferController::normalizeRemotePath(relPath);
        if (norm.isEmpty()) {
            return;
        }
        const QStringList parts = norm.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        QString parent;
        for (const QString& part : parts) {
            const QString cur = parent.isEmpty() ? part : (parent + QLatin1Char('/') + part);
            const QString key = mappingId + QLatin1Char(':') + cur;
            if (!nodes.contains(key)) {
                MockRemoteNode dirNode;
                dirNode.isDirectory = true;
                nodes.insert(key, dirNode);
                auto& kids = childrenByDir[mappingId + QLatin1Char(':') + parent];
                if (!kids.contains(part)) {
                    kids.append(part);
                }
                if (!childrenByDir.contains(key)) {
                    childrenByDir.insert(key, {});
                }
            }
            parent = cur;
        }
    }

    void addFile(const QString& mappingId, const QString& relPath, const QByteArray& data)
    {
        const QString norm = FileTransferController::normalizeRemotePath(relPath);
        const int slash = norm.lastIndexOf(QLatin1Char('/'));
        const QString parent = slash >= 0 ? norm.left(slash) : QString();
        const QString name = slash >= 0 ? norm.mid(slash + 1) : norm;
        if (!parent.isEmpty()) {
            addDir(mappingId, parent);
        }
        QMutexLocker locker(&mutex);
        MockRemoteNode fileNode;
        fileNode.isDirectory = false;
        fileNode.content = data;
        nodes.insert(mappingId + QLatin1Char(':') + norm, fileNode);
        auto& kids = childrenByDir[mappingId + QLatin1Char(':') + parent];
        if (!kids.contains(name)) {
            kids.append(name);
        }
    }

    static std::shared_ptr<MockHostState> createReadyDefault()
    {
        auto s = std::make_shared<MockHostState>();
        s->capability.available = true;
        s->capability.enabled = true;
        s->capability.listening = true;
        s->capability.port = 48020;
        s->capability.sessionToken = QStringLiteral("tok-rc3-test");
        s->capability.sessionEndpoint = QStringLiteral("/api/v1/file-mapping/session");
        s->capability.error = FileMapping::Error::none();
        return s;
    }
};

class MockProtocolClient : public FileMapping::ProtocolClient
{
public:
    explicit MockProtocolClient(std::shared_ptr<MockHostState> state)
        : m_State(std::move(state))
    {
    }

    FileMapping::Capability fetchCapability(int /*timeoutMs*/) override
    {
        m_State->fetchCount.fetch_add(1);
        QMutexLocker locker(&m_State->mutex);
        return m_State->capability;
    }

    FileMapping::Error connectSession(const FileMapping::Capability& /*capability*/, int /*timeoutMs*/) override
    {
        m_State->connectCount.fetch_add(1);
        QMutexLocker locker(&m_State->mutex);
        if (m_State->connectError.ok()) {
            m_ConnectedMappings = m_State->mappings;
        }
        return m_State->connectError;
    }

    QList<FileMapping::RemoteMapping> mappings() const override
    {
        return m_ConnectedMappings;
    }

    FileMapping::ListResult list(const QString& mappingId, const QString& path, int /*timeoutMs*/) override
    {
        m_State->listCount.fetch_add(1);
        FileMapping::ListResult res;
        std::shared_ptr<UploadCompanion::FakeUploadCompanionClient> companion;
        {
            QMutexLocker locker(&m_State->mutex);
            if (m_State->failNextList) {
                m_State->failNextList = false;
                res.error = m_State->nextListError;
                return res;
            }
            companion = m_State->syncedCompanion;
        }

        if (companion) {
            const QStringList dirs = companion->createdDirectories(mappingId);
            for (const QString& d : dirs) {
                m_State->addDir(mappingId, d);
            }
            const auto files = companion->committedFiles();
            for (const auto& f : files) {
                if (f.mappingId == mappingId) {
                    m_State->addFile(mappingId, f.finalPath, f.data);
                }
            }
        }

        QMutexLocker locker(&m_State->mutex);
        const QString norm = FileTransferController::normalizeRemotePath(path);
        const QString key = mappingId + QLatin1Char(':') + norm;
        if (!m_State->childrenByDir.contains(key)) {
            res.error = FileMapping::Error::make(FileMapping::ErrorKind::NotFound, QStringLiteral("not_found"));
            return res;
        }
        const QStringList names = m_State->childrenByDir.value(key);
        for (const QString& name : names) {
            const QString childPath = norm.isEmpty() ? name : (norm + QLatin1Char('/') + name);
            const QString childKey = mappingId + QLatin1Char(':') + childPath;
            const MockRemoteNode node = m_State->nodes.value(childKey);

            FileMapping::RemoteEntry e;
            e.mappingId = mappingId;
            e.path = childPath;
            e.displayName = name;
            e.directory = node.isDirectory;
            e.size = node.isDirectory ? 0 : static_cast<quint64>(node.content.size());
            e.modifiedAt = node.modifiedAt;
            res.entries.append(e);
        }
        return res;
    }

    FileMapping::StatResult stat(const QString& mappingId, const QString& path, int /*timeoutMs*/) override
    {
        FileMapping::StatResult res;
        QMutexLocker locker(&m_State->mutex);
        const QString norm = FileTransferController::normalizeRemotePath(path);
        const QString key = mappingId + QLatin1Char(':') + norm;
        if (!m_State->nodes.contains(key)) {
            res.error = FileMapping::Error::make(FileMapping::ErrorKind::NotFound, QStringLiteral("not_found"));
            return res;
        }
        const MockRemoteNode node = m_State->nodes.value(key);
        res.stat.exists = true;
        res.stat.directory = node.isDirectory;
        res.stat.size = node.isDirectory ? 0 : static_cast<quint64>(node.content.size());
        res.stat.modifiedAt = node.modifiedAt;
        return res;
    }

    FileMapping::ReadResult read(const QString& mappingId,
                                 const QString& path,
                                 quint64 offset,
                                 quint32 length,
                                 int /*timeoutMs*/) override
    {
        const int idx = m_State->readCount.fetch_add(1) + 1;
        quint32 prevMax = m_State->maxReadLengthSeen.load();
        while (length > prevMax && !m_State->maxReadLengthSeen.compare_exchange_weak(prevMax, length)) {}

        {
            QMutexLocker locker(&m_State->mutex);
            if (m_State->pauseOnReadIndex > 0 && idx == m_State->pauseOnReadIndex) {
                m_State->pausedInRead = true;
                m_State->cond.wakeAll();
                while (!m_State->releaseReadPause) {
                    m_State->cond.wait(&m_State->mutex, 100);
                }
            }
        }

        FileMapping::ReadResult res;
        QMutexLocker locker(&m_State->mutex);
        const QString norm = FileTransferController::normalizeRemotePath(path);
        const QString key = mappingId + QLatin1Char(':') + norm;
        if (!m_State->nodes.contains(key)) {
            res.error = FileMapping::Error::make(FileMapping::ErrorKind::NotFound, QStringLiteral("not_found"));
            return res;
        }
        const MockRemoteNode& node = m_State->nodes[key];
        if (node.isDirectory) {
            res.error = FileMapping::Error::make(FileMapping::ErrorKind::Unsupported, QStringLiteral("is_directory"));
            return res;
        }
        if (offset >= static_cast<quint64>(node.content.size())) {
            res.data.clear();
            return res;
        }
        const qsizetype avail = node.content.size() - static_cast<qsizetype>(offset);
        const qsizetype take = qMin<qsizetype>(avail, static_cast<qsizetype>(length));
        res.data = node.content.mid(static_cast<qsizetype>(offset), take);
        return res;
    }

private:
    std::shared_ptr<MockHostState> m_State;
    QList<FileMapping::RemoteMapping> m_ConnectedMappings;
};

QByteArray makeDeterministicBytes(int size, quint8 seed)
{
    QByteArray out(size, Qt::Uninitialized);
    for (int i = 0; i < size; ++i) {
        out[i] = static_cast<char>((i * 31 + seed * 17 + (i >> 8)) & 0xFF);
    }
    return out;
}

QStringList findPartFiles(const QString& rootDir)
{
    QStringList parts;
    QDirIterator it(rootDir, { QStringLiteral("*.part") },
                    QDir::Files | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        parts.append(it.next());
    }
    return parts;
}

FileTransferController::HostSnapshot makeHostSnapshot(const QString& uuid,
                                                      const QString& name,
                                                      bool online = true,
                                                      bool paired = true)
{
    FileTransferController::HostSnapshot snap;
    snap.found = true;
    snap.online = online;
    snap.paired = paired;
    snap.uuid = uuid;
    snap.name = name;
    snap.computer.uuid = uuid;
    snap.computer.name = name;
    snap.computer.state = online ? NvComputer::CS_ONLINE : NvComputer::CS_OFFLINE;
    snap.computer.pairState = paired ? NvComputer::PS_PAIRED : NvComputer::PS_NOT_PAIRED;
    return snap;
}

QVariantMap findTransferById(const QVariantList& list, const QString& id)
{
    for (const QVariant& v : list) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == id) {
            return m;
        }
    }
    return {};
}

bool colorClose(const QColor& a, const QColor& b, int tol = 14)
{
    return qAbs(a.red() - b.red()) <= tol &&
           qAbs(a.green() - b.green()) <= tol &&
           qAbs(a.blue() - b.blue()) <= tol;
}

// Deterministic pause wrapper around FakeUploadCompanionClient for mid-upload cancel & generation switch tests.
class PausableFakeCompanionClient : public UploadCompanion::IUploadCompanionClient
{
public:
    explicit PausableFakeCompanionClient(
        std::shared_ptr<UploadCompanion::FakeUploadCompanionClient> inner)
        : m_Inner(std::move(inner))
    {
    }

    void pauseOnChunkNumber(int oneBasedChunkIndex)
    {
        QMutexLocker l(&m_PauseMutex);
        m_PauseOnChunkIndex = oneBasedChunkIndex;
        m_PausedInChunk = false;
        m_ReleaseChunkPause = false;
    }

    bool waitUntilPausedInChunk(int timeoutMs = 3000)
    {
        QMutexLocker l(&m_PauseMutex);
        QElapsedTimer wt;
        wt.start();
        while (!m_PausedInChunk && wt.elapsed() < timeoutMs) {
            m_PauseCond.wait(&m_PauseMutex, 50);
        }
        return m_PausedInChunk;
    }

    void releaseChunkPause()
    {
        QMutexLocker l(&m_PauseMutex);
        m_ReleaseChunkPause = true;
        m_PauseCond.wakeAll();
    }

    void bindTarget(const UploadCompanion::CompanionHostTarget& target,
                    const UploadCompanion::CompanionClientIdentity& identity) override
    {
        m_Inner->bindTarget(target, identity);
    }

    QString boundHostUuid() const override { return m_Inner->boundHostUuid(); }
    quint64 boundGeneration() const override { return m_Inner->boundGeneration(); }
    void clearConnectionCache() override { m_Inner->clearConnectionCache(); }

    UploadCompanion::CapabilityResponse probeCapability(
        const UploadCompanion::ProbeOptions& options,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        return m_Inner->probeCapability(options, cancelFlag);
    }

    UploadCompanion::MkdirResponse createDirectory(
        const UploadCompanion::MkdirRequest& request,
        int timeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        return m_Inner->createDirectory(request, timeoutMs, cancelFlag);
    }

    UploadCompanion::CreateUploadResponse createUpload(
        const UploadCompanion::CreateUploadRequest& request,
        int timeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        return m_Inner->createUpload(request, timeoutMs, cancelFlag);
    }

    UploadCompanion::PutChunkResponse uploadChunk(
        const QString& uploadId,
        quint64 offset,
        const QByteArray& chunkData,
        int idleTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        const int idx = m_ChunkSeq.fetch_add(1) + 1;
        {
            QMutexLocker l(&m_PauseMutex);
            if (m_PauseOnChunkIndex > 0 && idx == m_PauseOnChunkIndex) {
                m_PausedInChunk = true;
                m_PauseCond.wakeAll();
                while (!m_ReleaseChunkPause) {
                    if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
                        break;
                    }
                    m_PauseCond.wait(&m_PauseMutex, 30);
                }
            }
        }
        if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            UploadCompanion::PutChunkResponse resp;
            resp.error.kind = UploadCompanion::CompanionErrorKind::Cancelled;
            return resp;
        }
        return m_Inner->uploadChunk(uploadId, offset, chunkData, idleTimeoutMs, cancelFlag);
    }

    UploadCompanion::UploadStatusResponse getUploadStatus(
        const QString& uploadId,
        int timeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        return m_Inner->getUploadStatus(uploadId, timeoutMs, cancelFlag);
    }

    UploadCompanion::CommitUploadResponse commitUpload(
        const QString& uploadId,
        const UploadCompanion::CommitUploadRequest& request,
        int timeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        return m_Inner->commitUpload(uploadId, request, timeoutMs, cancelFlag);
    }

    UploadCompanion::CancelUploadResponse cancelUpload(
        const QString& uploadId,
        int timeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag) override
    {
        return m_Inner->cancelUpload(uploadId, timeoutMs, cancelFlag);
    }

    std::shared_ptr<UploadCompanion::FakeUploadCompanionClient> inner() const { return m_Inner; }

private:
    std::shared_ptr<UploadCompanion::FakeUploadCompanionClient> m_Inner;
    std::atomic<int> m_ChunkSeq{0};
    QMutex m_PauseMutex;
    QWaitCondition m_PauseCond;
    int m_PauseOnChunkIndex = 0;
    bool m_PausedInChunk = false;
    bool m_ReleaseChunkPause = false;
};

QString writeLocalFile(const QString& dirPath, const QString& relPath, const QByteArray& content)
{
    const QString fullPath = QDir(dirPath).filePath(relPath);
    QDir().mkpath(QFileInfo(fullPath).absolutePath());
    QFile f(fullPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    if (!content.isEmpty() && f.write(content) != content.size()) {
        return {};
    }
    f.close();
    return QDir::cleanPath(fullPath);
}

QString sha256Hex(const QByteArray& data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()).toLower();
}

QString resolveScreenshotDir()
{
    const QString envDir = qEnvironmentVariable("RC5_SCREENSHOT_DIR").trimmed();
    if (!envDir.isEmpty()) {
        return envDir;
    }
    return QStringLiteral(MOONLIGHT_SCREENSHOT_DIR);
}

} // namespace

class Rc3FileTransferTest : public QObject
{
    Q_OBJECT

private slots:
    void testCapabilityStatesAndHonestGuides();
    void testMultiMappingAndNestedBrowseNavigation();
    void testLocalBrowsingAndFolderCreation();
    void testSingleAndMultiFileChunkedDownloadWithByteVerification();
    void testDuplicateFilenameDoesNotOverwrite();
    void testRecursiveDirectoryDownloadWithByteVerification();
    void testCancelMidDownloadCleansPartFiles();
    void testClearFinishedTransfersKeepsActive();
    void testReadOnlyUploadHonestRejection();
    void testOffscreenRenderUuFileTransferWindow();

    // RC5 bidirectional upload companion integration & UI tests (11 named cases)
    void testRc5NoCompanionDegradesToReadOnly();
    void testRc5CompanionFiveSecondBlackholeNeverBlocksReadOnly();
    void testRc5CompanionAuthFailedPinMismatchRejectsWrite();
    void testRc5UnauthorizedMappingRejectedAndWritableMappingEnablesUpload();
    void testRc5SingleAndMultiFileUploadWithProgressAndRefresh();
    void testRc5RecursiveFolderWithEmptyDirAndServerRename();
    void testRc5RemoteCreateFolderSuccessAndConflict();
    void testRc5CancelMidUploadIssuesDeleteAndPreservesCommitted();
    void testRc5GenerationSwitchDropsStaleCallbacks();
    void testRc5CommitLostPendingVerifyAndRefreshFailureSeparated();
    void testRc5CompanionHostSettingsAndOffscreenBidirectionalUi();
};

void Rc3FileTransferTest::testCapabilityStatesAndHonestGuides()
{
    auto mockState = MockHostState::createReadyDefault();
    QHash<QString, FileTransferController::HostSnapshot> hosts;
    hosts.insert(QStringLiteral("host-online"), makeHostSnapshot(QStringLiteral("host-online"), QStringLiteral("RemoteHost"), true, true));
    hosts.insert(QStringLiteral("host-offline"), makeHostSnapshot(QStringLiteral("host-offline"), QStringLiteral("离线机"), false, true));
    hosts.insert(QStringLiteral("host-unpaired"), makeHostSnapshot(QStringLiteral("host-unpaired"), QStringLiteral("未配对机"), true, false));

    FileTransferController ctrl(
        [&hosts](const QString& uuid) { return hosts.value(uuid); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    // 1. Offline host
    ctrl.openForHost(QStringLiteral("host-offline"), QStringLiteral("离线机"));
    QCOMPARE(ctrl.remoteStatus(), QStringLiteral("offline"));
    QVERIFY(!ctrl.remoteReady());
    QVERIFY(!ctrl.remoteGuideMessage().isEmpty());

    // 2. Unpaired host
    ctrl.openForHost(QStringLiteral("host-unpaired"), QStringLiteral("未配对机"));
    QCOMPARE(ctrl.remoteStatus(), QStringLiteral("unpaired"));
    QVERIFY(ctrl.remoteGuideMessage().contains(QStringLiteral("配对")));

    // 3. HTTP 404 -> not_shared with honest guide
    {
        QMutexLocker l(&mockState->mutex);
        mockState->capability.available = false;
        mockState->capability.enabled = false;
        mockState->capability.error = FileMapping::Error::make(
            FileMapping::ErrorKind::NotFound, QStringLiteral("Capability request failed with HTTP 404: Not Found"));
    }
    ctrl.openForHost(QStringLiteral("host-online"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("not_shared"), 3000);
    QVERIFY(ctrl.remoteGuideMessage().contains(QStringLiteral("404")));

    // 4. !enabled -> not_shared
    {
        QMutexLocker l(&mockState->mutex);
        mockState->capability.error = FileMapping::Error::none();
        mockState->capability.enabled = false;
        mockState->capability.listening = false;
    }
    ctrl.retryRemoteConnection();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("not_shared"), 3000);
    QVERIFY(ctrl.remoteGuideMessage().contains(QStringLiteral("右键")));

    // 5. enabled but !listening -> starting
    {
        QMutexLocker l(&mockState->mutex);
        mockState->capability.enabled = true;
        mockState->capability.listening = false;
        mockState->capability.port = 0;
    }
    ctrl.retryRemoteConnection();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("starting"), 3000);

    // 6. Timeout error -> error
    {
        QMutexLocker l(&mockState->mutex);
        mockState->capability.error = FileMapping::Error::make(
            FileMapping::ErrorKind::Timeout, QStringLiteral("Timed out while fetching file mapping capability"));
    }
    ctrl.retryRemoteConnection();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("error"), 3000);
    QVERIFY(ctrl.remoteStatusTitle().contains(QStringLiteral("超时")));

    // 7. Connected but empty mappings -> not_shared
    {
        QMutexLocker l(&mockState->mutex);
        mockState->capability.error = FileMapping::Error::none();
        mockState->capability.available = true;
        mockState->capability.enabled = true;
        mockState->capability.listening = true;
        mockState->capability.port = 48020;
        mockState->capability.sessionToken = QStringLiteral("tok-empty");
        mockState->mappings.clear();
    }
    ctrl.retryRemoteConnection();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("not_shared"), 3000);
    QVERIFY(ctrl.remoteStatusTitle().contains(QStringLiteral("暂无共享")));

    // 8. Add mappings and retry -> ready
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("共享文档"));
    mockState->addMapping(QStringLiteral("m2"), QStringLiteral("游戏录像"));
    ctrl.retryRemoteConnection();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QVERIFY(ctrl.remoteReady());
    QCOMPARE(ctrl.remoteEntries().size(), 2);
}

void Rc3FileTransferTest::testMultiMappingAndNestedBrowseNavigation()
{
    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("docs"), QStringLiteral("共享文档"));
    mockState->addMapping(QStringLiteral("media"), QStringLiteral("媒体库"));
    mockState->addFile(QStringLiteral("docs"), QStringLiteral("readme.txt"), QByteArray("hello"));
    mockState->addFile(QStringLiteral("docs"), QStringLiteral("projects/alpha/spec.md"), QByteArray("# Spec"));
    mockState->addFile(QStringLiteral("media"), QStringLiteral("clip.mp4"), QByteArray("123456"));

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-1"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 2);
    QCOMPARE(ctrl.remoteDisplayPath(), QStringLiteral("远端共享根目录"));
    QVERIFY(!ctrl.remoteCanGoUp());

    // Enter mapping root "docs"
    ctrl.openRemoteEntry(QStringLiteral("docs:"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteCurrentMappingId(), QStringLiteral("docs"), 3000);
    QCOMPARE(ctrl.remoteCurrentPath(), QString());
    QCOMPARE(ctrl.remoteEntries().size(), 2); // "projects" dir + "readme.txt"
    QVERIFY(ctrl.remoteEntries().at(0).toMap().value(QStringLiteral("isDirectory")).toBool()); // dirs first
    QCOMPARE(ctrl.remoteEntries().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("projects"));
    QVERIFY(ctrl.remoteCanGoBack());
    QVERIFY(ctrl.remoteCanGoUp());

    // Enter nested "projects/alpha"
    ctrl.listRemote(QStringLiteral("docs"), QStringLiteral("projects/alpha"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteCurrentPath(), QStringLiteral("projects/alpha"), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 1);
    QCOMPARE(ctrl.remoteEntries().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("spec.md"));
    QCOMPARE(ctrl.remoteDisplayPath(), QStringLiteral("共享文档 / projects/alpha"));

    // Go up -> "projects"
    ctrl.goRemoteUp();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteCurrentPath(), QStringLiteral("projects"), 3000);

    // Go back -> "projects/alpha"
    ctrl.goRemoteBack();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteCurrentPath(), QStringLiteral("projects/alpha"), 3000);

    // Navigate via path dropdown to root (index 0)
    ctrl.navigateRemotePathOption(0);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteCurrentMappingId(), QString(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 2);
}

void Rc3FileTransferTest::testLocalBrowsingAndFolderCreation()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    FileTransferController ctrl(
        [](const QString&) { return FileTransferController::HostSnapshot{}; },
        [](const NvComputer&) -> FileMapping::ProtocolClientPtr { return nullptr; });

    // Initially at "此电脑"
    QCOMPARE(ctrl.localCurrentPath(), QString());
    QCOMPARE(ctrl.localDisplayPath(), QStringLiteral("此电脑"));
    QVERIFY(!ctrl.localCanCreateFolder());
    QVERIFY(!ctrl.localEntries().isEmpty());

    // Navigate to temp directory
    ctrl.navigateLocal(tmpDir.path());
    QVERIFY(!ctrl.localCurrentPath().isEmpty());
    QVERIFY(ctrl.localCanCreateFolder());
    QVERIFY(ctrl.localCanGoBack());
    QVERIFY(ctrl.localCanGoUp());

    // Invalid folder name rejected
    QVERIFY(!ctrl.createLocalFolder(QStringLiteral("bad/name")));
    // Valid folder created
    QVERIFY(ctrl.createLocalFolder(QStringLiteral("新建测试目录")));
    QVERIFY(QDir(tmpDir.path()).exists(QStringLiteral("新建测试目录")));
    // Duplicate rejected
    QVERIFY(!ctrl.createLocalFolder(QStringLiteral("新建测试目录")));

    // Navigate into child folder and back
    ctrl.openLocalEntry(QDir(tmpDir.path()).filePath(QStringLiteral("新建测试目录")));
    QVERIFY(ctrl.localCurrentPath().endsWith(QStringLiteral("新建测试目录")));
    ctrl.goLocalUp();
    QCOMPARE(QDir::cleanPath(ctrl.localCurrentPath()).toLower(), QDir::cleanPath(tmpDir.path()).toLower());
}

void Rc3FileTransferTest::testSingleAndMultiFileChunkedDownloadWithByteVerification()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("share"), QStringLiteral("共享目录"));

    // 700 KiB + 123 bytes -> requires 3 x 256 KiB chunked read() calls
    const QByteArray largePayload = makeDeterministicBytes(700 * 1024 + 123, 7);
    const QByteArray smallPayload = QByteArray("中文内容测试 1234567890\n第二行");
    const QByteArray emptyPayload;

    mockState->addFile(QStringLiteral("share"), QStringLiteral("large_blob.bin"), largePayload);
    mockState->addFile(QStringLiteral("share"), QStringLiteral("中文说明.txt"), smallPayload);
    mockState->addFile(QStringLiteral("share"), QStringLiteral("empty.dat"), emptyPayload);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-dl"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("share"), QString());
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteEntries().size(), 3, 3000);

    ctrl.navigateLocal(tmpDir.path());
    ctrl.selectAllRemote(true);
    QCOMPARE(ctrl.selectedRemoteCount(), 3);
    QVERIFY(ctrl.downloadSelectedToCurrentLocal());
    QCOMPARE(ctrl.selectedRemoteCount(), 0);

    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 3, 5000);
    QCOMPARE(ctrl.activeTransferCount(), 0);

    // Verify chunk size respected (<= 256 KiB) and multiple chunks were fetched
    QVERIFY(mockState->maxReadLengthSeen.load() <= FileTransferController::kDownloadChunkBytes);
    QVERIFY(mockState->readCount.load() >= 4);

    // Byte-for-byte verification
    QFile fLarge(QDir(tmpDir.path()).filePath(QStringLiteral("large_blob.bin")));
    QVERIFY(fLarge.open(QIODevice::ReadOnly));
    QCOMPARE(fLarge.readAll(), largePayload);

    QFile fSmall(QDir(tmpDir.path()).filePath(QStringLiteral("中文说明.txt")));
    QVERIFY(fSmall.open(QIODevice::ReadOnly));
    QCOMPARE(fSmall.readAll(), smallPayload);

    QFile fEmpty(QDir(tmpDir.path()).filePath(QStringLiteral("empty.dat")));
    QVERIFY(fEmpty.exists());
    QCOMPARE(fEmpty.size(), 0);

    // Zero .part leftovers
    QCOMPARE(findPartFiles(tmpDir.path()), QStringList{});
}

void Rc3FileTransferTest::testDuplicateFilenameDoesNotOverwrite()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QByteArray originalLocal("ORIGINAL_LOCAL_CONTENT_MUST_STAY");
    const QByteArray remoteNew("REMOTE_DOWNLOADED_CONTENT_V2");

    {
        QFile existing(QDir(tmpDir.path()).filePath(QStringLiteral("report.txt")));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write(originalLocal), originalLocal.size());
    }

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("s"), QStringLiteral("文档"));
    mockState->addFile(QStringLiteral("s"), QStringLiteral("report.txt"), remoteNew);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-dup"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("s"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("s") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 1);

    // First download -> report(1).txt
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("s:report.txt") }, tmpDir.path()));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);

    // Second download -> report(2).txt
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("s:report.txt") }, tmpDir.path()));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 2, 3000);

    // Original file untouched
    QFile fOrig(QDir(tmpDir.path()).filePath(QStringLiteral("report.txt")));
    QVERIFY(fOrig.open(QIODevice::ReadOnly));
    QCOMPARE(fOrig.readAll(), originalLocal);

    // Auto-suffixed copies exist with exact remote bytes
    QFile fCopy1(QDir(tmpDir.path()).filePath(QStringLiteral("report(1).txt")));
    QVERIFY(fCopy1.open(QIODevice::ReadOnly));
    QCOMPARE(fCopy1.readAll(), remoteNew);

    QFile fCopy2(QDir(tmpDir.path()).filePath(QStringLiteral("report(2).txt")));
    QVERIFY(fCopy2.open(QIODevice::ReadOnly));
    QCOMPARE(fCopy2.readAll(), remoteNew);

    QCOMPARE(findPartFiles(tmpDir.path()), QStringList{});
}

void Rc3FileTransferTest::testRecursiveDirectoryDownloadWithByteVerification()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("work"), QStringLiteral("项目共享"));

    const QByteArray fileA = makeDeterministicBytes(300 * 1024 + 55, 3);
    const QByteArray fileB = QByteArray("deep nested payload!");
    mockState->addFile(QStringLiteral("work"), QStringLiteral("bundle/a.bin"), fileA);
    mockState->addFile(QStringLiteral("work"), QStringLiteral("bundle/nested/deep/b.txt"), fileB);
    mockState->addDir(QStringLiteral("work"), QStringLiteral("bundle/empty_sub"));

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-dir"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("work"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("work") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 1);

    // Download folder "bundle"
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("work:bundle") }, tmpDir.path()));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 5000);

    const QString bundleRoot = QDir(tmpDir.path()).filePath(QStringLiteral("bundle"));
    QVERIFY(QDir(bundleRoot).exists());
    QVERIFY(QDir(bundleRoot).exists(QStringLiteral("empty_sub")));

    QFile fA(QDir(bundleRoot).filePath(QStringLiteral("a.bin")));
    QVERIFY(fA.open(QIODevice::ReadOnly));
    QCOMPARE(fA.readAll(), fileA);

    QFile fB(QDir(bundleRoot).filePath(QStringLiteral("nested/deep/b.txt")));
    QVERIFY(fB.open(QIODevice::ReadOnly));
    QCOMPARE(fB.readAll(), fileB);

    // Second download creates bundle(1) without overwriting bundle
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("work:bundle") }, tmpDir.path()));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 2, 5000);
    QVERIFY(QDir(tmpDir.path()).exists(QStringLiteral("bundle(1)/nested/deep/b.txt")));

    QCOMPARE(findPartFiles(tmpDir.path()), QStringList{});
}

void Rc3FileTransferTest::testCancelMidDownloadCleansPartFiles()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("big"), QStringLiteral("大文件共享"));
    // 1.5 MiB -> 6 chunks of 256 KiB; pause on chunk #2 so we deterministically cancel mid-flight
    const QByteArray bigPayload = makeDeterministicBytes(6 * 256 * 1024, 11);
    mockState->addFile(QStringLiteral("big"), QStringLiteral("movie.mkv"), bigPayload);
    mockState->pauseOnReadIndex = 2;

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-cancel"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("big"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("big") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 1);

    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("big:movie.mkv") }, tmpDir.path()));
    const QString taskId = ctrl.transfers().first().toMap().value(QStringLiteral("id")).toString();
    QVERIFY(!taskId.isEmpty());

    // Wait until worker actually enters chunk #2 (meaning chunk #1 was already written into a .part file)
    {
        QMutexLocker l(&mockState->mutex);
        QElapsedTimer wt;
        wt.start();
        while (!mockState->pausedInRead && wt.elapsed() < 3000) {
            mockState->cond.wait(&mockState->mutex, 50);
        }
        QVERIFY(mockState->pausedInRead);
    }

    // Confirm a .part file currently exists while mid-transfer
    QVERIFY(!findPartFiles(tmpDir.path()).isEmpty());

    // Cancel task and release mock read pause
    ctrl.cancelTransfer(taskId);
    {
        QMutexLocker l(&mockState->mutex);
        mockState->releaseReadPause = true;
        mockState->cond.wakeAll();
    }

    QTRY_COMPARE_WITH_TIMEOUT(
        findTransferById(ctrl.transfers(), taskId).value(QStringLiteral("status")).toString(),
        QStringLiteral("cancelled"),
        3000);

    // .part file must be deleted immediately and final file must not exist
    QCOMPARE(findPartFiles(tmpDir.path()), QStringList{});
    QVERIFY(!QFileInfo::exists(QDir(tmpDir.path()).filePath(QStringLiteral("movie.mkv"))));
}

void Rc3FileTransferTest::testClearFinishedTransfersKeepsActive()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("q"), QStringLiteral("共享"));
    mockState->addFile(QStringLiteral("q"), QStringLiteral("first.txt"), QByteArray("done-fast"));
    mockState->addFile(QStringLiteral("q"), QStringLiteral("second.bin"), makeDeterministicBytes(512 * 1024, 5));

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-q"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("q"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("q") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 2);

    // First download finishes
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("q:first.txt") }, tmpDir.path()));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);

    // Pause on next read (readCount is 1 after first.txt -> pause on index 2)
    {
        QMutexLocker l(&mockState->mutex);
        mockState->pauseOnReadIndex = mockState->readCount.load() + 1;
        mockState->pausedInRead = false;
        mockState->releaseReadPause = false;
    }

    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("q:second.bin") }, tmpDir.path()));
    {
        QMutexLocker l(&mockState->mutex);
        QElapsedTimer wt;
        wt.start();
        while (!mockState->pausedInRead && wt.elapsed() < 3000) {
            mockState->cond.wait(&mockState->mutex, 50);
        }
        QVERIFY(mockState->pausedInRead);
    }

    QCOMPARE(ctrl.transfers().size(), 2);
    QVERIFY(ctrl.hasActiveTransfers());
    QVERIFY(ctrl.hasFinishedTransfers());

    // Clear finished removes only completed first.txt, keeps active second.bin
    ctrl.clearFinishedTransfers();
    QCOMPARE(ctrl.transfers().size(), 1);
    QCOMPARE(ctrl.transfers().first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("second.bin"));

    // Release and finish second.bin, then clear all
    {
        QMutexLocker l(&mockState->mutex);
        mockState->releaseReadPause = true;
        mockState->cond.wakeAll();
    }
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);
    ctrl.clearFinishedTransfers();
    QCOMPARE(ctrl.transfers().size(), 0);
}

void Rc3FileTransferTest::testReadOnlyUploadHonestRejection()
{
    FileTransferController ctrl(
        [](const QString&) { return FileTransferController::HostSnapshot{}; },
        [](const NvComputer&) -> FileMapping::ProtocolClientPtr { return nullptr; });

    QCOMPARE(ctrl.uploadSupported(), false);
    QCOMPARE(ctrl.remoteReadOnly(), true);
    QVERIFY(ctrl.uploadUnsupportedMessage().contains(QStringLiteral("只读")));

    QSignalSpy rejectedSpy(&ctrl, &FileTransferController::uploadRejected);
    QCOMPARE(ctrl.requestUploadSelected(), false);
    QCOMPARE(ctrl.uploadLocalPaths({ QStringLiteral("C:/fake.txt") }), false);
    QCOMPARE(rejectedSpy.count(), 2);
    QCOMPARE(ctrl.lastNoticeKind(), QStringLiteral("warning"));
    QVERIFY(ctrl.lastNoticeMessage().contains(QStringLiteral("只读")));
    // Never fakes any upload transfer entry
    QCOMPARE(ctrl.transfers().size(), 0);
}

void Rc3FileTransferTest::testOffscreenRenderUuFileTransferWindow()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("share"), QStringLiteral("共享文档"));
    mockState->addFile(QStringLiteral("share"), QStringLiteral("G23+G24整合驱动.zip"), makeDeterministicBytes(48 * 1024, 1));
    mockState->addFile(QStringLiteral("share"), QStringLiteral("项目需求文档.pdf"), makeDeterministicBytes(16 * 1024, 2));
    mockState->addDir(QStringLiteral("share"), QStringLiteral("测试录像"));

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        });

    ctrl.openForHost(QStringLiteral("host-ui"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("share"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("share") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 3);

    // Complete one real download so transfer list is populated
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("share:G23+G24整合驱动.zip") }, tmpDir.path()));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);

    // Select one remote item so "← 下载 (1)" lights up in UU primary blue #3A7BFB
    ctrl.toggleRemoteSelection(QStringLiteral("share:项目需求文档.pdf"));
    QCOMPARE(ctrl.selectedRemoteCount(), 1);

    // Offscreen D3D11 RHI render of UuFileTransferWindow.qml (never shows any foreground OS window)
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    const int logicalW = 960;
    const int logicalH = 620;
    const qreal dpr = 2.0;

    auto renderControl = std::make_unique<QQuickRenderControl>();
    auto offscreenWindow = std::make_unique<QQuickWindow>(renderControl.get());
    offscreenWindow->setGeometry(0, 0, logicalW, logicalH);
    offscreenWindow->resize(logicalW, logicalH);
    offscreenWindow->contentItem()->setSize(QSizeF(logicalW, logicalH));

    auto engine = std::make_unique<QQmlEngine>();
    engine->addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));

    const QUrl qmlUrl = QUrl::fromLocalFile(
        QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuFileTransferWindow.qml"));
    QQmlComponent component(engine.get(), qmlUrl);
    if (component.isError()) {
        qWarning() << "QML errors:" << component.errors();
    }
    QVERIFY2(!component.isError(), "UuFileTransferWindow.qml failed to load");

    std::unique_ptr<QObject> winObj(component.create());
    QVERIFY(winObj != nullptr);
    QVERIFY(winObj->setProperty("controller", QVariant::fromValue(static_cast<QObject*>(&ctrl))));

    QQuickItem* rootPane = winObj->findChild<QQuickItem*>(QStringLiteral("fileTransferRootPane"));
    QVERIFY(rootPane != nullptr);
    rootPane->setParentItem(offscreenWindow->contentItem());
    rootPane->setSize(QSizeF(logicalW, logicalH));

    QVERIFY(renderControl->initialize());
    QRhi* rhi = renderControl->rhi();
    QVERIFY(rhi != nullptr);

    const QSize pixelSize(qRound(logicalW * dpr), qRound(logicalH * dpr));
    std::unique_ptr<QRhiTexture> tex(rhi->newTexture(
        QRhiTexture::RGBA8, pixelSize, 1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    QVERIFY(tex->create());
    std::unique_ptr<QRhiRenderBuffer> ds(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixelSize, 1));
    QVERIFY(ds->create());
    std::unique_ptr<QRhiTextureRenderTarget> rt(rhi->newTextureRenderTarget({ tex.get(), ds.get() }));
    std::unique_ptr<QRhiRenderPassDescriptor> rp(rt->newCompatibleRenderPassDescriptor());
    rt->setRenderPassDescriptor(rp.get());
    QVERIFY(rt->create());

    QQuickRenderTarget qrt = QQuickRenderTarget::fromRhiRenderTarget(rt.get());
    qrt.setDevicePixelRatio(dpr);
    offscreenWindow->setRenderTarget(qrt);

    auto renderOnce = [&]() -> QImage {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        renderControl->polishItems();
        renderControl->beginFrame();
        renderControl->sync();
        renderControl->render();

        QRhiReadbackResult rb;
        bool rbDone = false;
        rb.completed = [&rbDone]() { rbDone = true; };
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(tex.get()), &rb);
        renderControl->commandBuffer()->resourceUpdate(batch);
        renderControl->endFrame();
        if (!rbDone) {
            rhi->finish();
        }
        if (rb.data.isEmpty() || !rb.pixelSize.isValid()) {
            return {};
        }
        QImage img(reinterpret_cast<const uchar*>(rb.data.constData()),
                   rb.pixelSize.width(), rb.pixelSize.height(),
                   QImage::Format_RGBA8888_Premultiplied);
        QImage frame = img.copy();
        if (rhi->isYUpInFramebuffer()) {
            frame = frame.flipped(Qt::Vertical);
        }
        frame.setDevicePixelRatio(dpr);
        return frame;
    };

    // Settle layout across two frames
    renderOnce();
    const QImage out = renderOnce();
    QVERIFY(!out.isNull());

    // Verify dual-pane and transfer card geometry settled cleanly
    QQuickItem* localCard = rootPane->findChild<QQuickItem*>(QStringLiteral("localPaneCard"));
    QQuickItem* remoteCard = rootPane->findChild<QQuickItem*>(QStringLiteral("remotePaneCard"));
    QQuickItem* transferCard = rootPane->findChild<QQuickItem*>(QStringLiteral("transferListCard"));
    QVERIFY(localCard && localCard->width() > 380 && localCard->height() > 260);
    QVERIFY(remoteCard && remoteCard->width() > 380 && remoteCard->height() > 260);
    QVERIFY(transferCard && transferCard->width() > 860 && transferCard->height() >= 180);

    // Assert light UU background (#F7FBFE) at corner & white card body
    const QColor cornerBg = out.pixelColor(8, 8);
    QVERIFY2(colorClose(cornerBg, QColor(0xF7, 0xFB, 0xFE), 16),
             qPrintable(QStringLiteral("Unexpected bg color: %1").arg(cornerBg.name())));

    const QColor cardBg = out.pixelColor(qRound(120 * dpr), qRound(180 * dpr));
    QVERIFY2(colorClose(cardBg, QColor(0xFF, 0xFF, 0xFF), 16),
             qPrintable(QStringLiteral("Unexpected local card bg: %1").arg(cardBg.name())));

    // Save offscreen screenshot evidence
    const QString outDir = resolveScreenshotDir();
    QDir().mkpath(outDir);
    const QString screenshotPath = QDir(outDir).filePath(QStringLiteral("rc3_04_file_transfer.png"));
    QVERIFY(out.save(screenshotPath));

    // Clean teardown in strict order before QQmlEngine/QQuickRenderControl destruction
    rootPane->setParentItem(nullptr);
    renderControl->invalidate();
    rt.reset();
    rp.reset();
    ds.reset();
    tex.reset();
    winObj.reset();
    offscreenWindow.reset();
    engine.reset();
    renderControl.reset();
}

// ============================================================================
// RC5 Bidirectional Upload Companion Integration & UI Tests
// ============================================================================

void Rc3FileTransferTest::testRc5NoCompanionDegradesToReadOnly()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("共享文档"));
    const QByteArray payload("readonly-still-works-without-companion");
    mockState->addFile(QStringLiteral("m1"), QStringLiteral("notes.txt"), payload);

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = false; // Connection refused / not running
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    ctrl.openForHost(QStringLiteral("host-nocomp"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("not_detected"), 3000);

    // Honest degradation message (must NOT claim host definitely didn't install companion)
    QVERIFY(!ctrl.companionReady());
    QVERIFY(!ctrl.uploadSupported());
    QVERIFY(ctrl.remoteReadOnly());
    QVERIFY(ctrl.companionStatusMessage().contains(QStringLiteral("未检测到被控端上传伴侣服务")));
    QVERIFY(ctrl.companionStatusMessage().contains(QStringLiteral("当前仅可浏览和下载")));

    // Browse and download remain 100% functional
    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 1);
    QVERIFY(!ctrl.currentRemoteWritable());
    QVERIFY(!ctrl.canUpload());

    const QString localFile = writeLocalFile(tmpDir.path(), QStringLiteral("local.txt"), QByteArray("abc"));
    QVERIFY(!localFile.isEmpty());
    QSignalSpy rejectedSpy(&ctrl, &FileTransferController::uploadRejected);
    QCOMPARE(ctrl.uploadLocalPaths({ localFile }), false);
    QCOMPARE(rejectedSpy.count(), 1);
    QCOMPARE(ctrl.transfers().size(), 0);

    // Download still succeeds byte-for-byte
    const QString dlDir = QDir(tmpDir.path()).filePath(QStringLiteral("dl"));
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("m1:notes.txt") }, dlDir));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);
    QFile f(QDir(dlDir).filePath(QStringLiteral("notes.txt")));
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), payload);
}

void Rc3FileTransferTest::testRc5CompanionFiveSecondBlackholeNeverBlocksReadOnly()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("共享目录"));
    const QByteArray dlPayload = makeDeterministicBytes(128 * 1024, 9);
    mockState->addFile(QStringLiteral("m1"), QStringLiteral("fast_read.bin"), dlPayload);

    // Simulate a 5-second blackhole on the companion port
    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.probeDelayMs = 5000;
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("黑洞主机")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    // Give auto-probe a 5s budget too so the blackhole stays actively hanging during the read test
    UploadCompanion::ProbeOptions longAuto;
    longAuto.singleAddressTimeoutMs = 5000;
    longAuto.totalBudgetMs = 5000;
    ctrl.setCompanionProbeOptions(longAuto, UploadCompanion::ProbeOptions::manualRetryDefaults());

    QElapsedTimer timer;
    timer.start();
    ctrl.openForHost(QStringLiteral("host-bh"), QStringLiteral("黑洞主机"));

    // Companion is probing asynchronously, while 48020 read-only connect/list/download finish immediately
    QCOMPARE(ctrl.companionStatus(), QStringLiteral("probing"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 2000);

    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 2000);
    QCOMPARE(ctrl.remoteEntries().size(), 1);

    const QString dlDir = QDir(tmpDir.path()).filePath(QStringLiteral("dl"));
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("m1:fast_read.bin") }, dlDir));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 2000);

    const qint64 readElapsedMs = timer.elapsed();
    // Read-only list + download MUST finish well before the 5000 ms companion blackhole expires
    QVERIFY2(readElapsedMs < 2000,
             qPrintable(QStringLiteral("Read-only path was blocked by companion blackhole: %1 ms").arg(readElapsedMs)));
    QCOMPARE(ctrl.companionStatus(), QStringLiteral("probing"));

    QFile f(QDir(dlDir).filePath(QStringLiteral("fast_read.bin")));
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), dlPayload);

    // Manual retryCompanionProbe must NOT disconnect or reset 48020 browsing
    const int fetchBefore = mockState->fetchCount.load();
    const int connectBefore = mockState->connectCount.load();
    beh.probeDelayMs = 0;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m1") };
    fakeCompanion->setBehavior(beh);
    ctrl.retryCompanionProbe();

    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);
    QCOMPARE(ctrl.remoteCurrentMappingId(), QStringLiteral("m1"));
    QCOMPARE(mockState->fetchCount.load(), fetchBefore);
    QCOMPARE(mockState->connectCount.load(), connectBefore);
}

void Rc3FileTransferTest::testRc5CompanionAuthFailedPinMismatchRejectsWrite()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("共享目录"));
    mockState->addFile(QStringLiteral("m1"), QStringLiteral("doc.txt"), QByteArray("read-ok"));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.forcedProbeError = UploadCompanion::CompanionErrorKind::TlsPinMismatch;
    beh.forcedProbeErrorMessage = QStringLiteral("Server certificate pin mismatch");
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("错Pin机")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    ctrl.openForHost(QStringLiteral("host-pin"), QStringLiteral("错Pin机"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("auth_failed"), 3000);

    QVERIFY(!ctrl.companionReady());
    QVERIFY(!ctrl.currentRemoteWritable());
    QVERIFY(ctrl.companionStatusMessage().contains(QStringLiteral("指纹不匹配")));
    QVERIFY(ctrl.companionStatusMessage().contains(QStringLiteral("切勿关闭")));

    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);

    const QString srcFile = writeLocalFile(tmpDir.path(), QStringLiteral("secret.txt"), QByteArray("hello"));
    QSignalSpy rejectedSpy(&ctrl, &FileTransferController::uploadRejected);
    QCOMPARE(ctrl.uploadLocalPaths({ srcFile }), false);
    QCOMPARE(rejectedSpy.count(), 1);
    QVERIFY(fakeCompanion->committedFiles().isEmpty());

    // Also test TlsHandshakeFailed (client cert not authorized)
    beh.forcedProbeError = UploadCompanion::CompanionErrorKind::TlsHandshakeFailed;
    beh.forcedProbeErrorMessage = QStringLiteral("mTLS client certificate rejected");
    fakeCompanion->setBehavior(beh);
    ctrl.retryCompanionProbe();
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("auth_failed"), 3000);
    QVERIFY(ctrl.companionStatusMessage().contains(QStringLiteral("mTLS")));
    QVERIFY(!ctrl.currentRemoteWritable());
}

void Rc3FileTransferTest::testRc5UnauthorizedMappingRejectedAndWritableMappingEnablesUpload()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("只读资料"));
    mockState->addMapping(QStringLiteral("m2"), QStringLiteral("可写收件箱"));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m2") }; // Only m2 is authorized writable
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    const QString localFile = writeLocalFile(tmpDir.path(), QStringLiteral("sendme.txt"), QByteArray("payload"));
    ctrl.navigateLocal(tmpDir.path());
    ctrl.toggleLocalSelection(localFile);
    QCOMPARE(ctrl.selectedLocalCount(), 1);

    ctrl.openForHost(QStringLiteral("host-perm"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);

    // 1. Virtual root: companion is ready, but virtual root cannot be uploaded to
    QVERIFY(!ctrl.currentRemoteWritable());
    QVERIFY(!ctrl.canUpload());
    QVERIFY(!ctrl.remoteCanCreateFolder());

    // 2. Unauthorized mapping m1: companionStatus reports unauthorized_mapping and rejects upload
    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.companionStatus(), QStringLiteral("unauthorized_mapping"));
    QVERIFY(!ctrl.currentRemoteWritable());
    QVERIFY(!ctrl.canUpload());
    QVERIFY(!ctrl.remoteCanCreateFolder());
    QSignalSpy rejectedSpy(&ctrl, &FileTransferController::uploadRejected);
    QCOMPARE(ctrl.requestUploadSelected(), false);
    QCOMPARE(rejectedSpy.count(), 1);

    // 3. Switch to writable mapping m2: "发送 →" and remote mkdir both enable
    ctrl.listRemote(QStringLiteral("m2"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m2") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.companionStatus(), QStringLiteral("ready"));
    QVERIFY(ctrl.currentRemoteWritable());
    QVERIFY(ctrl.canUpload());
    QVERIFY(ctrl.remoteCanCreateFolder());
    QVERIFY(!ctrl.remoteReadOnly());
}

void Rc3FileTransferTest::testRc5SingleAndMultiFileUploadWithProgressAndRefresh()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("可写文档"));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m1") };
    beh.maxChunkBytes = 64 * 1024;
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);
    mockState->syncedCompanion = fakeCompanion;

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    const QByteArray payloadA = makeDeterministicBytes(180 * 1024 + 37, 13); // 3 chunks
    const QByteArray payloadB = QByteArray("中文上传多选文件验证 2026!");
    const QByteArray payloadEmpty;
    const QString fA = writeLocalFile(tmpDir.path(), QStringLiteral("data_a.bin"), payloadA);
    const QString fB = writeLocalFile(tmpDir.path(), QStringLiteral("中文报告.txt"), payloadB);
    const QString fEmpty = writeLocalFile(tmpDir.path(), QStringLiteral("zero.dat"), payloadEmpty);

    ctrl.openForHost(QStringLiteral("host-up"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);

    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);
    QCOMPARE(ctrl.remoteEntries().size(), 0);

    // Select all 3 local files via UI selection and invoke requestUploadSelected()
    ctrl.navigateLocal(tmpDir.path());
    ctrl.toggleLocalSelection(fA);
    ctrl.toggleLocalSelection(fB);
    ctrl.toggleLocalSelection(fEmpty);
    QVERIFY(ctrl.canUpload());

    const int listCountBefore = mockState->listCount.load();
    QVERIFY(ctrl.requestUploadSelected());
    QCOMPARE(ctrl.selectedLocalCount(), 0);

    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 3, 5000);
    QCOMPARE(ctrl.activeTransferCount(), 0);

    // Verify transfer model entries have direction=upload, full bytes, and authoritative remote target names
    const QVariantList items = ctrl.transfers();
    QCOMPARE(items.size(), 3);
    for (const QVariant& v : items) {
        const QVariantMap m = v.toMap();
        QCOMPARE(m.value(QStringLiteral("direction")).toString(), QStringLiteral("upload"));
        QCOMPARE(m.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(m.value(QStringLiteral("refreshPending")).toBool(), false);
        QVERIFY(!m.value(QStringLiteral("actualTargetName")).toString().isEmpty());
    }

    // Verify exact committed bytes & SHA-256 on companion
    const auto committed = fakeCompanion->committedFiles();
    QCOMPARE(committed.size(), 3);
    QHash<QString, QByteArray> committedByPath;
    for (const auto& cf : committed) {
        committedByPath.insert(cf.finalPath, cf.data);
        QCOMPARE(cf.sha256, sha256Hex(cf.data));
    }
    QCOMPARE(committedByPath.value(QStringLiteral("data_a.bin")), payloadA);
    QCOMPARE(committedByPath.value(QStringLiteral("中文报告.txt")), payloadB);
    QVERIFY(committedByPath.contains(QStringLiteral("zero.dat")));
    QCOMPARE(committedByPath.value(QStringLiteral("zero.dat")).size(), 0);

    // Verify local refresh was triggered and remote listing now displays all 3 uploaded files
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteEntries().size(), 3, 3000);
    QVERIFY(mockState->listCount.load() > listCountBefore);
}

void Rc3FileTransferTest::testRc5RecursiveFolderWithEmptyDirAndServerRename()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("项目共享"));
    mockState->addDir(QStringLiteral("m1"), QStringLiteral("bundle")); // Pre-existing directory triggers server rename!

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m1") };
    beh.maxChunkBytes = 64 * 1024;
    beh.existingPathsByMapping[QStringLiteral("m1")].insert(QStringLiteral("bundle"));
    beh.existingPathsByMapping[QStringLiteral("m1")].insert(QStringLiteral("report.txt"));
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);
    mockState->syncedCompanion = fakeCompanion;

    // Build nested folder with empty subdirectory + standalone duplicate file
    const QString bundleDir = QDir(tmpDir.path()).filePath(QStringLiteral("bundle"));
    QVERIFY(QDir().mkpath(QDir(bundleDir).filePath(QStringLiteral("empty_sub"))));
    const QByteArray nestedData("nested-child-content-bytes");
    const QByteArray dupFileData("duplicate-file-renamed-by-server");
    QVERIFY(!writeLocalFile(bundleDir, QStringLiteral("nested/deep/item.txt"), nestedData).isEmpty());
    const QString dupLocalFile = writeLocalFile(tmpDir.path(), QStringLiteral("report.txt"), dupFileData);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    ctrl.openForHost(QStringLiteral("host-rec"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);

    QVERIFY(ctrl.uploadLocalPaths({ bundleDir, dupLocalFile }));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 2, 5000);

    // Server renamed top dir "bundle" -> "bundle (1)", and child/empty dirs stayed inside "bundle (1)"
    const QStringList createdDirs = fakeCompanion->createdDirectories(QStringLiteral("m1"));
    QVERIFY(createdDirs.contains(QStringLiteral("bundle (1)")));
    QVERIFY(createdDirs.contains(QStringLiteral("bundle (1)/empty_sub")));
    QVERIFY(createdDirs.contains(QStringLiteral("bundle (1)/nested/deep")));

    const auto committed = fakeCompanion->committedFiles();
    QCOMPARE(committed.size(), 2);
    QHash<QString, QByteArray> byPath;
    for (const auto& cf : committed) {
        byPath.insert(cf.finalPath, cf.data);
    }
    QCOMPARE(byPath.value(QStringLiteral("bundle (1)/nested/deep/item.txt")), nestedData);
    QCOMPARE(byPath.value(QStringLiteral("report (1).txt")), dupFileData);

    // Transfer records expose server-assigned actual target names
    bool foundRenamedDir = false;
    bool foundRenamedFile = false;
    for (const QVariant& v : ctrl.transfers()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("name")).toString() == QStringLiteral("bundle")) {
            QCOMPARE(m.value(QStringLiteral("actualTargetName")).toString(), QStringLiteral("bundle (1)"));
            foundRenamedDir = true;
        } else if (m.value(QStringLiteral("name")).toString() == QStringLiteral("report.txt")) {
            QCOMPARE(m.value(QStringLiteral("actualTargetName")).toString(), QStringLiteral("report (1).txt"));
            foundRenamedFile = true;
        }
    }
    QVERIFY(foundRenamedDir);
    QVERIFY(foundRenamedFile);
}

void Rc3FileTransferTest::testRc5RemoteCreateFolderSuccessAndConflict()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("可写目录"));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m1") };
    beh.existingPathsByMapping[QStringLiteral("m1")].insert(QStringLiteral("已有目录"));
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);
    mockState->syncedCompanion = fakeCompanion;

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    ctrl.openForHost(QStringLiteral("host-mkdir"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);

    // Virtual root rejects mkdir
    QSignalSpy failSpy(&ctrl, &FileTransferController::remoteFolderCreateFailed);
    QCOMPARE(ctrl.createRemoteFolder(QStringLiteral("badRootDir")), false);
    QCOMPARE(failSpy.count(), 1);

    // Enter writable m1
    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);
    QVERIFY(ctrl.remoteCanCreateFolder());

    // Invalid name rejected immediately
    QCOMPARE(ctrl.createRemoteFolder(QStringLiteral("CON")), false);
    QCOMPARE(failSpy.count(), 2);

    // 1. Fresh folder created and refreshes remote entries
    QSignalSpy createdSpy(&ctrl, &FileTransferController::remoteFolderCreated);
    QVERIFY(ctrl.createRemoteFolder(QStringLiteral("新建远端目录"), QStringLiteral("rename")));
    QTRY_COMPARE_WITH_TIMEOUT(createdSpy.count(), 1, 3000);
    QCOMPARE(createdSpy.at(0).at(1).toString(), QStringLiteral("新建远端目录"));
    QTRY_VERIFY_WITH_TIMEOUT(!ctrl.remoteEntries().isEmpty(), 3000);

    // 2. Conflict with onConflict="rename" -> auto-renamed "已有目录 (1)"
    QVERIFY(ctrl.createRemoteFolder(QStringLiteral("已有目录"), QStringLiteral("rename")));
    QTRY_COMPARE_WITH_TIMEOUT(createdSpy.count(), 2, 3000);
    QCOMPARE(createdSpy.at(1).at(1).toString(), QStringLiteral("已有目录 (1)"));

    // 3. Conflict with onConflict="fail" -> rejected with conflict error
    QVERIFY(ctrl.createRemoteFolder(QStringLiteral("已有目录"), QStringLiteral("fail")));
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 3, 3000);
    QVERIFY(failSpy.at(2).at(0).toString().contains(QStringLiteral("同名")));
}

void Rc3FileTransferTest::testRc5CancelMidUploadIssuesDeleteAndPreservesCommitted()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("可写目录"));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m1") };
    beh.maxChunkBytes = 64 * 1024;
    auto innerFake = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);
    auto pausable = std::make_shared<PausableFakeCompanionClient>(innerFake);
    mockState->syncedCompanion = innerFake;

    const QByteArray firstData = makeDeterministicBytes(32 * 1024, 1);  // 1 chunk -> commits first
    const QByteArray secondData = makeDeterministicBytes(256 * 1024, 2); // 4 chunks -> cancel on chunk #3 (2nd chunk of 2nd file)
    const QString f1 = writeLocalFile(tmpDir.path(), QStringLiteral("committed_first.bin"), firstData);
    const QString f2 = writeLocalFile(tmpDir.path(), QStringLiteral("cancel_second.bin"), secondData);

    // Pause on overall chunk #3 (chunk #1 belongs to f1, chunk #2 is first chunk of f2, chunk #3 is 2nd chunk of f2)
    pausable->pauseOnChunkNumber(3);

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        [pausable](const UploadCompanion::CompanionHostTarget& target,
                   const UploadCompanion::CompanionClientIdentity& identity)
            -> UploadCompanion::UploadCompanionClientPtr {
            pausable->bindTarget(target, identity);
            return pausable;
        },
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    ctrl.openForHost(QStringLiteral("host-cancel-up"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);

    QVERIFY(ctrl.uploadLocalPaths({ f1, f2 }));

    // Wait until f2 is deterministically mid-upload on its 2nd chunk
    QVERIFY(pausable->waitUntilPausedInChunk(4000));

    // Identify f2 taskId and cancel it
    QString secondTaskId;
    for (const QVariant& v : ctrl.transfers()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("name")).toString() == QStringLiteral("cancel_second.bin")) {
            secondTaskId = m.value(QStringLiteral("id")).toString();
        }
    }
    QVERIFY(!secondTaskId.isEmpty());

    ctrl.cancelTransfer(secondTaskId);
    pausable->releaseChunkPause();

    QTRY_COMPARE_WITH_TIMEOUT(
        findTransferById(ctrl.transfers(), secondTaskId).value(QStringLiteral("status")).toString(),
        QStringLiteral("cancelled"),
        3000);

    // DELETE /uploads/{id} MUST have been issued for the cancelled upload
    QVERIFY(!innerFake->cancelledUploadIds().isEmpty());
    QVERIFY(innerFake->counters().cancelCalls >= 1);

    // Previously committed first file MUST remain completely intact
    const auto committed = innerFake->committedFiles();
    QCOMPARE(committed.size(), 1);
    QCOMPARE(committed.first().finalPath, QStringLiteral("committed_first.bin"));
    QCOMPARE(committed.first().data, firstData);
}

void Rc3FileTransferTest::testRc5GenerationSwitchDropsStaleCallbacks()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto stateA = MockHostState::createReadyDefault();
    stateA->addMapping(QStringLiteral("mA"), QStringLiteral("主机A共享"));
    auto stateB = MockHostState::createReadyDefault();
    stateB->addMapping(QStringLiteral("mB"), QStringLiteral("主机B共享"));

    UploadCompanion::FakeUploadCompanionClient::Behavior behA;
    behA.available = true;
    behA.writableMappingIds = { QStringLiteral("mA") };
    behA.maxChunkBytes = 32 * 1024;
    auto innerA = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(behA);
    auto pausableA = std::make_shared<PausableFakeCompanionClient>(innerA);

    UploadCompanion::FakeUploadCompanionClient::Behavior behB;
    behB.available = false; // Host B has NO companion! Stale Host A callbacks MUST NOT make Host B look ready
    auto fakeB = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(behB);

    QHash<QString, FileTransferController::HostSnapshot> hosts;
    hosts.insert(QStringLiteral("host-A"), makeHostSnapshot(QStringLiteral("host-A"), QStringLiteral("主机A")));
    hosts.insert(QStringLiteral("host-B"), makeHostSnapshot(QStringLiteral("host-B"), QStringLiteral("主机B")));

    FileTransferController ctrl(
        [&hosts](const QString& uuid) { return hosts.value(uuid); },
        [&stateA, &stateB](const NvComputer& c) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(
                c.uuid == QLatin1String("host-A") ? stateA : stateB);
        },
        [pausableA, fakeB](const UploadCompanion::CompanionHostTarget& target,
                           const UploadCompanion::CompanionClientIdentity& identity)
            -> UploadCompanion::UploadCompanionClientPtr {
            if (target.hostUuid == QLatin1String("host-A")) {
                pausableA->bindTarget(target, identity);
                return pausableA;
            }
            fakeB->bindTarget(target, identity);
            return fakeB;
        },
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));

    const QString bigFile = writeLocalFile(tmpDir.path(), QStringLiteral("hostA_slow.bin"),
                                           makeDeterministicBytes(128 * 1024, 4));
    pausableA->pauseOnChunkNumber(2);

    ctrl.openForHost(QStringLiteral("host-A"), QStringLiteral("主机A"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("mA"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("mA") && !ctrl.remoteBusy(), 3000);

    QVERIFY(ctrl.uploadLocalPaths({ bigFile }));
    QVERIFY(pausableA->waitUntilPausedInChunk(3000));

    // Switch to Host B while Host A upload is paused mid-flight
    ctrl.openForHost(QStringLiteral("host-B"), QStringLiteral("主机B"));
    pausableA->releaseChunkPause();

    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("not_detected"), 3000);
    QTest::qWait(120);

    // Host B MUST remain cleanly on host-B with mB and not_detected (never polluted by Host A!)
    QCOMPARE(ctrl.hostUuid(), QStringLiteral("host-B"));
    QCOMPARE(ctrl.companionStatus(), QStringLiteral("not_detected"));
    QVERIFY(!ctrl.companionReady());
    QVERIFY(!ctrl.currentRemoteWritable());
    QCOMPARE(ctrl.remoteEntries().size(), 1);
    QCOMPARE(ctrl.remoteEntries().first().toMap().value(QStringLiteral("mappingId")).toString(), QStringLiteral("mB"));
    QVERIFY(innerA->committedFiles().isEmpty());
}

void Rc3FileTransferTest::testRc5CommitLostPendingVerifyAndRefreshFailureSeparated()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("m1"), QStringLiteral("可写目录"));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("m1") };
    beh.maxChunkBytes = 64 * 1024;
    beh.dropNextCommitResponse = true;
    beh.failStatusAfterDroppedCommit = true;
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);
    mockState->syncedCompanion = fakeCompanion;

    FileTransferController ctrl(
        [](const QString& uuid) { return makeHostSnapshot(uuid, QStringLiteral("RemoteHost")); },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        QDir(tmpDir.path()).filePath(QStringLiteral("companion.ini")));
    ctrl.setUploadTaskChunkOptions(64 * 1024, 1);

    ctrl.openForHost(QStringLiteral("host-verify"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);
    ctrl.listRemote(QStringLiteral("m1"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("m1") && !ctrl.remoteBusy(), 3000);

    // Subcase A: commit response dropped + GET /uploads/{id} unreachable -> MUST report pending_verify, NEVER fake completed
    const QString fPending = writeLocalFile(tmpDir.path(), QStringLiteral("uncertain.bin"), QByteArray("commit-drop-test"));
    QVERIFY(ctrl.uploadLocalPaths({ fPending }));
    const QString pendingId = ctrl.transfers().first().toMap().value(QStringLiteral("id")).toString();

    QTRY_COMPARE_WITH_TIMEOUT(
        findTransferById(ctrl.transfers(), pendingId).value(QStringLiteral("status")).toString(),
        QStringLiteral("pending_verify"),
        3000);
    QCOMPARE(findTransferById(ctrl.transfers(), pendingId).value(QStringLiteral("statusText")).toString(),
             QStringLiteral("待核实"));
    QCOMPARE(ctrl.completedTransferCount(), 0);
    QVERIFY(fakeCompanion->counters().getStatusCalls >= 1);

    // Subcase B: commit succeeds cleanly, but subsequent 48020 list refresh fails ->
    // MUST separate "已送达 / 列表待刷新" and NEVER re-upload!
    beh.dropNextCommitResponse = false;
    beh.failStatusAfterDroppedCommit = false;
    fakeCompanion->setBehavior(beh);
    {
        QMutexLocker l(&mockState->mutex);
        mockState->failNextList = true;
    }

    const int createCallsBefore = fakeCompanion->counters().createUploadCalls;
    const int commitCallsBefore = fakeCompanion->counters().commitCalls;

    const QString fRefreshFail = writeLocalFile(tmpDir.path(), QStringLiteral("delivered.txt"), QByteArray("delivered-ok"));
    QVERIFY(ctrl.uploadLocalPaths({ fRefreshFail }));
    const QString deliveredId = ctrl.transfers().first().toMap().value(QStringLiteral("id")).toString();

    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteListRefreshPending(), 3000);

    const QVariantMap deliveredRow = findTransferById(ctrl.transfers(), deliveredId);
    QCOMPARE(deliveredRow.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    QCOMPARE(deliveredRow.value(QStringLiteral("refreshPending")).toBool(), true);
    QVERIFY(deliveredRow.value(QStringLiteral("statusText")).toString().contains(QStringLiteral("已送达")));
    QVERIFY(deliveredRow.value(QStringLiteral("statusText")).toString().contains(QStringLiteral("列表待刷新")));

    // Exactly 1 createUpload + 1 commitUpload for delivered.txt (zero duplicate re-uploads!)
    QCOMPARE(fakeCompanion->counters().createUploadCalls, createCallsBefore + 1);
    QCOMPARE(fakeCompanion->counters().commitCalls, commitCallsBefore + 1);

    // Manual refresh later succeeds and clears pending flag
    ctrl.refreshRemote();
    QTRY_VERIFY_WITH_TIMEOUT(!ctrl.remoteListRefreshPending() && !ctrl.remoteBusy(), 3000);
    QCOMPARE(findTransferById(ctrl.transfers(), deliveredId).value(QStringLiteral("refreshPending")).toBool(), false);
}

void Rc3FileTransferTest::testRc5CompanionHostSettingsAndOffscreenBidirectionalUi()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString iniPath = QDir(tmpDir.path()).filePath(QStringLiteral("companion_host_settings.ini"));

    auto mockState = MockHostState::createReadyDefault();
    mockState->addMapping(QStringLiteral("share"), QStringLiteral("共享文档"));
    mockState->addFile(QStringLiteral("share"), QStringLiteral("远端说明.pdf"), makeDeterministicBytes(16 * 1024, 2));

    UploadCompanion::FakeUploadCompanionClient::Behavior beh;
    beh.available = true;
    beh.writableMappingIds = { QStringLiteral("share") };
    auto fakeCompanion = std::make_shared<UploadCompanion::FakeUploadCompanionClient>(beh);
    mockState->syncedCompanion = fakeCompanion;

    const QString localSendFile = writeLocalFile(tmpDir.path(), QStringLiteral("本地素材.zip"), makeDeterministicBytes(40 * 1024, 8));
    const QString localExtraFile = writeLocalFile(tmpDir.path(), QStringLiteral("设计稿.png"), makeDeterministicBytes(12 * 1024, 9));

    FileTransferController ctrl(
        [](const QString& uuid) {
            auto snap = makeHostSnapshot(uuid, QStringLiteral("RemoteHost"));
            snap.computer.activeAddress = NvAddress(QStringLiteral("127.0.0.1"), 47989);
            return snap;
        },
        [&mockState](const NvComputer&) -> FileMapping::ProtocolClientPtr {
            return std::make_shared<MockProtocolClient>(mockState);
        },
        UploadCompanion::FakeUploadCompanionClient::factoryForSharedInstance(fakeCompanion),
        iniPath);

    ctrl.openForHost(QStringLiteral("host-ui-rc5"), QStringLiteral("RemoteHost"));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.remoteStatus(), QStringLiteral("ready"), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);
    QCOMPARE(ctrl.companionPort(), 48021);

    // Verify independent CompanionHostSettings save + auto re-probe + persistence
    const int probesBefore = fakeCompanion->counters().probeCalls;
    QCOMPARE(ctrl.saveCompanionHostConfig(0, 0, true), false); // Invalid port rejected
    QVERIFY(ctrl.saveCompanionHostConfig(49123, 50123, true));
    QCOMPARE(ctrl.companionPort(), 49123);
    QCOMPARE(ctrl.companionWanPort(), 50123);
    QTRY_VERIFY_WITH_TIMEOUT(fakeCompanion->counters().probeCalls > probesBefore, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.companionStatus(), QStringLiteral("ready"), 3000);

    UploadCompanion::CompanionHostSettings verifyStore(iniPath);
    const auto reloadedCfg = verifyStore.load(QStringLiteral("host-ui-rc5"));
    QCOMPARE(reloadedCfg.port, static_cast<quint16>(49123));
    QCOMPARE(reloadedCfg.wanPort, static_cast<quint16>(50123));

    // Enter writable remote directory, execute 1 real upload + 1 real download so transfer list shows both directions
    ctrl.listRemote(QStringLiteral("share"), QString());
    QTRY_VERIFY_WITH_TIMEOUT(ctrl.remoteCurrentMappingId() == QStringLiteral("share") && !ctrl.remoteBusy(), 3000);
    QVERIFY(ctrl.currentRemoteWritable());
    QVERIFY(ctrl.remoteCanCreateFolder());

    ctrl.navigateLocal(tmpDir.path());
    ctrl.toggleLocalSelection(localSendFile);
    QVERIFY(ctrl.canUpload());
    QVERIFY(ctrl.requestUploadSelected());
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 1, 3000);

    const QString dlDir = QDir(tmpDir.path()).filePath(QStringLiteral("dl"));
    QVERIFY(ctrl.downloadEntriesTo({ QStringLiteral("share:远端说明.pdf") }, dlDir));
    QTRY_COMPARE_WITH_TIMEOUT(ctrl.completedTransferCount(), 2, 3000);

    // Select another local item so "发送 (1) →" lights up in primary blue #3A7BFB
    ctrl.toggleLocalSelection(localExtraFile);
    QVERIFY(ctrl.canUpload());

    // Offscreen D3D11 RHI render of UuFileTransferWindow.qml verifying bidirectional UI + companion dialog
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    const int logicalW = 960;
    const int logicalH = 620;
    const qreal dpr = 2.0;

    auto renderControl = std::make_unique<QQuickRenderControl>();
    auto offscreenWindow = std::make_unique<QQuickWindow>(renderControl.get());
    offscreenWindow->setGeometry(0, 0, logicalW, logicalH);
    offscreenWindow->resize(logicalW, logicalH);
    offscreenWindow->contentItem()->setSize(QSizeF(logicalW, logicalH));

    auto engine = std::make_unique<QQmlEngine>();
    engine->addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));

    const QUrl qmlUrl = QUrl::fromLocalFile(
        QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuFileTransferWindow.qml"));
    QQmlComponent component(engine.get(), qmlUrl);
    if (component.isError()) {
        qWarning() << "QML errors:" << component.errors();
    }
    QVERIFY2(!component.isError(), "UuFileTransferWindow.qml failed to load");

    std::unique_ptr<QObject> winObj(component.create());
    QVERIFY(winObj != nullptr);
    QVERIFY(winObj->setProperty("controller", QVariant::fromValue(static_cast<QObject*>(&ctrl))));

    QQuickItem* rootPane = winObj->findChild<QQuickItem*>(QStringLiteral("fileTransferRootPane"));
    QVERIFY(rootPane != nullptr);
    rootPane->setParentItem(offscreenWindow->contentItem());
    rootPane->setSize(QSizeF(logicalW, logicalH));

    QVERIFY(renderControl->initialize());
    QRhi* rhi = renderControl->rhi();
    QVERIFY(rhi != nullptr);

    const QSize pixelSize(qRound(logicalW * dpr), qRound(logicalH * dpr));
    std::unique_ptr<QRhiTexture> tex(rhi->newTexture(
        QRhiTexture::RGBA8, pixelSize, 1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    QVERIFY(tex->create());
    std::unique_ptr<QRhiRenderBuffer> ds(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixelSize, 1));
    QVERIFY(ds->create());
    std::unique_ptr<QRhiTextureRenderTarget> rt(rhi->newTextureRenderTarget({ tex.get(), ds.get() }));
    std::unique_ptr<QRhiRenderPassDescriptor> rp(rt->newCompatibleRenderPassDescriptor());
    rt->setRenderPassDescriptor(rp.get());
    QVERIFY(rt->create());

    QQuickRenderTarget qrt = QQuickRenderTarget::fromRhiRenderTarget(rt.get());
    qrt.setDevicePixelRatio(dpr);
    offscreenWindow->setRenderTarget(qrt);

    auto renderOnce = [&]() -> QImage {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        renderControl->polishItems();
        renderControl->beginFrame();
        renderControl->sync();
        renderControl->render();

        QRhiReadbackResult rb;
        bool rbDone = false;
        rb.completed = [&rbDone]() { rbDone = true; };
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(tex.get()), &rb);
        renderControl->commandBuffer()->resourceUpdate(batch);
        renderControl->endFrame();
        if (!rbDone) {
            rhi->finish();
        }
        if (rb.data.isEmpty() || !rb.pixelSize.isValid()) {
            return {};
        }
        QImage img(reinterpret_cast<const uchar*>(rb.data.constData()),
                   rb.pixelSize.width(), rb.pixelSize.height(),
                   QImage::Format_RGBA8888_Premultiplied);
        QImage frame = img.copy();
        if (rhi->isYUpInFramebuffer()) {
            frame = frame.flipped(Qt::Vertical);
        }
        frame.setDevicePixelRatio(dpr);
        return frame;
    };

    renderOnce();
    const QImage mainOut = renderOnce();
    QVERIFY(!mainOut.isNull());

    // Assert key RC5 bidirectional UI elements exist, are visible, and "发送 →" lit up in accent blue #3A7BFB
    QQuickItem* sendBtn = rootPane->findChild<QQuickItem*>(QStringLiteral("sendUploadButton"));
    QQuickItem* mkdirBtn = rootPane->findChild<QQuickItem*>(QStringLiteral("createRemoteFolderButton"));
    QQuickItem* compBar = rootPane->findChild<QQuickItem*>(QStringLiteral("companionStatusBar"));
    QQuickItem* compSettingsBtn = rootPane->findChild<QQuickItem*>(QStringLiteral("companionSettingsButton"));
    QObject* compDialog = winObj->findChild<QObject*>(QStringLiteral("companionSettingsDialog"));
    QVERIFY(sendBtn != nullptr);
    QVERIFY(mkdirBtn != nullptr && mkdirBtn->isVisible());
    QVERIFY(compBar != nullptr && compBar->isVisible());
    QVERIFY(compSettingsBtn != nullptr && compSettingsBtn->isVisible());
    QVERIFY(compDialog != nullptr);
    QCOMPARE(sendBtn->property("color").value<QColor>(), QColor(QStringLiteral("#3A7BFB")));

    // Open companion settings dialog and render a second frame to verify dialog layout cleanly
    QVERIFY(QMetaObject::invokeMethod(winObj.get(), "openCompanionSettingsDialog"));
    renderOnce();
    const QImage dialogOut = renderOnce();
    QVERIFY(!dialogOut.isNull());
    QCOMPARE(compDialog->property("opened").toBool(), true);

    // Save screenshots strictly under resolved output directory (<work>/screenshots under verify-rc5.ps1)
    const QString outDir = resolveScreenshotDir();
    QDir().mkpath(outDir);
    QVERIFY(mainOut.save(QDir(outDir).filePath(QStringLiteral("rc5_01_bidirectional_window.png"))));
    QVERIFY(dialogOut.save(QDir(outDir).filePath(QStringLiteral("rc5_02_companion_settings_dialog.png"))));

    // Clean teardown in strict order
    QVERIFY(QMetaObject::invokeMethod(compDialog, "close"));
    rootPane->setParentItem(nullptr);
    renderControl->invalidate();
    rt.reset();
    rp.reset();
    ds.reset();
    tex.reset();
    winObj.reset();
    offscreenWindow.reset();
    engine.reset();
    renderControl.reset();
}

int main(int argc, char** argv)
{
    // Strictly enforce offscreen RHI rendering: never pop any foreground window
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "rhi");
    qputenv("QSG_RHI_BACKEND", "d3d11");

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication app(argc, argv);

    // Load Windows Chinese UI fonts explicitly for the offscreen platform plugin
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyhbd.ttc"));
    QFontDatabase::setApplicationFallbackFontFamilies(
        QChar::Script_Han,
        { QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei") });
    QFont uiFont(QStringLiteral("Microsoft YaHei UI"));
    app.setFont(uiFont);

    Rc3FileTransferTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "main.moc"
