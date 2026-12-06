#include "filetransfercontroller.h"

#include "mount/filenameutils.h"

#ifndef MOONLIGHT_FILE_TRANSFER_NO_PRODUCTION_DEFAULTS
#include "backend/computermanager.h"
#include "backend/identitymanager.h"
#include "streaming/filemappingprotocoladapter.h"
#endif

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>
#include <QUrl>
#include <QUuid>
#include <QWaitCondition>

#include <algorithm>
#include <deque>
#include <utility>

namespace {

constexpr int kMaxRecursionDepth = 64;
constexpr qint64 kProgressEmitIntervalMs = 50;

QString formatDateTime(const QDateTime& dt)
{
    if (!dt.isValid()) {
        return QStringLiteral("--");
    }
    return dt.toLocalTime().toString(QStringLiteral("yyyy/MM/dd HH:mm"));
}

QString entryKeyFor(const QString& mappingId, const QString& path)
{
    return mappingId + QLatin1Char(':') + path;
}

QString joinRemotePath(const QString& parent, const QString& child)
{
    const QString normParent = FileTransferController::normalizeRemotePath(parent);
    const QString normChild = FileTransferController::normalizeRemotePath(child);
    if (normParent.isEmpty()) {
        return normChild;
    }
    if (normChild.isEmpty()) {
        return normParent;
    }
    return normParent + QLatin1Char('/') + normChild;
}

QString parentRemotePath(const QString& path)
{
    const QString norm = FileTransferController::normalizeRemotePath(path);
    const int slash = norm.lastIndexOf(QLatin1Char('/'));
    if (slash < 0) {
        return {};
    }
    return norm.left(slash);
}

QString fileTypeLabel(const QString& fileName, bool isDirectory, bool isMappingRoot = false)
{
    if (isMappingRoot) {
        return QStringLiteral("共享目录");
    }
    if (isDirectory) {
        return QStringLiteral("文件夹");
    }
    const QString suffix = QFileInfo(fileName).suffix().toUpper();
    if (suffix.isEmpty()) {
        return QStringLiteral("文件");
    }
    return suffix + QStringLiteral(" 文件");
}

QString classifyCapabilityError(const FileMapping::Capability& cap,
                                QString& outStatus,
                                QString& outTitle,
                                QString& outGuide)
{
    const QString rawMsg = cap.error.message.trimmed();
    const bool isHttp404 = cap.error.kind == FileMapping::ErrorKind::NotFound ||
                           rawMsg.contains(QStringLiteral("HTTP 404"), Qt::CaseInsensitive) ||
                           rawMsg.contains(QStringLiteral("404 Not Found"), Qt::CaseInsensitive);

    if (!cap.error.ok()) {
        if (isHttp404) {
            outStatus = QStringLiteral("not_shared");
            outTitle = QStringLiteral("远端主机暂未开启文件映射");
            outGuide = QStringLiteral("目标主机未提供文件映射服务（HTTP 404）。请确认远端已安装支持文件映射的 Sunshine 版本，并在远端右键文件夹选择共享给 Moonlight 后点击「重新检测」。");
            return outStatus;
        }
        if (cap.error.kind == FileMapping::ErrorKind::Timeout) {
            outStatus = QStringLiteral("error");
            outTitle = QStringLiteral("探测远端文件共享超时");
            outGuide = QStringLiteral("连接远端主机超时，请检查局域网/VPN 连通性与防火墙设置后点击「重新检测」。");
            return outStatus;
        }
        if (cap.error.kind == FileMapping::ErrorKind::Unauthorized ||
            rawMsg.contains(QStringLiteral("certificate"), Qt::CaseInsensitive)) {
            outStatus = QStringLiteral("error");
            outTitle = QStringLiteral("远端主机身份校验未通过");
            outGuide = QStringLiteral("主机配对证书校验失败或无访问权限，请尝试重新配对后再点击「重新检测」。");
            return outStatus;
        }
        outStatus = QStringLiteral("error");
        outTitle = QStringLiteral("无法连接到远端文件共享");
        outGuide = rawMsg.isEmpty()
            ? QStringLiteral("探测远端文件映射能力失败，请检查远端 Sunshine 状态后点击「重新检测」。")
            : QStringLiteral("探测远端文件映射能力失败：%1。请检查远端 Sunshine 状态后点击「重新检测」。").arg(rawMsg);
        return outStatus;
    }

    if (!cap.enabled) {
        outStatus = QStringLiteral("not_shared");
        outTitle = QStringLiteral("远端主机未共享文件夹");
        outGuide = QStringLiteral("远端主机尚未开启文件共享。请在远端电脑上右键要共享的文件夹并选择共享给 Moonlight，或在 Sunshine 设置中启用文件映射后点击「重新检测」。");
        return outStatus;
    }

    if (!cap.listening || cap.port == 0) {
        outStatus = QStringLiteral("starting");
        outTitle = QStringLiteral("远端文件映射服务正在启动");
        outGuide = QStringLiteral("远端主机已启用文件映射，但监听端口尚未就绪，请稍候片刻后点击「重新检测」。");
        return outStatus;
    }

    if (cap.sessionToken.isEmpty()) {
        outStatus = QStringLiteral("starting");
        outTitle = QStringLiteral("等待远端会话令牌");
        outGuide = QStringLiteral("远端文件共享正在准备会话凭证，请稍后点击「重新检测」。");
        return outStatus;
    }

    outStatus = QStringLiteral("ready");
    return outStatus;
}

QString localizeProtocolError(const FileMapping::Error& err, const QString& fallbackAction)
{
    if (err.ok()) {
        return {};
    }
    switch (err.kind) {
    case FileMapping::ErrorKind::Timeout:
        return QStringLiteral("%1超时，请检查网络连接后重试").arg(fallbackAction);
    case FileMapping::ErrorKind::Unauthorized:
        return QStringLiteral("%1被拒绝，请检查主机配对状态").arg(fallbackAction);
    case FileMapping::ErrorKind::NotFound:
        return QStringLiteral("远端路径不存在或已被取消共享");
    case FileMapping::ErrorKind::Network:
        return QStringLiteral("与远端主机连接中断：%1").arg(err.message.isEmpty() ? QStringLiteral("网络异常") : err.message);
    case FileMapping::ErrorKind::ReadOnly:
        return QStringLiteral("远端共享目录仅支持只读访问");
    case FileMapping::ErrorKind::Cancelled:
        return QStringLiteral("任务已取消");
    default:
        return err.message.isEmpty()
            ? QStringLiteral("%1失败").arg(fallbackAction)
            : QStringLiteral("%1失败：%2").arg(fallbackAction, err.message);
    }
}

QString localizeCompanionError(const UploadCompanion::CompanionError& err, const QString& fallbackAction)
{
    using Kind = UploadCompanion::CompanionErrorKind;
    switch (err.kind) {
    case Kind::None:
        return {};
    case Kind::Cancelled:
        return QStringLiteral("任务已取消");
    case Kind::Timeout:
        return QStringLiteral("%1超时，请检查网络连接或伴侣端口设置").arg(fallbackAction);
    case Kind::TlsPinMismatch:
        return QStringLiteral("上传伴侣服务端证书与已配对主机指纹不匹配，已拒绝写入（请重新配对主机，切勿关闭证书校验）");
    case Kind::TlsHandshakeFailed:
        return QStringLiteral("上传伴侣 mTLS 双向认证握手失败，客户端证书未获授权或不可信（请核对配对状态，切勿关闭校验）");
    case Kind::Forbidden:
        return QStringLiteral("被控端上传伴侣拒绝该操作（当前目录未开放写入或客户端未获授权）");
    case Kind::Conflict:
        if (err.code == QLatin1String("name_conflict")) {
            return QStringLiteral("远端已存在同名文件或文件夹");
        }
        if (err.code == QLatin1String("mapping_revision_mismatch")) {
            return QStringLiteral("被控端共享目录策略已变更，请重新检测后再上传");
        }
        return err.message.isEmpty()
            ? QStringLiteral("%1发生冲突").arg(fallbackAction)
            : QStringLiteral("%1发生冲突：%2").arg(fallbackAction, err.message);
    case Kind::BadRequest:
        return err.message.isEmpty()
            ? QStringLiteral("请求参数或文件名不合法")
            : QStringLiteral("请求被拒绝：%1").arg(err.message);
    case Kind::NotFound:
        return QStringLiteral("远端上传会话或目标目录不存在");
    case Kind::Expired:
        return QStringLiteral("上传会话已过期，请重新发起上传");
    case Kind::PayloadTooLarge:
        return QStringLiteral("文件体积超出上传伴侣单文件大小上限");
    case Kind::IntegrityMismatch:
        return QStringLiteral("服务端校验文件长度或 SHA-256 摘要不一致，已中止提交");
    case Kind::RateLimited:
        return QStringLiteral("超出上传伴侣并发或速率限制，请稍后重试");
    case Kind::InsufficientStorage:
        return QStringLiteral("被控端目标磁盘剩余空间或配额不足");
    case Kind::ServiceUnavailable:
        return QStringLiteral("被控端上传伴侣策略或身份源暂不可用，写入已关闭");
    case Kind::PendingVerify:
        return QStringLiteral("提交回执未确认，请刷新远端列表核实文件是否已送达");
    case Kind::LocalFileError:
        return err.message.isEmpty()
            ? QStringLiteral("读取本机源文件失败或源文件在传输中发生变化")
            : QStringLiteral("本机文件异常：%1").arg(err.message);
    case Kind::ProtocolError:
        return err.message.isEmpty()
            ? QStringLiteral("上传伴侣协议版本不兼容或返回异常")
            : QStringLiteral("上传伴侣协议异常：%1").arg(err.message);
    case Kind::NetworkError:
    default:
        return err.message.isEmpty()
            ? QStringLiteral("%1失败：网络不可达或连接中断").arg(fallbackAction)
            : QStringLiteral("%1失败：%2").arg(fallbackAction, err.message);
    }
}

QString statusTextForTransfer(const QString& direction,
                              const QString& status,
                              double progress,
                              const QString& errorMessage,
                              bool refreshPending,
                              int skippedCount)
{
    const bool isUpload = (direction == QLatin1String("upload"));
    if (status == QStringLiteral("queued")) {
        return isUpload ? QStringLiteral("排队中") : QStringLiteral("等待中");
    }
    if (status == QStringLiteral("downloading")) {
        const int pct = qBound(0, qRound(progress * 100.0), 100);
        return QStringLiteral("下载中 %1%").arg(pct);
    }
    if (status == QStringLiteral("uploading")) {
        const int pct = qBound(0, qRound(progress * 100.0), 100);
        return QStringLiteral("上传中 %1%").arg(pct);
    }
    if (status == QStringLiteral("completed")) {
        if (isUpload) {
            if (refreshPending) {
                return QStringLiteral("已送达 / 列表待刷新");
            }
            if (skippedCount > 0) {
                return QStringLiteral("已上传（跳过 %1 项）").arg(skippedCount);
            }
            return QStringLiteral("已上传");
        }
        return QStringLiteral("已下载");
    }
    if (status == QStringLiteral("pending_verify")) {
        return QStringLiteral("待核实");
    }
    if (status == QStringLiteral("cancelling")) {
        return QStringLiteral("正在取消…");
    }
    if (status == QStringLiteral("cancelled")) {
        return QStringLiteral("已取消");
    }
    if (status == QStringLiteral("skipped")) {
        return errorMessage.isEmpty()
            ? QStringLiteral("已跳过")
            : QStringLiteral("已跳过：%1").arg(errorMessage);
    }
    if (status == QStringLiteral("failed")) {
        return errorMessage.isEmpty()
            ? (isUpload ? QStringLiteral("上传失败") : QStringLiteral("下载失败"))
            : QStringLiteral("失败：%1").arg(errorMessage);
    }
    return status;
}

QString mapUploadItemStateToTransferStatus(UploadCompanion::UploadItemState state)
{
    using State = UploadCompanion::UploadItemState;
    switch (state) {
    case State::Queued:        return QStringLiteral("queued");
    case State::Scanning:
    case State::Uploading:     return QStringLiteral("uploading");
    case State::Committed:     return QStringLiteral("completed");
    case State::PendingVerify: return QStringLiteral("pending_verify");
    case State::Cancelled:     return QStringLiteral("cancelled");
    case State::Skipped:       return QStringLiteral("skipped");
    case State::Failed:
    default:                   return QStringLiteral("failed");
    }
}

QString formatRemoteTargetDisplay(const QString& mappingName, const QString& remoteRelPath)
{
    const QString norm = FileTransferController::normalizeRemotePath(remoteRelPath);
    if (norm.isEmpty()) {
        return mappingName;
    }
    return mappingName + QLatin1Char('/') + norm;
}

QString extractLeafName(const QString& relPath)
{
    const QString norm = FileTransferController::normalizeRemotePath(relPath);
    const int slash = norm.lastIndexOf(QLatin1Char('/'));
    return slash >= 0 ? norm.mid(slash + 1) : norm;
}

QMutex& renameMutex()
{
    static QMutex mutex;
    return mutex;
}

bool commitPartFileUniquely(const QString& partPath,
                            const QString& destDir,
                            const QString& safeFileName,
                            QString& outFinalPath,
                            QString& outError)
{
    QMutexLocker locker(&renameMutex());
    const QDir dir(destDir);
    if (!dir.exists() && !QDir().mkpath(destDir)) {
        outError = QStringLiteral("无法创建本地目标目录");
        return false;
    }

    for (int attempt = 0; attempt < 1000; ++attempt) {
        const QString candidate = FileTransferController::resolveUniqueDestinationPath(
            destDir, safeFileName, false);
        if (QFile::rename(partPath, candidate)) {
            outFinalPath = QDir::toNativeSeparators(candidate);
            return true;
        }
        if (!QFileInfo::exists(candidate)) {
            outError = QStringLiteral("保存本地文件失败，请检查目标目录写入权限");
            return false;
        }
    }
    outError = QStringLiteral("目标目录存在过多同名文件，无法保存");
    return false;
}

bool createUniqueDirectory(const QString& parentDir,
                           const QString& rawName,
                           QString& outDirPath,
                           QString& outError)
{
    QMutexLocker locker(&renameMutex());
    if (!QDir(parentDir).exists() && !QDir().mkpath(parentDir)) {
        outError = QStringLiteral("无法创建目标父目录");
        return false;
    }

    for (int attempt = 0; attempt < 1000; ++attempt) {
        const QString candidate = FileTransferController::resolveUniqueDestinationPath(
            parentDir, rawName, true);
        if (QDir().mkpath(candidate)) {
            outDirPath = QDir::toNativeSeparators(candidate);
            return true;
        }
    }
    outError = QStringLiteral("无法创建目标文件夹");
    return false;
}

} // namespace

// ============================================================================
// BrowseWorker: dedicated background thread owning its ProtocolClient instance
// ============================================================================
class FileTransferController::BrowseWorker : public QThread
{
public:
    enum class JobKind {
        Connect,
        List
    };

    struct Job {
        JobKind kind = JobKind::Connect;
        quint64 generation = 0;
        NvComputer computer;
        QString mappingId;
        QString path;
        bool pushHistory = false;
        int timeoutMs = 8000;
        bool postUploadRefresh = false;
        QStringList associatedTransferIds;
        bool postMkdirRefresh = false;
        QString createdRemotePath;
    };

    BrowseWorker(FileTransferController* owner, ClientFactoryFn factory)
        : m_Owner(owner),
          m_Factory(std::move(factory))
    {
        setObjectName(QStringLiteral("FileTransferBrowseWorker"));
    }

    ~BrowseWorker() override
    {
        stopAndWait();
    }

    void enqueue(Job job)
    {
        QMutexLocker locker(&m_Mutex);
        if (m_Stop) {
            return;
        }
        // Latest connect/list request supersedes stale pending ones
        if (job.kind == JobKind::Connect) {
            m_Queue.clear();
        }
        m_Queue.push_back(std::move(job));
        m_Cond.wakeOne();
    }

    void stopAndWait()
    {
        {
            QMutexLocker locker(&m_Mutex);
            m_Stop = true;
            m_Queue.clear();
            m_Cond.wakeAll();
        }
        if (isRunning()) {
            wait();
        }
    }

protected:
    void run() override
    {
        FileMapping::ProtocolClientPtr client;
        quint64 clientGeneration = 0;

        for (;;) {
            Job job;
            {
                QMutexLocker locker(&m_Mutex);
                while (!m_Stop && m_Queue.empty()) {
                    m_Cond.wait(&m_Mutex);
                }
                if (m_Stop) {
                    break;
                }
                job = std::move(m_Queue.front());
                m_Queue.pop_front();
            }

            if (job.generation != m_Owner->m_Generation.load()) {
                continue;
            }

            if (job.kind == JobKind::Connect) {
                client.reset();
                clientGeneration = 0;

                if (!m_Factory) {
                    const quint64 gen = job.generation;
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        owner->setRemoteState(
                            QStringLiteral("error"),
                            false,
                            QStringLiteral("文件映射客户端未初始化"),
                            QStringLiteral("内部协议客户端工厂为空，无法连接远端主机。"));
                    }, Qt::QueuedConnection);
                    continue;
                }

                client = m_Factory(job.computer);
                if (!client) {
                    const quint64 gen = job.generation;
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        owner->setRemoteState(
                            QStringLiteral("error"),
                            false,
                            QStringLiteral("无法创建远端协议会话"),
                            QStringLiteral("未能初始化文件映射连接，请点击「重新检测」重试。"));
                    }, Qt::QueuedConnection);
                    continue;
                }

                const FileMapping::Capability cap = client->fetchCapability(job.timeoutMs);
                if (job.generation != m_Owner->m_Generation.load()) {
                    client.reset();
                    continue;
                }

                QString status;
                QString title;
                QString guide;
                classifyCapabilityError(cap, status, title, guide);
                if (status != QStringLiteral("ready")) {
                    client.reset();
                    const quint64 gen = job.generation;
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, status, title, guide]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        owner->m_RemoteMappings.clear();
                        owner->m_RemoteEntries.clear();
                        owner->m_RemoteEntryRecords.clear();
                        owner->m_SelectedRemoteKeys.clear();
                        owner->setRemoteState(status, false, title, guide);
                        emit owner->remoteListingChanged();
                        emit owner->remoteSelectionChanged();
                    }, Qt::QueuedConnection);
                    continue;
                }

                const FileMapping::Error connectErr = client->connectSession(cap, job.timeoutMs);
                if (job.generation != m_Owner->m_Generation.load()) {
                    client.reset();
                    continue;
                }

                if (!connectErr.ok()) {
                    client.reset();
                    const quint64 gen = job.generation;
                    const QString localized = localizeProtocolError(connectErr, QStringLiteral("建立远端文件传输会话"));
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, localized]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        owner->m_RemoteMappings.clear();
                        owner->m_RemoteEntries.clear();
                        owner->m_RemoteEntryRecords.clear();
                        owner->setRemoteState(
                            QStringLiteral("error"),
                            false,
                            QStringLiteral("连接远端文件共享失败"),
                            localized + QStringLiteral("。请确认远端 Sunshine 正在运行后点击「重新检测」。"));
                        emit owner->remoteListingChanged();
                    }, Qt::QueuedConnection);
                    continue;
                }

                const QList<FileMapping::RemoteMapping> mappings = client->mappings();
                if (mappings.isEmpty()) {
                    client.reset();
                    const quint64 gen = job.generation;
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        owner->m_RemoteMappings.clear();
                        owner->m_RemoteEntries.clear();
                        owner->m_RemoteEntryRecords.clear();
                        owner->setRemoteState(
                            QStringLiteral("not_shared"),
                            false,
                            QStringLiteral("远端暂无共享文件夹"),
                            QStringLiteral("已连接到远端主机，但主机尚未共享任何文件夹。请在远端电脑右键文件夹选择共享给 Moonlight，然后点击「重新检测」。"));
                        emit owner->remoteListingChanged();
                    }, Qt::QueuedConnection);
                    continue;
                }

                clientGeneration = job.generation;
                const quint64 gen = job.generation;
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, mappings]() {
                    if (gen != owner->m_Generation.load()) {
                        return;
                    }
                    owner->m_RemoteMappings = mappings;
                    owner->m_RemoteHistory.clear();
                    owner->setRemoteState(
                        QStringLiteral("ready"),
                        false,
                        QStringLiteral("已连接远端共享目录"),
                        QString());
                    owner->applyRemoteMappingRoots();
                }, Qt::QueuedConnection);
            } else if (job.kind == JobKind::List) {
                if (!client || clientGeneration != job.generation) {
                    const quint64 gen = job.generation;
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        owner->setRemoteState(
                            QStringLiteral("error"),
                            false,
                            QStringLiteral("远端会话已断开"),
                            QStringLiteral("文件映射会话已断开，请点击「重新检测」重新建立连接。"));
                    }, Qt::QueuedConnection);
                    continue;
                }

                const FileMapping::ListResult listRes = client->list(job.mappingId, job.path, job.timeoutMs);
                if (job.generation != m_Owner->m_Generation.load()) {
                    continue;
                }

                const quint64 gen = job.generation;
                if (!listRes.ok()) {
                    const QString errMsg = localizeProtocolError(listRes.error, QStringLiteral("读取远端目录"));
                    const bool sessionBroken = listRes.error.kind == FileMapping::ErrorKind::Network ||
                                               listRes.error.kind == FileMapping::ErrorKind::Unauthorized;
                    if (sessionBroken) {
                        client.reset();
                        clientGeneration = 0;
                    }
                    const QString mappingId = job.mappingId;
                    const QString path = job.path;
                    const bool postUploadRefresh = job.postUploadRefresh;
                    const QStringList associatedTransferIds = job.associatedTransferIds;
                    const bool postMkdirRefresh = job.postMkdirRefresh;
                    QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, errMsg, sessionBroken,
                                                        mappingId, path, postUploadRefresh,
                                                        associatedTransferIds, postMkdirRefresh]() {
                        if (gen != owner->m_Generation.load()) {
                            return;
                        }
                        if (postUploadRefresh || postMkdirRefresh) {
                            owner->m_RemoteBusy = false;
                            owner->m_RemoteListRefreshPending = true;
                            if (postUploadRefresh) {
                                owner->markTransfersRefreshPending(mappingId, path, associatedTransferIds, true);
                                owner->setNotice(
                                    QStringLiteral("warning"),
                                    QStringLiteral("文件已送达远端（已送达 / 列表待刷新）：刷新只读文件列表失败（%1），请稍后点击刷新，无需重复上传。").arg(errMsg));
                            } else {
                                owner->setNotice(
                                    QStringLiteral("warning"),
                                    QStringLiteral("远端文件夹已创建（列表待刷新）：刷新只读文件列表失败（%1），请稍后点击刷新。").arg(errMsg));
                            }
                            emit owner->remoteStateChanged();
                            emit owner->companionStateChanged();
                            return;
                        }
                        if (sessionBroken) {
                            owner->setRemoteState(
                                QStringLiteral("error"),
                                false,
                                QStringLiteral("远端连接已中断"),
                                errMsg + QStringLiteral("。请点击「重新检测」恢复连接。"));
                        } else {
                            owner->m_RemoteBusy = false;
                            emit owner->remoteStateChanged();
                            owner->setNotice(QStringLiteral("error"), errMsg);
                        }
                    }, Qt::QueuedConnection);
                    continue;
                }

                const QString mappingId = job.mappingId;
                const QString path = job.path;
                const bool pushHistory = job.pushHistory;
                const bool postUploadRefresh = job.postUploadRefresh;
                const QStringList associatedTransferIds = job.associatedTransferIds;
                const QList<FileMapping::RemoteEntry> entries = listRes.entries;
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, mappingId, path, pushHistory,
                                                    postUploadRefresh, associatedTransferIds, entries]() {
                    if (gen != owner->m_Generation.load()) {
                        return;
                    }
                    if (pushHistory &&
                        (owner->m_RemoteCurrentMappingId != mappingId || owner->m_RemoteCurrentPath != path)) {
                        owner->m_RemoteHistory.append({ owner->m_RemoteCurrentMappingId, owner->m_RemoteCurrentPath });
                    }
                    owner->m_RemoteBusy = false;
                    owner->m_RemoteListRefreshPending = false;
                    owner->m_InvalidatedRemoteDirs.remove(entryKeyFor(mappingId, path));
                    owner->markTransfersRefreshPending(mappingId, path, associatedTransferIds, false);
                    Q_UNUSED(postUploadRefresh);
                    emit owner->remoteStateChanged();
                    owner->applyRemoteDirectoryEntries(mappingId, path, entries);
                    emit owner->companionStateChanged();
                }, Qt::QueuedConnection);
            }
        }

        client.reset();
    }

private:
    FileTransferController* m_Owner;
    ClientFactoryFn m_Factory;
    QMutex m_Mutex;
    QWaitCondition m_Cond;
    std::deque<Job> m_Queue;
    bool m_Stop = false;
};

// ============================================================================
// DownloadWorker: dedicated background thread executing 256 KiB chunked pulls
// ============================================================================
class FileTransferController::DownloadWorker : public QThread
{
public:
    struct Job {
        QString id;
        quint64 generation = 0;
        NvComputer computer;
        QString mappingId;
        QString remotePath;
        QString name;
        bool isDirectory = false;
        quint64 knownSize = 0;
        QString targetDir;
        int timeoutMs = 8000;
        std::shared_ptr<std::atomic_bool> cancelFlag;
    };

    DownloadWorker(FileTransferController* owner, ClientFactoryFn factory)
        : m_Owner(owner),
          m_Factory(std::move(factory))
    {
        setObjectName(QStringLiteral("FileTransferDownloadWorker"));
    }

    ~DownloadWorker() override
    {
        stopAndWait();
    }

    void enqueue(Job job)
    {
        QMutexLocker locker(&m_Mutex);
        if (m_Stop) {
            return;
        }
        m_Queue.push_back(std::move(job));
        m_Cond.wakeOne();
    }

    void stopAndWait()
    {
        {
            QMutexLocker locker(&m_Mutex);
            m_Stop = true;
            for (const Job& job : m_Queue) {
                if (job.cancelFlag) {
                    job.cancelFlag->store(true);
                }
            }
            m_Queue.clear();
            m_Cond.wakeAll();
        }
        if (isRunning()) {
            wait();
        }
    }

protected:
    void run() override
    {
        FileMapping::ProtocolClientPtr client;
        quint64 connectedGeneration = 0;
        QString connectedHostUuid;

        auto ensureConnected = [&](const Job& job, QString& outError) -> bool {
            if (client && connectedGeneration == job.generation && connectedHostUuid == job.computer.uuid) {
                return true;
            }
            client.reset();
            connectedGeneration = 0;
            connectedHostUuid.clear();

            if (!m_Factory) {
                outError = QStringLiteral("协议客户端未初始化");
                return false;
            }
            auto nextClient = m_Factory(job.computer);
            if (!nextClient) {
                outError = QStringLiteral("无法创建下载连接");
                return false;
            }
            const FileMapping::Capability cap = nextClient->fetchCapability(job.timeoutMs);
            QString status;
            QString title;
            QString guide;
            classifyCapabilityError(cap, status, title, guide);
            if (status != QStringLiteral("ready")) {
                outError = title.isEmpty() ? QStringLiteral("远端文件映射不可用") : title;
                return false;
            }
            const FileMapping::Error connErr = nextClient->connectSession(cap, job.timeoutMs);
            if (!connErr.ok()) {
                outError = localizeProtocolError(connErr, QStringLiteral("连接下载会话"));
                return false;
            }
            client = std::move(nextClient);
            connectedGeneration = job.generation;
            connectedHostUuid = job.computer.uuid;
            return true;
        };

        auto isCancelled = [&](const Job& job) -> bool {
            return m_Stop ||
                   (job.cancelFlag && job.cancelFlag->load()) ||
                   job.generation != m_Owner->m_Generation.load();
        };

        auto emitProgress = [&](const QString& transferId,
                                const QString& status,
                                const QString& errorMessage,
                                qint64 bytesTransferred,
                                qint64 totalBytes,
                                int filesCompleted,
                                int filesTotal,
                                const QString& destPath,
                                const QString& destDir) {
            if (m_Stop) {
                return;
            }
            QMetaObject::invokeMethod(m_Owner, [owner = m_Owner,
                                                transferId,
                                                status,
                                                errorMessage,
                                                bytesTransferred,
                                                totalBytes,
                                                filesCompleted,
                                                filesTotal,
                                                destPath,
                                                destDir]() {
                owner->updateTransferProgressOnUi(
                    transferId,
                    status,
                    errorMessage,
                    bytesTransferred,
                    totalBytes,
                    filesCompleted,
                    filesTotal,
                    destPath,
                    destDir);
            }, Qt::QueuedConnection);
        };

        for (;;) {
            Job job;
            {
                QMutexLocker locker(&m_Mutex);
                while (!m_Stop && m_Queue.empty()) {
                    m_Cond.wait(&m_Mutex);
                }
                if (m_Stop) {
                    break;
                }
                job = std::move(m_Queue.front());
                m_Queue.pop_front();
            }

            if (isCancelled(job)) {
                emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                             0, static_cast<qint64>(job.knownSize), 0, job.isDirectory ? 0 : 1,
                             QString(), job.targetDir);
                continue;
            }

            emitProgress(job.id, QStringLiteral("downloading"), QString(),
                         0, static_cast<qint64>(job.knownSize), 0, job.isDirectory ? 0 : 1,
                         QString(), job.targetDir);

            QString connectErr;
            if (!ensureConnected(job, connectErr)) {
                if (isCancelled(job)) {
                    emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                                 0, static_cast<qint64>(job.knownSize), 0, job.isDirectory ? 0 : 1,
                                 QString(), job.targetDir);
                } else {
                    emitProgress(job.id, QStringLiteral("failed"), connectErr,
                                 0, static_cast<qint64>(job.knownSize), 0, job.isDirectory ? 0 : 1,
                                 QString(), job.targetDir);
                }
                continue;
            }

            if (!job.isDirectory) {
                executeSingleFileDownload(job, client, isCancelled, emitProgress);
            } else {
                executeDirectoryDownload(job, client, isCancelled, emitProgress);
            }

            // If network broke mid-transfer, drop client so next job reconnects cleanly
            if (m_Stop) {
                break;
            }
        }

        client.reset();
    }

private:
    struct PlannedFile {
        QString remotePath;
        QString localDir;
        QString safeFileName;
        quint64 size = 0;
    };

    template <typename CancelPred, typename ProgressEmit>
    bool streamFileToDisk(const Job& job,
                          const FileMapping::ProtocolClientPtr& client,
                          const QString& remoteFilePath,
                          quint64 expectedSize,
                          const QString& destDir,
                          const QString& safeFileName,
                          qint64& cumulativeBytes,
                          qint64 totalBytes,
                          int filesCompleted,
                          int filesTotal,
                          QString& outFinalPath,
                          QString& outError,
                          bool& outCancelled,
                          CancelPred&& isCancelled,
                          ProgressEmit&& emitProgress)
    {
        outCancelled = false;
        if (!QDir(destDir).exists() && !QDir().mkpath(destDir)) {
            outError = QStringLiteral("无法创建本地目标目录");
            return false;
        }

        static std::atomic<quint64> partSeq{1};
        const QString partFileName = QStringLiteral(".%1.%2.%3.part")
            .arg(safeFileName, job.id)
            .arg(partSeq.fetch_add(1));
        const QString partPath = QDir(destDir).filePath(partFileName);

        QFile partFile(partPath);
        if (!partFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            outError = QStringLiteral("无法创建临时文件：%1").arg(partFile.errorString());
            return false;
        }

        auto cleanupPart = [&]() {
            if (partFile.isOpen()) {
                partFile.close();
            }
            QFile::remove(partPath);
        };

        QElapsedTimer progressTimer;
        progressTimer.start();

        quint64 offset = 0;
        if (expectedSize == 0) {
            if (isCancelled(job)) {
                cleanupPart();
                outCancelled = true;
                return false;
            }
            // Empty file: nothing further to read, commit empty file cleanly
        } else {
            while (offset < expectedSize) {
                if (isCancelled(job)) {
                    cleanupPart();
                    outCancelled = true;
                    return false;
                }

                const quint32 chunkLen = static_cast<quint32>(
                    qMin<quint64>(FileTransferController::kDownloadChunkBytes, expectedSize - offset));
                const FileMapping::ReadResult readRes = client->read(
                    job.mappingId, remoteFilePath, offset, chunkLen, job.timeoutMs);

                if (isCancelled(job)) {
                    cleanupPart();
                    outCancelled = true;
                    return false;
                }

                if (!readRes.ok()) {
                    cleanupPart();
                    outError = localizeProtocolError(readRes.error, QStringLiteral("读取远端文件"));
                    return false;
                }

                if (readRes.data.isEmpty()) {
                    cleanupPart();
                    outError = QStringLiteral("远端文件读取提前结束（已读取 %1 / %2 字节）")
                        .arg(offset)
                        .arg(expectedSize);
                    return false;
                }

                const qint64 written = partFile.write(readRes.data);
                if (written != readRes.data.size()) {
                    cleanupPart();
                    outError = QStringLiteral("写入本地磁盘失败：%1").arg(partFile.errorString());
                    return false;
                }

                offset += static_cast<quint64>(written);
                cumulativeBytes += written;

                if (progressTimer.elapsed() >= kProgressEmitIntervalMs || offset >= expectedSize) {
                    progressTimer.restart();
                    emitProgress(job.id, QStringLiteral("downloading"), QString(),
                                 cumulativeBytes, qMax<qint64>(totalBytes, cumulativeBytes),
                                 filesCompleted, filesTotal,
                                 QString(), destDir);
                }
            }
        }

        if (!partFile.flush()) {
            cleanupPart();
            outError = QStringLiteral("刷新本地文件缓冲失败：%1").arg(partFile.errorString());
            return false;
        }
        partFile.close();

        if (isCancelled(job)) {
            QFile::remove(partPath);
            outCancelled = true;
            return false;
        }

        if (!commitPartFileUniquely(partPath, destDir, safeFileName, outFinalPath, outError)) {
            QFile::remove(partPath);
            return false;
        }
        return true;
    }

    template <typename CancelPred, typename ProgressEmit>
    void executeSingleFileDownload(const Job& job,
                                   const FileMapping::ProtocolClientPtr& client,
                                   CancelPred&& isCancelled,
                                   ProgressEmit&& emitProgress)
    {
        quint64 expectedSize = job.knownSize;
        const FileMapping::StatResult statRes = client->stat(job.mappingId, job.remotePath, job.timeoutMs);
        if (isCancelled(job)) {
            emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                         0, static_cast<qint64>(expectedSize), 0, 1,
                         QString(), job.targetDir);
            return;
        }
        if (statRes.ok() && statRes.stat.exists && !statRes.stat.directory) {
            expectedSize = statRes.stat.size;
        }

        const QString safeName = FileMapping::safeFileName(job.name, QStringLiteral("download"), 180);
        qint64 cumulativeBytes = 0;
        QString finalPath;
        QString errorMessage;
        bool cancelled = false;

        const bool ok = streamFileToDisk(
            job,
            client,
            job.remotePath,
            expectedSize,
            job.targetDir,
            safeName,
            cumulativeBytes,
            static_cast<qint64>(expectedSize),
            0,
            1,
            finalPath,
            errorMessage,
            cancelled,
            isCancelled,
            emitProgress);

        if (cancelled) {
            emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                         cumulativeBytes, static_cast<qint64>(expectedSize), 0, 1,
                         QString(), job.targetDir);
            return;
        }
        if (!ok) {
            emitProgress(job.id, QStringLiteral("failed"), errorMessage,
                         cumulativeBytes, static_cast<qint64>(expectedSize), 0, 1,
                         QString(), job.targetDir);
            return;
        }

        emitProgress(job.id, QStringLiteral("completed"), QString(),
                     cumulativeBytes, static_cast<qint64>(expectedSize), 1, 1,
                     finalPath, QDir::toNativeSeparators(job.targetDir));
    }

    template <typename CancelPred, typename ProgressEmit>
    void executeDirectoryDownload(const Job& job,
                                  const FileMapping::ProtocolClientPtr& client,
                                  CancelPred&& isCancelled,
                                  ProgressEmit&& emitProgress)
    {
        struct DirNode {
            QString remotePath;
            QString relativeLocalDir;
            int depth = 0;
        };

        QString rootDestDir;
        QString dirCreateErr;
        if (!createUniqueDirectory(job.targetDir, job.name, rootDestDir, dirCreateErr)) {
            emitProgress(job.id, QStringLiteral("failed"), dirCreateErr,
                         0, 0, 0, 0, QString(), job.targetDir);
            return;
        }

        std::deque<DirNode> pendingDirs;
        pendingDirs.push_back({ FileTransferController::normalizeRemotePath(job.remotePath), QString(), 0 });

        QSet<QString> visitedRemotePaths;
        QStringList dirsToCreate;
        QList<PlannedFile> plannedFiles;
        quint64 totalBytes = 0;

        while (!pendingDirs.empty()) {
            if (isCancelled(job)) {
                emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                             0, static_cast<qint64>(totalBytes), 0, plannedFiles.size(),
                             rootDestDir, rootDestDir);
                return;
            }

            const DirNode current = std::move(pendingDirs.front());
            pendingDirs.pop_front();

            if (current.depth > kMaxRecursionDepth) {
                emitProgress(job.id, QStringLiteral("failed"), QStringLiteral("远端目录层级过深（超过 64 层）"),
                             0, static_cast<qint64>(totalBytes), 0, plannedFiles.size(),
                             rootDestDir, rootDestDir);
                return;
            }

            if (visitedRemotePaths.contains(current.remotePath)) {
                continue;
            }
            visitedRemotePaths.insert(current.remotePath);

            const FileMapping::ListResult listRes = client->list(job.mappingId, current.remotePath, job.timeoutMs);
            if (isCancelled(job)) {
                emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                             0, static_cast<qint64>(totalBytes), 0, plannedFiles.size(),
                             rootDestDir, rootDestDir);
                return;
            }
            if (!listRes.ok()) {
                emitProgress(job.id, QStringLiteral("failed"),
                             localizeProtocolError(listRes.error, QStringLiteral("遍历远端文件夹")),
                             0, static_cast<qint64>(totalBytes), 0, plannedFiles.size(),
                             rootDestDir, rootDestDir);
                return;
            }

            const QString localDirForCurrent = current.relativeLocalDir.isEmpty()
                ? rootDestDir
                : QDir(rootDestDir).filePath(current.relativeLocalDir);

            for (const FileMapping::RemoteEntry& entry : listRes.entries) {
                const QString entryName = !entry.displayName.isEmpty()
                    ? entry.displayName
                    : QFileInfo(entry.path).fileName();
                const QString safeChild = FileMapping::safeFileName(entryName, QStringLiteral("item"), 180);
                const QString childRemotePath = !entry.path.isEmpty()
                    ? FileTransferController::normalizeRemotePath(entry.path)
                    : joinRemotePath(current.remotePath, entryName);

                if (entry.directory) {
                    const QString childRelDir = current.relativeLocalDir.isEmpty()
                        ? safeChild
                        : (current.relativeLocalDir + QLatin1Char('/') + safeChild);
                    dirsToCreate.append(QDir(rootDestDir).filePath(childRelDir));
                    pendingDirs.push_back({ childRemotePath, childRelDir, current.depth + 1 });
                } else {
                    PlannedFile pf;
                    pf.remotePath = childRemotePath;
                    pf.localDir = localDirForCurrent;
                    pf.safeFileName = safeChild;
                    pf.size = entry.size;
                    plannedFiles.append(std::move(pf));
                    totalBytes += entry.size;
                }
            }
        }

        for (const QString& subDir : dirsToCreate) {
            if (!QDir().mkpath(subDir)) {
                emitProgress(job.id, QStringLiteral("failed"), QStringLiteral("无法创建本地子文件夹"),
                             0, static_cast<qint64>(totalBytes), 0, plannedFiles.size(),
                             rootDestDir, rootDestDir);
                return;
            }
        }

        const int filesTotal = plannedFiles.size();
        emitProgress(job.id, QStringLiteral("downloading"), QString(),
                     0, static_cast<qint64>(totalBytes), 0, filesTotal,
                     rootDestDir, rootDestDir);

        qint64 cumulativeBytes = 0;
        int filesCompleted = 0;
        for (const PlannedFile& pf : plannedFiles) {
            if (isCancelled(job)) {
                emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                             cumulativeBytes, static_cast<qint64>(totalBytes),
                             filesCompleted, filesTotal,
                             rootDestDir, rootDestDir);
                return;
            }

            quint64 fileSize = pf.size;
            if (fileSize == 0) {
                const FileMapping::StatResult st = client->stat(job.mappingId, pf.remotePath, job.timeoutMs);
                if (st.ok() && st.stat.exists && !st.stat.directory) {
                    fileSize = st.stat.size;
                    totalBytes += fileSize;
                }
            }

            QString finalPath;
            QString errMsg;
            bool cancelled = false;
            const bool ok = streamFileToDisk(
                job,
                client,
                pf.remotePath,
                fileSize,
                pf.localDir,
                pf.safeFileName,
                cumulativeBytes,
                static_cast<qint64>(totalBytes),
                filesCompleted,
                filesTotal,
                finalPath,
                errMsg,
                cancelled,
                isCancelled,
                emitProgress);

            if (cancelled) {
                emitProgress(job.id, QStringLiteral("cancelled"), QString(),
                             cumulativeBytes, static_cast<qint64>(totalBytes),
                             filesCompleted, filesTotal,
                             rootDestDir, rootDestDir);
                return;
            }
            if (!ok) {
                emitProgress(job.id, QStringLiteral("failed"), errMsg,
                             cumulativeBytes, static_cast<qint64>(totalBytes),
                             filesCompleted, filesTotal,
                             rootDestDir, rootDestDir);
                return;
            }

            ++filesCompleted;
            emitProgress(job.id, QStringLiteral("downloading"), QString(),
                         cumulativeBytes, qMax<qint64>(static_cast<qint64>(totalBytes), cumulativeBytes),
                         filesCompleted, filesTotal,
                         rootDestDir, rootDestDir);
        }

        emitProgress(job.id, QStringLiteral("completed"), QString(),
                     cumulativeBytes, qMax<qint64>(static_cast<qint64>(totalBytes), cumulativeBytes),
                     filesCompleted, filesTotal,
                     rootDestDir, rootDestDir);
    }

    FileTransferController* m_Owner;
    ClientFactoryFn m_Factory;
    QMutex m_Mutex;
    QWaitCondition m_Cond;
    std::deque<Job> m_Queue;
    bool m_Stop = false;
};

// ============================================================================
// CompanionProbeWorker: dedicated thread for non-blocking companion probe & mkdir
// Never blocks BrowseWorker or DownloadWorker (48020 read-only path).
// ============================================================================
class FileTransferController::CompanionProbeWorker : public QThread
{
public:
    enum class JobKind {
        Probe,
        Mkdir
    };

    struct Job {
        JobKind kind = JobKind::Probe;
        quint64 generation = 0;
        quint64 probeSeq = 0;
        UploadCompanion::CompanionHostTarget target;
        UploadCompanion::CompanionClientIdentity identity;
        UploadCompanion::ProbeOptions probeOptions;
        UploadCompanion::MkdirRequest mkdirRequest;
        int controlTimeoutMs = UploadCompanion::kDefaultControlTimeoutMs;
        std::shared_ptr<std::atomic_bool> cancelFlag;
    };

    CompanionProbeWorker(FileTransferController* owner,
                         UploadCompanion::UploadCompanionClientFactory factory)
        : m_Owner(owner),
          m_Factory(std::move(factory))
    {
        setObjectName(QStringLiteral("FileTransferCompanionProbeWorker"));
    }

    ~CompanionProbeWorker() override
    {
        stopAndWait();
    }

    void setFactory(UploadCompanion::UploadCompanionClientFactory factory)
    {
        QMutexLocker locker(&m_Mutex);
        m_Factory = std::move(factory);
        m_InvalidateClient = true;
    }

    void cancelActiveProbe()
    {
        QMutexLocker locker(&m_Mutex);
        if (m_ActiveProbeCancelFlag) {
            m_ActiveProbeCancelFlag->store(true, std::memory_order_release);
        }
        // Drop any stale queued Probe jobs; keep valid Mkdir if still same generation.
        std::deque<Job> kept;
        for (Job& j : m_Queue) {
            if (j.kind != JobKind::Probe) {
                kept.push_back(std::move(j));
            } else if (j.cancelFlag) {
                j.cancelFlag->store(true, std::memory_order_release);
            }
        }
        m_Queue.swap(kept);
    }

    void enqueue(Job job)
    {
        QMutexLocker locker(&m_Mutex);
        if (m_Stop) {
            return;
        }
        if (job.kind == JobKind::Probe) {
            if (m_ActiveProbeCancelFlag) {
                m_ActiveProbeCancelFlag->store(true, std::memory_order_release);
            }
            std::deque<Job> kept;
            for (Job& j : m_Queue) {
                if (j.kind != JobKind::Probe) {
                    kept.push_back(std::move(j));
                } else if (j.cancelFlag) {
                    j.cancelFlag->store(true, std::memory_order_release);
                }
            }
            m_Queue.swap(kept);
            m_ActiveProbeCancelFlag = job.cancelFlag;
        }
        m_Queue.push_back(std::move(job));
        m_Cond.wakeOne();
    }

    void stopAndWait()
    {
        {
            QMutexLocker locker(&m_Mutex);
            m_Stop = true;
            if (m_ActiveProbeCancelFlag) {
                m_ActiveProbeCancelFlag->store(true, std::memory_order_release);
            }
            for (const Job& job : m_Queue) {
                if (job.cancelFlag) {
                    job.cancelFlag->store(true, std::memory_order_release);
                }
            }
            m_Queue.clear();
            m_Cond.wakeAll();
        }
        if (isRunning()) {
            wait();
        }
    }

protected:
    void run() override
    {
        UploadCompanion::UploadCompanionClientPtr client;
        quint64 clientGeneration = 0;
        quint64 clientProbeSeq = 0;

        for (;;) {
            Job job;
            UploadCompanion::UploadCompanionClientFactory factoryCopy;
            bool invalidate = false;
            {
                QMutexLocker locker(&m_Mutex);
                while (!m_Stop && m_Queue.empty()) {
                    m_Cond.wait(&m_Mutex);
                }
                if (m_Stop) {
                    break;
                }
                job = std::move(m_Queue.front());
                m_Queue.pop_front();
                factoryCopy = m_Factory;
                invalidate = m_InvalidateClient;
                m_InvalidateClient = false;
            }

            if (invalidate) {
                client.reset();
                clientGeneration = 0;
                clientProbeSeq = 0;
            }

            if (m_Stop || job.generation != m_Owner->m_Generation.load()) {
                continue;
            }

            if (job.kind == JobKind::Probe) {
                if (job.probeSeq != m_Owner->m_CompanionProbeSeq.load()) {
                    continue;
                }
                client.reset();
                clientGeneration = 0;
                clientProbeSeq = 0;

                UploadCompanion::CapabilityResponse resp;
                if (!factoryCopy) {
                    resp.ok = false;
                    resp.error.kind = UploadCompanion::CompanionErrorKind::NetworkError;
                    resp.error.message = QStringLiteral("Upload companion client factory not configured");
                } else {
                    auto nextClient = factoryCopy(job.target, job.identity);
                    if (!nextClient) {
                        resp.ok = false;
                        resp.error.kind = UploadCompanion::CompanionErrorKind::NetworkError;
                        resp.error.message = QStringLiteral("Failed to create upload companion client");
                    } else {
                        resp = nextClient->probeCapability(job.probeOptions, job.cancelFlag);
                        if (resp.ok && resp.isWritableProtocolCompatible) {
                            client = std::move(nextClient);
                            clientGeneration = job.generation;
                            clientProbeSeq = job.probeSeq;
                        }
                    }
                }

                if (m_Stop ||
                    job.generation != m_Owner->m_Generation.load() ||
                    job.probeSeq != m_Owner->m_CompanionProbeSeq.load() ||
                    (job.cancelFlag && job.cancelFlag->load(std::memory_order_acquire))) {
                    continue;
                }

                const quint64 gen = job.generation;
                const quint64 seq = job.probeSeq;
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, seq, resp]() {
                    owner->applyCompanionProbeResult(gen, seq, resp);
                }, Qt::QueuedConnection);
            } else if (job.kind == JobKind::Mkdir) {
                UploadCompanion::MkdirResponse mkdirResp;
                if (!factoryCopy) {
                    mkdirResp.error.kind = UploadCompanion::CompanionErrorKind::NetworkError;
                    mkdirResp.error.message = QStringLiteral("Upload companion unavailable");
                } else {
                    if (!client || clientGeneration != job.generation || clientProbeSeq != job.probeSeq) {
                        auto nextClient = factoryCopy(job.target, job.identity);
                        if (nextClient) {
                            const auto probeResp = nextClient->probeCapability(job.probeOptions, job.cancelFlag);
                            if (probeResp.ok && probeResp.isWritableProtocolCompatible) {
                                client = std::move(nextClient);
                                clientGeneration = job.generation;
                                clientProbeSeq = job.probeSeq;
                            } else {
                                mkdirResp.error = probeResp.error;
                            }
                        } else {
                            mkdirResp.error.kind = UploadCompanion::CompanionErrorKind::NetworkError;
                            mkdirResp.error.message = QStringLiteral("Failed to create upload companion client");
                        }
                    }

                    if (client && mkdirResp.error.isOk()) {
                        mkdirResp = client->createDirectory(job.mkdirRequest, job.controlTimeoutMs, job.cancelFlag);
                    }
                }

                if (m_Stop || job.generation != m_Owner->m_Generation.load()) {
                    continue;
                }

                const quint64 gen = job.generation;
                const QString mappingId = job.mkdirRequest.mappingId;
                const QString parentPath = job.mkdirRequest.parentPath;
                const QString requestedName = job.mkdirRequest.name;
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, gen, mappingId, parentPath, requestedName, mkdirResp]() {
                    if (gen != owner->m_Generation.load()) {
                        return;
                    }
                    if (!mkdirResp.ok) {
                        const QString reason = localizeCompanionError(mkdirResp.error, QStringLiteral("新建远端文件夹"));
                        owner->setNotice(QStringLiteral("error"), reason);
                        emit owner->remoteFolderCreateFailed(reason);
                        return;
                    }
                    const QString actualName = extractLeafName(mkdirResp.path);
                    if (actualName != requestedName && !actualName.isEmpty()) {
                        owner->setNotice(
                            QStringLiteral("success"),
                            QStringLiteral("远端存在同名项，已自动重命名创建文件夹：%1").arg(actualName));
                    } else {
                        owner->setNotice(
                            QStringLiteral("success"),
                            QStringLiteral("已新建远端文件夹：%1").arg(actualName.isEmpty() ? requestedName : actualName));
                    }
                    emit owner->remoteFolderCreated(mappingId, mkdirResp.path);
                    owner->schedulePostMutationRemoteRefresh(
                        gen, mappingId, { FileTransferController::normalizeRemotePath(parentPath) },
                        {}, true, mkdirResp.path);
                }, Qt::QueuedConnection);
            }
        }

        client.reset();
    }

private:
    FileTransferController* m_Owner;
    UploadCompanion::UploadCompanionClientFactory m_Factory;
    QMutex m_Mutex;
    QWaitCondition m_Cond;
    std::deque<Job> m_Queue;
    std::shared_ptr<std::atomic_bool> m_ActiveProbeCancelFlag;
    bool m_InvalidateClient = false;
    bool m_Stop = false;
};

// ============================================================================
// UploadWorker: dedicated sequential upload thread driving UploadQueueEngine
// Owns its own IUploadCompanionClient instance (never shares QNAM cross-thread).
// ============================================================================
class FileTransferController::UploadWorker : public QThread
{
public:
    struct Job {
        QString transferId;
        quint64 generation = 0;
        quint64 probeSeq = 0;
        UploadCompanion::CompanionHostTarget target;
        UploadCompanion::CompanionClientIdentity identity;
        UploadCompanion::UploadTaskRequest request;
        std::shared_ptr<std::atomic_bool> cancelFlag;
    };

    UploadWorker(FileTransferController* owner,
                 UploadCompanion::UploadCompanionClientFactory factory)
        : m_Owner(owner),
          m_Factory(std::move(factory))
    {
        setObjectName(QStringLiteral("FileTransferUploadWorker"));
    }

    ~UploadWorker() override
    {
        stopAndWait();
    }

    void setFactory(UploadCompanion::UploadCompanionClientFactory factory)
    {
        QMutexLocker locker(&m_Mutex);
        m_Factory = std::move(factory);
        m_InvalidateClient = true;
    }

    void enqueue(Job job)
    {
        QMutexLocker locker(&m_Mutex);
        if (m_Stop) {
            return;
        }
        m_Queue.push_back(std::move(job));
        m_Cond.wakeOne();
    }

    void stopAndWait()
    {
        {
            QMutexLocker locker(&m_Mutex);
            m_Stop = true;
            for (const Job& job : m_Queue) {
                if (job.cancelFlag) {
                    job.cancelFlag->store(true, std::memory_order_release);
                }
            }
            m_Queue.clear();
            m_Cond.wakeAll();
        }
        m_Owner->m_UploadEngine.cancelAll();
        if (isRunning()) {
            wait();
        }
    }

protected:
    void run() override
    {
        UploadCompanion::UploadCompanionClientPtr client;
        quint64 clientGeneration = 0;
        quint64 clientProbeSeq = 0;

        for (;;) {
            Job job;
            UploadCompanion::UploadCompanionClientFactory factoryCopy;
            bool invalidate = false;
            {
                QMutexLocker locker(&m_Mutex);
                while (!m_Stop && m_Queue.empty()) {
                    m_Cond.wait(&m_Mutex);
                }
                if (m_Stop) {
                    break;
                }
                job = std::move(m_Queue.front());
                m_Queue.pop_front();
                factoryCopy = m_Factory;
                invalidate = m_InvalidateClient;
                m_InvalidateClient = false;
            }

            if (invalidate) {
                client.reset();
                clientGeneration = 0;
                clientProbeSeq = 0;
            }

            const quint64 currentGen = m_Owner->m_Generation.load();
            if (m_Stop || job.generation != currentGen) {
                continue;
            }

            const bool cancelledBeforeStart =
                (job.cancelFlag && job.cancelFlag->load(std::memory_order_acquire));
            if (cancelledBeforeStart) {
                UploadCompanion::UploadTaskResult cancelledRes;
                cancelledRes.taskId = job.transferId;
                cancelledRes.generation = job.generation;
                cancelledRes.finalState = UploadCompanion::UploadItemState::Cancelled;
                cancelledRes.error.kind = UploadCompanion::CompanionErrorKind::Cancelled;
                cancelledRes.error.message = QStringLiteral("Upload task cancelled");
                const quint64 gen = job.generation;
                const QString transferId = job.transferId;
                const QString mappingId = job.request.mappingId;
                const QString parentPath = job.request.remoteParentPath;
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, transferId, gen, mappingId, parentPath, cancelledRes]() {
                    owner->finishUploadTaskOnUi(transferId, gen, mappingId, parentPath, cancelledRes);
                }, Qt::QueuedConnection);
                continue;
            }

            if (!client || clientGeneration != job.generation || clientProbeSeq != job.probeSeq) {
                client.reset();
                clientGeneration = 0;
                clientProbeSeq = 0;
                if (factoryCopy) {
                    auto nextClient = factoryCopy(job.target, job.identity);
                    if (nextClient) {
                        UploadCompanion::ProbeOptions fastOpts;
                        fastOpts.singleAddressTimeoutMs = qMax(1500, job.request.controlTimeoutMs / 2);
                        fastOpts.totalBudgetMs = job.request.controlTimeoutMs;
                        const auto probeResp = nextClient->probeCapability(fastOpts, job.cancelFlag);
                        if (probeResp.ok && probeResp.isWritableProtocolCompatible) {
                            client = std::move(nextClient);
                            clientGeneration = job.generation;
                            clientProbeSeq = job.probeSeq;
                        } else {
                            if (m_Stop || job.generation != m_Owner->m_Generation.load()) {
                                continue;
                            }
                            UploadCompanion::UploadTaskResult errRes;
                            errRes.taskId = job.transferId;
                            errRes.generation = job.generation;
                            errRes.finalState = (probeResp.error.kind == UploadCompanion::CompanionErrorKind::Cancelled)
                                ? UploadCompanion::UploadItemState::Cancelled
                                : UploadCompanion::UploadItemState::Failed;
                            errRes.error = probeResp.error;
                            const quint64 gen = job.generation;
                            const QString transferId = job.transferId;
                            const QString mappingId = job.request.mappingId;
                            const QString parentPath = job.request.remoteParentPath;
                            QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, transferId, gen, mappingId, parentPath, errRes]() {
                                owner->finishUploadTaskOnUi(transferId, gen, mappingId, parentPath, errRes);
                            }, Qt::QueuedConnection);
                            continue;
                        }
                    }
                }
            }

            if (!client) {
                if (m_Stop || job.generation != m_Owner->m_Generation.load()) {
                    continue;
                }
                UploadCompanion::UploadTaskResult errRes;
                errRes.taskId = job.transferId;
                errRes.generation = job.generation;
                errRes.finalState = UploadCompanion::UploadItemState::Failed;
                errRes.error.kind = UploadCompanion::CompanionErrorKind::NetworkError;
                errRes.error.message = QStringLiteral("Upload companion client unavailable");
                const quint64 gen = job.generation;
                const QString transferId = job.transferId;
                const QString mappingId = job.request.mappingId;
                const QString parentPath = job.request.remoteParentPath;
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, transferId, gen, mappingId, parentPath, errRes]() {
                    owner->finishUploadTaskOnUi(transferId, gen, mappingId, parentPath, errRes);
                }, Qt::QueuedConnection);
                continue;
            }

            QElapsedTimer progressThrottle;
            progressThrottle.start();
            UploadCompanion::UploadItemState lastSentState = UploadCompanion::UploadItemState::Queued;
            bool hasSentProgress = false;

            auto progressCb = [&](const UploadCompanion::UploadProgressSnapshot& snap) {
                if (m_Stop || snap.generation != m_Owner->m_Generation.load()) {
                    return;
                }
                const bool stateChanged = !hasSentProgress || snap.state != lastSentState;
                if (!stateChanged && progressThrottle.elapsed() < kProgressEmitIntervalMs) {
                    return;
                }
                hasSentProgress = true;
                lastSentState = snap.state;
                progressThrottle.restart();
                QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, snap]() {
                    owner->updateUploadProgressOnUi(snap);
                }, Qt::QueuedConnection);
            };

            const UploadCompanion::UploadTaskResult result =
                m_Owner->m_UploadEngine.executeTask(*client, job.request, progressCb, job.cancelFlag);

            if (m_Stop || job.generation != m_Owner->m_Generation.load()) {
                continue;
            }

            const quint64 gen = job.generation;
            const QString transferId = job.transferId;
            const QString mappingId = job.request.mappingId;
            const QString parentPath = job.request.remoteParentPath;
            QMetaObject::invokeMethod(m_Owner, [owner = m_Owner, transferId, gen, mappingId, parentPath, result]() {
                owner->finishUploadTaskOnUi(transferId, gen, mappingId, parentPath, result);
            }, Qt::QueuedConnection);
        }

        client.reset();
    }

private:
    FileTransferController* m_Owner;
    UploadCompanion::UploadCompanionClientFactory m_Factory;
    QMutex m_Mutex;
    QWaitCondition m_Cond;
    std::deque<Job> m_Queue;
    bool m_InvalidateClient = false;
    bool m_Stop = false;
};

// ============================================================================
// FileTransferController implementation
// ============================================================================

#ifndef MOONLIGHT_FILE_TRANSFER_NO_PRODUCTION_DEFAULTS
FileTransferController::FileTransferController(ComputerManager* computerManager, QObject* parent)
    : FileTransferController(computerManager, {}, parent)
{
}

FileTransferController::FileTransferController(ComputerManager* computerManager,
                                               ClientFactoryFn clientFactory,
                                               QObject* parent)
    : FileTransferController(
          [computerManager](const QString& hostUuid) -> HostSnapshot {
              HostSnapshot snapshot;
              if (!computerManager || hostUuid.isEmpty()) {
                  return snapshot;
              }
              computerManager->visitDesktopHost(hostUuid, [&](NvComputer& computer) {
                  snapshot.found = true;
                  snapshot.online = (computer.state == NvComputer::CS_ONLINE);
                  snapshot.paired = (computer.pairState == NvComputer::PS_PAIRED);
                  snapshot.uuid = computer.uuid;
                  snapshot.name = computer.name;
                  snapshot.computer = computer;
              });
              return snapshot;
          },
          clientFactory
              ? std::move(clientFactory)
              : ClientFactoryFn([](const NvComputer& computer) -> FileMapping::ProtocolClientPtr {
                    return std::make_shared<FileMappingProtocolAdapter>(computer);
                }),
          UploadCompanion::QtUploadCompanionClient::productionFactory(),
          QString(),
          parent)
{
    m_CompanionIdentityProvider = []() -> UploadCompanion::CompanionClientIdentity {
        if (IdentityManager* im = IdentityManager::get()) {
            return UploadCompanion::CompanionClientIdentity::fromSslConfiguration(im->getSslConfig());
        }
        return UploadCompanion::CompanionClientIdentity();
    };
}
#endif

FileTransferController::FileTransferController(HostLookupFn hostLookup,
                                               ClientFactoryFn clientFactory,
                                               QObject* parent)
    : FileTransferController(std::move(hostLookup),
                             std::move(clientFactory),
                             UploadCompanion::UploadCompanionClientFactory{},
                             QString(),
                             parent)
{
}

FileTransferController::FileTransferController(
    HostLookupFn hostLookup,
    ClientFactoryFn clientFactory,
    UploadCompanion::UploadCompanionClientFactory uploadClientFactory,
    QString companionSettingsIniPath,
    QObject* parent)
    : QObject(parent),
      m_HostLookup(std::move(hostLookup)),
      m_ClientFactory(std::move(clientFactory)),
      m_UploadClientFactory(std::move(uploadClientFactory))
{
    m_LocalHostName = QSysInfo::machineHostName().trimmed();
    if (m_LocalHostName.isEmpty()) {
        m_LocalHostName = QStringLiteral("本机");
    }

    if (!companionSettingsIniPath.trimmed().isEmpty()) {
        m_CompanionSettings = std::make_unique<UploadCompanion::CompanionHostSettings>(
            companionSettingsIniPath.trimmed());
    } else {
        m_CompanionSettings = std::make_unique<UploadCompanion::CompanionHostSettings>();
    }

    m_BrowseWorker = std::make_unique<BrowseWorker>(this, m_ClientFactory);
    m_DownloadWorker = std::make_unique<DownloadWorker>(this, m_ClientFactory);
    m_CompanionProbeWorker = std::make_unique<CompanionProbeWorker>(this, m_UploadClientFactory);
    m_UploadWorker = std::make_unique<UploadWorker>(this, m_UploadClientFactory);
    m_BrowseWorker->start();
    m_DownloadWorker->start();
    m_CompanionProbeWorker->start();
    m_UploadWorker->start();

    initLocalDefaults();
}

FileTransferController::~FileTransferController()
{
    shutdownWorkers();
}

void FileTransferController::shutdownWorkers()
{
    const quint64 nextGen = m_Generation.fetch_add(1) + 1;
    m_CompanionProbeSeq.fetch_add(1);
    m_UploadEngine.setActiveGeneration(nextGen);
    m_UploadEngine.cancelAll();
    for (auto& rec : m_Transfers) {
        if (rec.cancelFlag) {
            rec.cancelFlag->store(true, std::memory_order_release);
        }
    }
    if (m_CompanionProbeWorker) {
        m_CompanionProbeWorker->stopAndWait();
    }
    if (m_UploadWorker) {
        m_UploadWorker->stopAndWait();
    }
    if (m_BrowseWorker) {
        m_BrowseWorker->stopAndWait();
    }
    if (m_DownloadWorker) {
        m_DownloadWorker->stopAndWait();
    }
}

void FileTransferController::setTimeoutMs(int timeoutMs)
{
    m_TimeoutMs = qMax(500, timeoutMs);
}

void FileTransferController::setUploadCompanionClientFactory(
    UploadCompanion::UploadCompanionClientFactory factory)
{
    m_UploadClientFactory = std::move(factory);
    if (m_CompanionProbeWorker) {
        m_CompanionProbeWorker->setFactory(m_UploadClientFactory);
    }
    if (m_UploadWorker) {
        m_UploadWorker->setFactory(m_UploadClientFactory);
    }
}

void FileTransferController::setCompanionClientIdentityProvider(CompanionIdentityProviderFn provider)
{
    m_CompanionIdentityProvider = std::move(provider);
}

void FileTransferController::setCompanionSettingsIniPath(const QString& iniFilePath)
{
    if (!iniFilePath.trimmed().isEmpty()) {
        m_CompanionSettings = std::make_unique<UploadCompanion::CompanionHostSettings>(iniFilePath.trimmed());
    } else {
        m_CompanionSettings = std::make_unique<UploadCompanion::CompanionHostSettings>();
    }
    if (!m_HostUuid.isEmpty() && m_CompanionSettings) {
        m_CompanionHostConfig = m_CompanionSettings->load(m_HostUuid);
        emit companionStateChanged();
    }
}

void FileTransferController::setCompanionProbeOptions(const UploadCompanion::ProbeOptions& autoOptions,
                                                      const UploadCompanion::ProbeOptions& manualOptions)
{
    m_AutoProbeOptions = autoOptions;
    m_ManualProbeOptions = manualOptions;
}

void FileTransferController::setUploadTaskChunkOptions(quint32 maxChunkBytesOverride, int maxVerifyAttempts)
{
    m_MaxUploadChunkOverride = maxChunkBytesOverride;
    m_MaxUploadVerifyAttempts = qMax(1, maxVerifyAttempts);
}

void FileTransferController::setWindowOpen(bool open)
{
    if (m_WindowOpen == open) {
        return;
    }
    m_WindowOpen = open;
    emit windowOpenChanged();
}

void FileTransferController::closeWindow()
{
    setWindowOpen(false);
}

QString FileTransferController::companionStatus() const
{
    switch (m_CompanionProbeState) {
    case CompanionProbeState::Idle:
        return QStringLiteral("idle");
    case CompanionProbeState::Probing:
        return QStringLiteral("probing");
    case CompanionProbeState::NotDetected:
        return QStringLiteral("not_detected");
    case CompanionProbeState::AuthFailed:
        return QStringLiteral("auth_failed");
    case CompanionProbeState::VersionUnsupported:
        return QStringLiteral("version_unsupported");
    case CompanionProbeState::Ready:
        if (!m_RemoteCurrentMappingId.isEmpty() && !isMappingWritable(m_RemoteCurrentMappingId)) {
            return QStringLiteral("unauthorized_mapping");
        }
        return QStringLiteral("ready");
    }
    return QStringLiteral("idle");
}

QString FileTransferController::companionStatusTitle() const
{
    const QString status = companionStatus();
    if (status == QLatin1String("probing")) {
        return QStringLiteral("正在检测被控端上传伴侣…");
    }
    if (status == QLatin1String("ready")) {
        if (m_WritableMappingIds.isEmpty()) {
            return QStringLiteral("已连接上传伴侣（尚未开放可写目录）");
        }
        return currentRemoteWritable()
            ? QStringLiteral("上传伴侣已就绪（当前目录可写）")
            : QStringLiteral("上传伴侣已就绪（请选择可写共享目录）");
    }
    if (status == QLatin1String("unauthorized_mapping")) {
        return QStringLiteral("当前远端目录未开放写入");
    }
    if (status == QLatin1String("auth_failed")) {
        return m_CompanionProbeTitle.isEmpty()
            ? QStringLiteral("上传伴侣身份校验未通过")
            : m_CompanionProbeTitle;
    }
    if (status == QLatin1String("version_unsupported")) {
        return QStringLiteral("上传伴侣版本不兼容");
    }
    if (status == QLatin1String("not_detected")) {
        return QStringLiteral("未检测到被控端上传伴侣服务");
    }
    return QStringLiteral("未检测上传伴侣");
}

QString FileTransferController::companionStatusMessage() const
{
    const QString status = companionStatus();
    if (status == QLatin1String("probing")) {
        return QStringLiteral("正在后台独立探测被控端上传伴侣（端口 %1），浏览和下载不受影响。").arg(m_CompanionHostConfig.port);
    }
    if (status == QLatin1String("ready")) {
        if (m_WritableMappingIds.isEmpty()) {
            return QStringLiteral("已连接上传伴侣，但被控端尚未勾选任何可写共享目录，当前仅可浏览和下载（只读）。");
        }
        if (m_RemoteCurrentMappingId.isEmpty()) {
            return QStringLiteral("已连接上传伴侣，请双击进入带「可写」标记的共享目录后发送文件。");
        }
        return QStringLiteral("当前目录已开放写入，可在左侧勾选本机文件或文件夹后点击「发送 →」。");
    }
    if (status == QLatin1String("unauthorized_mapping")) {
        return QStringLiteral("当前共享目录未在被控端上传伴侣中开放写入权限，当前仅可浏览和下载（只读）。");
    }
    if (status == QLatin1String("auth_failed")) {
        return m_CompanionProbeMessage.isEmpty()
            ? QStringLiteral("上传伴侣证书校验或 mTLS 认证失败，已拒绝写入（请检查主机配对状态，切勿关闭校验）。")
            : m_CompanionProbeMessage;
    }
    if (status == QLatin1String("version_unsupported")) {
        return m_CompanionProbeMessage.isEmpty()
            ? QStringLiteral("被控端上传伴侣协议版本不兼容或缺少核心写入能力，当前仅支持只读浏览和下载。")
            : m_CompanionProbeMessage;
    }
    if (status == QLatin1String("not_detected")) {
        return m_CompanionProbeMessage.isEmpty()
            ? QStringLiteral("未检测到被控端上传伴侣服务，当前仅可浏览和下载（只读）。")
            : m_CompanionProbeMessage;
    }
    return QStringLiteral("未检测到被控端上传伴侣服务，当前仅可浏览和下载（只读）。");
}

bool FileTransferController::isMappingWritable(const QString& mappingId) const
{
    return m_CompanionProbeState == CompanionProbeState::Ready &&
           !mappingId.isEmpty() &&
           m_WritableMappingIds.contains(mappingId);
}

bool FileTransferController::currentRemoteWritable() const
{
    return m_HasActiveComputer &&
           m_ActiveComputerPaired &&
           remoteReady() &&
           m_CompanionProbeState == CompanionProbeState::Ready &&
           !m_RemoteCurrentMappingId.isEmpty() &&
           m_WritableMappingIds.contains(m_RemoteCurrentMappingId);
}

bool FileTransferController::canUpload() const
{
    return currentRemoteWritable() && !m_SelectedLocalPaths.isEmpty();
}

QString FileTransferController::companionEndpointDisplay() const
{
    if (m_CompanionProbeState != CompanionProbeState::Ready || m_CompanionSelectedHost.isEmpty()) {
        return {};
    }
    if (m_CompanionSelectedPort > 0) {
        return QStringLiteral("%1:%2").arg(m_CompanionSelectedHost).arg(m_CompanionSelectedPort);
    }
    return m_CompanionSelectedHost;
}

QString FileTransferController::currentUploadBlockerReason() const
{
    if (!m_HasActiveComputer || !m_ActiveComputerPaired) {
        return QStringLiteral("当前未连接已配对的远端主机，仅支持只读浏览和下载，无法发送文件。");
    }
    if (m_CompanionProbeState == CompanionProbeState::Probing) {
        return QStringLiteral("正在后台检测被控端上传伴侣，请稍候片刻（当前浏览与下载不受影响）。");
    }
    if (m_CompanionProbeState == CompanionProbeState::AuthFailed) {
        return companionStatusMessage();
    }
    if (m_CompanionProbeState == CompanionProbeState::VersionUnsupported) {
        return companionStatusMessage();
    }
    if (m_CompanionProbeState != CompanionProbeState::Ready) {
        return QStringLiteral("未检测到被控端上传伴侣服务，当前仅可浏览和下载（只读）；可在被控端部署上传伴侣或在右上角检查伴侣端口设置。");
    }
    if (!remoteReady()) {
        return QStringLiteral("远端只读文件共享尚未就绪，请先等待远端共享目录加载完成。");
    }
    if (m_RemoteCurrentMappingId.isEmpty()) {
        if (m_WritableMappingIds.isEmpty()) {
            return QStringLiteral("已连接上传伴侣，但被控端尚未开放任何可写目录（当前仅只读）。请在被控端伴侣中勾选可写目录。");
        }
        return QStringLiteral("远端共享根目录不能直接上传，请先进入一个已开放写入的远端共享目录。");
    }
    if (!m_WritableMappingIds.contains(m_RemoteCurrentMappingId)) {
        return QStringLiteral("当前远端共享目录未开放写入权限（当前仅只读），请切换到被控端已授权写入的共享目录。");
    }
    if (m_SelectedLocalPaths.isEmpty()) {
        return QStringLiteral("请先在左侧勾选要发送的本机文件或文件夹。");
    }
    return {};
}

QString FileTransferController::uploadUnsupportedMessage() const
{
    const QString blocker = currentUploadBlockerReason();
    if (!blocker.isEmpty()) {
        return blocker;
    }
    return QStringLiteral("当前目录支持上传，点击「发送 →」即可将已勾选的本机文件或文件夹发送到远端。");
}

QString FileTransferController::formatByteSize(qint64 bytes)
{
    if (bytes < 0) {
        return QStringLiteral("--");
    }
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    const double kb = static_cast<double>(bytes) / 1024.0;
    if (kb < 1024.0) {
        return QStringLiteral("%1 KB").arg(QString::number(kb, 'f', kb < 100.0 ? 2 : 1));
    }
    const double mb = kb / 1024.0;
    if (mb < 1024.0) {
        return QStringLiteral("%1 MB").arg(QString::number(mb, 'f', mb < 100.0 ? 2 : 1));
    }
    const double gb = mb / 1024.0;
    return QStringLiteral("%1 GB").arg(QString::number(gb, 'f', 2));
}

QString FileTransferController::normalizeRemotePath(const QString& path)
{
    QString normalized = path;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (normalized.startsWith(QLatin1Char('/'))) {
        normalized.remove(0, 1);
    }
    while (normalized.endsWith(QLatin1Char('/'))) {
        normalized.chop(1);
    }
    QStringList cleanParts;
    const QStringList parts = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        if (part == QStringLiteral(".")) {
            continue;
        }
        if (part == QStringLiteral("..")) {
            if (!cleanParts.isEmpty()) {
                cleanParts.removeLast();
            }
            continue;
        }
        cleanParts.append(part);
    }
    return cleanParts.join(QLatin1Char('/'));
}

QString FileTransferController::resolveUniqueDestinationPath(const QString& directoryPath,
                                                             const QString& rawName,
                                                             bool isDirectory)
{
    const QString safeName = FileMapping::safeFileName(
        rawName,
        isDirectory ? QStringLiteral("folder") : QStringLiteral("file"),
        180);
    const QDir dir(directoryPath);
    const QString initial = dir.filePath(safeName);
    if (!QFileInfo::exists(initial)) {
        return initial;
    }

    QString baseName = safeName;
    QString extension;
    if (!isDirectory) {
        const int lastDot = safeName.lastIndexOf(QLatin1Char('.'));
        if (lastDot > 0 && lastDot < safeName.size() - 1) {
            baseName = safeName.left(lastDot);
            extension = safeName.mid(lastDot);
        }
    }

    for (int index = 1; index < 10000; ++index) {
        const QString candidateName = QStringLiteral("%1(%2)%3").arg(baseName).arg(index).arg(extension);
        const QString candidate = dir.filePath(candidateName);
        if (!QFileInfo::exists(candidate)) {
            return candidate;
        }
    }

    return dir.filePath(QStringLiteral("%1(%2)%3")
                            .arg(baseName)
                            .arg(QDateTime::currentMSecsSinceEpoch())
                            .arg(extension));
}

void FileTransferController::initLocalDefaults()
{
    m_LocalHistory.clear();
    navigateLocalInternal(QString(), false);
}

void FileTransferController::setNotice(const QString& kind, const QString& message)
{
    m_LastNoticeKind = kind;
    m_LastNoticeMessage = message;
    emit noticeChanged();
}

void FileTransferController::setRemoteState(const QString& status,
                                            bool busy,
                                            const QString& title,
                                            const QString& guideMessage)
{
    m_RemoteStatus = status;
    m_RemoteBusy = busy;
    m_RemoteStatusTitle = title;
    m_RemoteGuideMessage = guideMessage;
    emit remoteStateChanged();
    emit companionStateChanged();
}

void FileTransferController::updateMountSnapshotPath()
{
    QString foundPath;
    if (!m_HostName.isEmpty()) {
        QString homeBase = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
        if (homeBase.isEmpty()) {
            homeBase = QDir::homePath();
        }
        const QDir mirrorRoot(QDir(homeBase).filePath(QStringLiteral("Moonlight Host Files")));
        if (mirrorRoot.exists()) {
            const QString prefix = FileMapping::safeFileName(m_HostName, QStringLiteral("host"), 80) + QLatin1Char('-');
            const QFileInfoList subDirs = mirrorRoot.entryInfoList(
                QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
            for (const QFileInfo& fi : subDirs) {
                if (fi.fileName().startsWith(prefix, Qt::CaseInsensitive)) {
                    foundPath = QDir::toNativeSeparators(fi.absoluteFilePath());
                    break;
                }
            }
        }
    }
    if (m_MountSnapshotPath != foundPath) {
        m_MountSnapshotPath = foundPath;
    }
}

void FileTransferController::openForHost(const QString& hostUuid, const QString& hostName)
{
    const quint64 nextGen = m_Generation.fetch_add(1) + 1;
    m_UploadEngine.setActiveGeneration(nextGen);
    if (m_CompanionProbeWorker) {
        m_CompanionProbeWorker->cancelActiveProbe();
    }

    // Cancel any in-flight transfers belonging to a previous host session
    const bool switchingHost = (!m_HostUuid.isEmpty() && m_HostUuid != hostUuid.trimmed());
    if (switchingHost) {
        bool anyCancelled = false;
        for (auto& rec : m_Transfers) {
            if ((rec.status == QStringLiteral("queued") ||
                 rec.status == QStringLiteral("downloading") ||
                 rec.status == QStringLiteral("uploading")) &&
                rec.cancelFlag) {
                rec.cancelRequested = true;
                rec.cancelFlag->store(true, std::memory_order_release);
                if (rec.direction == QLatin1String("upload")) {
                    m_UploadEngine.cancelTask(rec.id);
                    rec.status = QStringLiteral("cancelled");
                }
                anyCancelled = true;
            }
        }
        if (anyCancelled) {
            emit transfersChanged();
        }
    }

    m_HostUuid = hostUuid.trimmed();
    m_HostName = hostName.trimmed();
    m_HasActiveComputer = false;
    m_ActiveComputerPaired = false;
    m_RemoteMappings.clear();
    m_RemoteCurrentMappingId.clear();
    m_RemoteCurrentMappingName.clear();
    m_RemoteCurrentPath.clear();
    m_RemoteDisplayPath = QStringLiteral("远端共享根目录");
    m_RemoteHistory.clear();
    m_RemoteEntryRecords.clear();
    m_RemoteEntries.clear();
    m_SelectedRemoteKeys.clear();
    m_RemoteListRefreshPending = false;
    m_InvalidatedRemoteDirs.clear();
    resetCompanionStateForHost(m_HostUuid);
    rebuildRemotePathOptions();

    setWindowOpen(true);

    HostSnapshot snapshot;
    if (m_HostLookup && !m_HostUuid.isEmpty()) {
        snapshot = m_HostLookup(m_HostUuid);
    }

    if (m_HostName.isEmpty() && !snapshot.name.isEmpty()) {
        m_HostName = snapshot.name;
    }
    if (m_HostName.isEmpty()) {
        m_HostName = QStringLiteral("远端主机");
    }

    updateMountSnapshotPath();
    emit hostChanged();
    emit remoteListingChanged();
    emit remoteSelectionChanged();
    emit companionStateChanged();

    if (!snapshot.found) {
        setRemoteState(
            QStringLiteral("offline"),
            false,
            QStringLiteral("未找到目标主机"),
            QStringLiteral("未能获取该主机的连接信息，请返回主界面刷新设备列表后重试。"));
        return;
    }

    if (!snapshot.online) {
        setRemoteState(
            QStringLiteral("offline"),
            false,
            QStringLiteral("远端主机当前离线"),
            QStringLiteral("目标主机目前离线或不可达。请先通过远程开机或确认主机已运行 Sunshine 后点击「重新检测」。"));
        return;
    }

    if (!snapshot.paired) {
        setRemoteState(
            QStringLiteral("unpaired"),
            false,
            QStringLiteral("远端主机尚未配对"),
            QStringLiteral("文件映射基于 mTLS 双向认证，请先在主界面完成与该主机的配对后再打开文件传输。"));
        return;
    }

    m_ActiveComputer = snapshot.computer;
    if (m_ActiveComputer.uuid.isEmpty()) {
        m_ActiveComputer.uuid = m_HostUuid;
    }
    if (m_ActiveComputer.name.isEmpty()) {
        m_ActiveComputer.name = m_HostName;
    }
    m_HasActiveComputer = true;
    m_ActiveComputerPaired = true;

    // Launch read-only 48020 browse and upload companion probe concurrently on separate workers.
    startRemoteConnect(nextGen, m_ActiveComputer);
    startCompanionProbe(nextGen, m_ActiveComputer, m_AutoProbeOptions);
}

void FileTransferController::retryRemoteConnection()
{
    if (m_HostUuid.isEmpty()) {
        return;
    }
    openForHost(m_HostUuid, m_HostName);
}

void FileTransferController::startRemoteConnect(quint64 generation, const NvComputer& computer)
{
    setRemoteState(
        QStringLiteral("connecting"),
        true,
        QStringLiteral("正在连接远端文件共享…"),
        QStringLiteral("正在通过加密通道探测 %1 的文件映射能力并列出共享目录。").arg(m_HostName));

    BrowseWorker::Job job;
    job.kind = BrowseWorker::JobKind::Connect;
    job.generation = generation;
    job.computer = computer;
    job.timeoutMs = m_TimeoutMs;
    m_BrowseWorker->enqueue(std::move(job));
}

void FileTransferController::startRemoteList(quint64 generation,
                                             const QString& mappingId,
                                             const QString& path,
                                             bool pushHistory,
                                             bool postUploadRefresh,
                                             const QStringList& associatedTransferIds,
                                             bool postMkdirRefresh,
                                             const QString& createdRemotePath)
{
    m_RemoteBusy = true;
    emit remoteStateChanged();

    BrowseWorker::Job job;
    job.kind = BrowseWorker::JobKind::List;
    job.generation = generation;
    job.mappingId = mappingId;
    job.path = normalizeRemotePath(path);
    job.pushHistory = pushHistory;
    job.timeoutMs = m_TimeoutMs;
    job.postUploadRefresh = postUploadRefresh;
    job.associatedTransferIds = associatedTransferIds;
    job.postMkdirRefresh = postMkdirRefresh;
    job.createdRemotePath = createdRemotePath;
    m_BrowseWorker->enqueue(std::move(job));
}

void FileTransferController::resetCompanionStateForHost(const QString& hostUuid)
{
    m_CompanionProbeSeq.fetch_add(1);
    m_CompanionProbeState = CompanionProbeState::Idle;
    m_CompanionProbeTitle.clear();
    m_CompanionProbeMessage.clear();
    m_WritableMappingIds.clear();
    m_CompanionMaxChunkBytes = UploadCompanion::kDefaultMaxChunkBytes;
    m_CompanionMappingRevision.clear();
    m_CompanionSelectedHost.clear();
    m_CompanionSelectedPort = 0;

    if (m_CompanionSettings && !hostUuid.isEmpty()) {
        m_CompanionHostConfig = m_CompanionSettings->load(hostUuid);
    } else {
        m_CompanionHostConfig = UploadCompanion::CompanionHostConfig{};
    }
}

UploadCompanion::CompanionHostTarget FileTransferController::buildCompanionTarget(
    quint64 generation,
    const NvComputer& computer) const
{
    UploadCompanion::CompanionHostTarget target;
    target.hostUuid = !computer.uuid.isEmpty() ? computer.uuid : m_HostUuid;
    target.generation = generation;
    target.serverCert = computer.serverCert;
    target.port = m_CompanionHostConfig.port;
    target.wanPort = m_CompanionHostConfig.wanPort;

    auto addAddr = [&](const NvAddress& addr, bool isWan) {
        if (addr.isNull()) {
            return;
        }
        const QString host = addr.address().trimmed();
        if (host.isEmpty()) {
            return;
        }
        UploadCompanion::CompanionEndpointCandidate c;
        c.host = host;
        c.port = 0; // Inherit target.port / target.wanPort
        c.isWan = isWan;
        target.candidates.append(c);
    };

    const bool activeIsRemote = !computer.activeAddress.isNull() &&
                                !computer.remoteAddress.isNull() &&
                                computer.activeAddress.address().compare(computer.remoteAddress.address(), Qt::CaseInsensitive) == 0;

    // Preserve NvComputer candidate priority: pinned -> active -> local -> remote -> IPv6 -> manual
    addAddr(computer.pinnedAddress, false);
    addAddr(computer.activeAddress, activeIsRemote);
    addAddr(computer.localAddress, false);
    addAddr(computer.remoteAddress, true);
    addAddr(computer.ipv6Address, false);
    addAddr(computer.manualAddress, false);

    return target;
}

UploadCompanion::CompanionClientIdentity FileTransferController::resolveCompanionIdentity() const
{
    if (m_CompanionIdentityProvider) {
        return m_CompanionIdentityProvider();
    }
    return UploadCompanion::CompanionClientIdentity();
}

void FileTransferController::startCompanionProbe(quint64 generation,
                                                 const NvComputer& computer,
                                                 const UploadCompanion::ProbeOptions& options)
{
    if (!m_CompanionHostConfig.enabled) {
        m_CompanionProbeState = CompanionProbeState::NotDetected;
        m_CompanionProbeTitle = QStringLiteral("已禁用当前主机的上传伴侣探测");
        m_CompanionProbeMessage = QStringLiteral("未检测到被控端上传伴侣服务（当前主机已关闭自动探测），当前仅可浏览和下载（只读）。");
        m_WritableMappingIds.clear();
        m_CompanionSelectedHost.clear();
        m_CompanionSelectedPort = 0;
        refreshRemoteMappingRootWritability();
        emit companionStateChanged();
        return;
    }

    if (!m_UploadClientFactory) {
        m_CompanionProbeState = CompanionProbeState::NotDetected;
        m_CompanionProbeTitle = QStringLiteral("未检测到被控端上传伴侣服务");
        m_CompanionProbeMessage = QStringLiteral("未检测到被控端上传伴侣服务，当前仅可浏览和下载（只读）。");
        m_WritableMappingIds.clear();
        m_CompanionSelectedHost.clear();
        m_CompanionSelectedPort = 0;
        refreshRemoteMappingRootWritability();
        emit companionStateChanged();
        return;
    }

    const quint64 probeSeq = m_CompanionProbeSeq.fetch_add(1) + 1;
    m_CompanionProbeState = CompanionProbeState::Probing;
    m_CompanionProbeTitle = QStringLiteral("正在检测被控端上传伴侣…");
    m_CompanionProbeMessage = QStringLiteral("正在后台独立探测被控端上传伴侣（端口 %1），原只读浏览与下载不受影响。")
        .arg(m_CompanionHostConfig.port);
    m_WritableMappingIds.clear();
    m_CompanionSelectedHost.clear();
    m_CompanionSelectedPort = 0;
    refreshRemoteMappingRootWritability();
    emit companionStateChanged();

    CompanionProbeWorker::Job job;
    job.kind = CompanionProbeWorker::JobKind::Probe;
    job.generation = generation;
    job.probeSeq = probeSeq;
    job.target = buildCompanionTarget(generation, computer);
    job.identity = resolveCompanionIdentity();
    job.probeOptions = options;
    job.cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_CompanionProbeWorker->enqueue(std::move(job));
}

void FileTransferController::applyCompanionProbeResult(quint64 generation,
                                                       quint64 probeSeq,
                                                       const UploadCompanion::CapabilityResponse& response)
{
    if (generation != m_Generation.load() || probeSeq != m_CompanionProbeSeq.load()) {
        return;
    }

    using Kind = UploadCompanion::CompanionErrorKind;
    if (response.ok && response.isWritableProtocolCompatible) {
        m_CompanionProbeState = CompanionProbeState::Ready;
        m_CompanionProbeTitle.clear();
        m_CompanionProbeMessage.clear();
        m_WritableMappingIds = response.writableMappingIds;
        m_CompanionMaxChunkBytes = response.maxChunkBytes > 0
            ? response.maxChunkBytes
            : UploadCompanion::kDefaultMaxChunkBytes;
        m_CompanionMappingRevision = response.mappingRevision;
        m_CompanionSelectedHost = response.selectedHost;
        m_CompanionSelectedPort = response.selectedPort;
        refreshRemoteMappingRootWritability();
        emit companionStateChanged();
        return;
    }

    m_WritableMappingIds.clear();
    m_CompanionMappingRevision.clear();
    m_CompanionSelectedHost.clear();
    m_CompanionSelectedPort = 0;

    if (response.error.kind == Kind::Cancelled) {
        return;
    }

    if (response.error.kind == Kind::TlsPinMismatch) {
        m_CompanionProbeState = CompanionProbeState::AuthFailed;
        m_CompanionProbeTitle = QStringLiteral("上传伴侣证书指纹不匹配");
        m_CompanionProbeMessage = QStringLiteral(
            "上传伴侣身份校验失败：服务端证书与已配对主机指纹不匹配（请重新配对主机，切勿关闭证书校验），当前仅可浏览和下载（只读）。");
    } else if (response.error.kind == Kind::TlsHandshakeFailed) {
        m_CompanionProbeState = CompanionProbeState::AuthFailed;
        m_CompanionProbeTitle = QStringLiteral("上传伴侣 mTLS 认证未通过");
        m_CompanionProbeMessage = QStringLiteral(
            "上传伴侣 mTLS 双向认证握手失败：本机客户端证书未获被控端授权或不可信（请核对配对状态，切勿关闭校验），当前仅可浏览和下载（只读）。");
    } else if (response.error.kind == Kind::Forbidden) {
        m_CompanionProbeState = CompanionProbeState::AuthFailed;
        m_CompanionProbeTitle = QStringLiteral("上传伴侣拒绝客户端访问");
        m_CompanionProbeMessage = QStringLiteral(
            "被控端上传伴侣拒绝当前配对主体访问（HTTP 403），请确认本机在配对白名单内且已授权，当前仅可浏览和下载（只读）。");
    } else if (response.error.kind == Kind::ProtocolError &&
               (response.error.code == QLatin1String("incompatible_capability") ||
                !response.isWritableProtocolCompatible)) {
        m_CompanionProbeState = CompanionProbeState::VersionUnsupported;
        m_CompanionProbeTitle = QStringLiteral("上传伴侣版本不兼容");
        m_CompanionProbeMessage = QStringLiteral(
            "被控端上传伴侣协议版本不兼容或缺少核心写入特性，当前仅可浏览和下载（只读），请升级客户端或伴侣至匹配版本。");
    } else {
        // Timeout, connection refused, unreachable, etc. -> honest NotDetected (never assert host didn't install it)
        m_CompanionProbeState = CompanionProbeState::NotDetected;
        m_CompanionProbeTitle = QStringLiteral("未检测到被控端上传伴侣服务");
        if (response.error.kind == Kind::Timeout) {
            m_CompanionProbeMessage = QStringLiteral(
                "未检测到被控端上传伴侣服务（连接探测超时），当前仅可浏览和下载（只读）。如在公网/VPN 环境可点击「重新检测」或核对伴侣端口设置。");
        } else {
            m_CompanionProbeMessage = QStringLiteral(
                "未检测到被控端上传伴侣服务，当前仅可浏览和下载（只读）。");
        }
    }

    refreshRemoteMappingRootWritability();
    emit companionStateChanged();
}

void FileTransferController::retryCompanionProbe()
{
    if (!m_HasActiveComputer || !m_ActiveComputerPaired) {
        setNotice(QStringLiteral("warning"), QStringLiteral("请先连接已配对的远端主机后再检测上传伴侣。"));
        return;
    }
    // Only re-probe upload companion with 5s WAN retry budget; NEVER touch or refresh 48020 read-only browse.
    startCompanionProbe(m_Generation.load(), m_ActiveComputer, m_ManualProbeOptions);
}

bool FileTransferController::saveCompanionHostConfig(int port, int wanPort, bool enabled)
{
    if (!UploadCompanion::CompanionHostSettings::isValidPort(port)) {
        setNotice(QStringLiteral("warning"), QStringLiteral("伴侣端口无效，请输入 1–65535 之间的整数。"));
        return false;
    }
    if (wanPort != 0 && !UploadCompanion::CompanionHostSettings::isValidPort(wanPort)) {
        setNotice(QStringLiteral("warning"), QStringLiteral("外部/公网端口无效，留空（0）表示与默认端口相同，或输入 1–65535。"));
        return false;
    }

    UploadCompanion::CompanionHostConfig cfg;
    cfg.enabled = enabled;
    cfg.port = static_cast<quint16>(port);
    cfg.wanPort = static_cast<quint16>(wanPort);

    if (!m_HostUuid.isEmpty() && m_CompanionSettings) {
        if (!m_CompanionSettings->save(m_HostUuid, cfg)) {
            setNotice(QStringLiteral("error"), QStringLiteral("保存主机上传伴侣端口设置失败。"));
            return false;
        }
    }

    m_CompanionHostConfig = cfg;
    emit companionStateChanged();

    if (m_HasActiveComputer && m_ActiveComputerPaired) {
        if (cfg.enabled) {
            setNotice(QStringLiteral("info"),
                      QStringLiteral("已保存伴侣端口设置（端口 %1），正在重新检测被控端上传伴侣…").arg(cfg.port));
            retryCompanionProbe();
        } else {
            startCompanionProbe(m_Generation.load(), m_ActiveComputer, m_ManualProbeOptions);
            setNotice(QStringLiteral("info"), QStringLiteral("已关闭当前主机的上传伴侣探测，保持只读浏览和下载。"));
        }
    }
    return true;
}

void FileTransferController::refreshRemoteMappingRootWritability()
{
    if (!m_RemoteCurrentMappingId.isEmpty() || m_RemoteEntries.isEmpty()) {
        return;
    }
    bool changed = false;
    for (int i = 0; i < m_RemoteEntries.size(); ++i) {
        QVariantMap item = m_RemoteEntries.at(i).toMap();
        if (!item.value(QStringLiteral("isMappingRoot")).toBool()) {
            continue;
        }
        const QString mapId = item.value(QStringLiteral("mappingId")).toString();
        const bool writable = isMappingWritable(mapId);
        if (item.value(QStringLiteral("isWritable")).toBool() != writable) {
            item.insert(QStringLiteral("isWritable"), writable);
            item.insert(QStringLiteral("typeText"), writable ? QStringLiteral("可写共享") : QStringLiteral("共享目录"));
            m_RemoteEntries[i] = item;
            changed = true;
        }
    }
    if (changed) {
        emit remoteListingChanged();
    }
}

QString FileTransferController::mappingDisplayName(const QString& mappingId) const
{
    for (const FileMapping::RemoteMapping& m : m_RemoteMappings) {
        if (m.id == mappingId) {
            return m.displayName.isEmpty() ? m.id : m.displayName;
        }
    }
    return mappingId;
}

void FileTransferController::applyRemoteMappingRoots()
{
    m_RemoteCurrentMappingId.clear();
    m_RemoteCurrentMappingName.clear();
    m_RemoteCurrentPath.clear();
    m_RemoteDisplayPath = QStringLiteral("远端共享根目录");
    m_RemoteEntryRecords.clear();
    m_RemoteEntries.clear();
    m_SelectedRemoteKeys.clear();

    for (const FileMapping::RemoteMapping& m : m_RemoteMappings) {
        const QString display = m.displayName.isEmpty() ? m.id : m.displayName;
        RemoteEntryRecord rec;
        rec.entryKey = entryKeyFor(m.id, QString());
        rec.mappingId = m.id;
        rec.path = QString();
        rec.name = display;
        rec.isDirectory = true;
        rec.isMappingRoot = true;
        rec.size = 0;
        rec.mode = m.mode.isEmpty() ? QStringLiteral("read-only") : m.mode;
        m_RemoteEntryRecords.append(rec);

        const bool writable = isMappingWritable(m.id);
        QVariantMap item;
        item.insert(QStringLiteral("entryKey"), rec.entryKey);
        item.insert(QStringLiteral("mappingId"), rec.mappingId);
        item.insert(QStringLiteral("path"), rec.path);
        item.insert(QStringLiteral("name"), rec.name);
        item.insert(QStringLiteral("isDirectory"), true);
        item.insert(QStringLiteral("isMappingRoot"), true);
        item.insert(QStringLiteral("isWritable"), writable);
        item.insert(QStringLiteral("size"), static_cast<qint64>(0));
        item.insert(QStringLiteral("sizeText"), QStringLiteral("--"));
        item.insert(QStringLiteral("modifiedText"), QStringLiteral("--"));
        item.insert(QStringLiteral("typeText"), writable ? QStringLiteral("可写共享") : QStringLiteral("共享目录"));
        item.insert(QStringLiteral("mode"), rec.mode);
        m_RemoteEntries.append(item);
    }

    rebuildRemotePathOptions();
    emit remoteListingChanged();
    emit remoteSelectionChanged();
    emit companionStateChanged();
}

void FileTransferController::applyRemoteDirectoryEntries(const QString& mappingId,
                                                         const QString& path,
                                                         const QList<FileMapping::RemoteEntry>& entries)
{
    const QString normPath = normalizeRemotePath(path);
    m_RemoteCurrentMappingId = mappingId;
    m_RemoteCurrentMappingName = mappingDisplayName(mappingId);
    m_RemoteCurrentPath = normPath;
    m_RemoteDisplayPath = normPath.isEmpty()
        ? m_RemoteCurrentMappingName
        : (m_RemoteCurrentMappingName + QStringLiteral(" / ") + normPath);

    QList<FileMapping::RemoteEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(), [](const FileMapping::RemoteEntry& a, const FileMapping::RemoteEntry& b) {
        if (a.directory != b.directory) {
            return a.directory > b.directory;
        }
        return a.displayName.compare(b.displayName, Qt::CaseInsensitive) < 0;
    });

    m_RemoteEntryRecords.clear();
    m_RemoteEntries.clear();
    m_SelectedRemoteKeys.clear();

    for (const FileMapping::RemoteEntry& entry : sorted) {
        const QString name = !entry.displayName.isEmpty()
            ? entry.displayName
            : QFileInfo(entry.path).fileName();
        const QString entryPath = !entry.path.isEmpty()
            ? normalizeRemotePath(entry.path)
            : joinRemotePath(normPath, name);

        RemoteEntryRecord rec;
        rec.entryKey = entryKeyFor(mappingId, entryPath);
        rec.mappingId = mappingId;
        rec.path = entryPath;
        rec.name = name;
        rec.isDirectory = entry.directory;
        rec.isMappingRoot = false;
        rec.size = entry.size;
        rec.modifiedAt = entry.modifiedAt;
        rec.mode = QStringLiteral("read-only");
        m_RemoteEntryRecords.append(rec);

        QVariantMap item;
        item.insert(QStringLiteral("entryKey"), rec.entryKey);
        item.insert(QStringLiteral("mappingId"), rec.mappingId);
        item.insert(QStringLiteral("path"), rec.path);
        item.insert(QStringLiteral("name"), rec.name);
        item.insert(QStringLiteral("isDirectory"), rec.isDirectory);
        item.insert(QStringLiteral("isMappingRoot"), false);
        item.insert(QStringLiteral("size"), static_cast<qint64>(rec.size));
        item.insert(QStringLiteral("sizeText"), rec.isDirectory ? QStringLiteral("--") : formatByteSize(static_cast<qint64>(rec.size)));
        item.insert(QStringLiteral("modifiedText"), formatDateTime(rec.modifiedAt));
        item.insert(QStringLiteral("typeText"), fileTypeLabel(rec.name, rec.isDirectory, false));
        item.insert(QStringLiteral("mode"), rec.mode);
        m_RemoteEntries.append(item);
    }

    rebuildRemotePathOptions();
    emit remoteListingChanged();
    emit remoteSelectionChanged();
    emit companionStateChanged();
}

void FileTransferController::rebuildRemotePathOptions()
{
    m_RemotePathOptions.clear();

    QVariantMap rootOpt;
    rootOpt.insert(QStringLiteral("label"), QStringLiteral("远端共享根目录"));
    rootOpt.insert(QStringLiteral("mappingId"), QString());
    rootOpt.insert(QStringLiteral("path"), QString());
    m_RemotePathOptions.append(rootOpt);

    for (const FileMapping::RemoteMapping& m : m_RemoteMappings) {
        QVariantMap opt;
        const QString display = m.displayName.isEmpty() ? m.id : m.displayName;
        opt.insert(QStringLiteral("label"), display);
        opt.insert(QStringLiteral("mappingId"), m.id);
        opt.insert(QStringLiteral("path"), QString());
        m_RemotePathOptions.append(opt);
    }

    if (!m_RemoteCurrentMappingId.isEmpty() && !m_RemoteCurrentPath.isEmpty()) {
        const QStringList segments = m_RemoteCurrentPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        QString accum;
        for (const QString& seg : segments) {
            accum = accum.isEmpty() ? seg : (accum + QLatin1Char('/') + seg);
            QVariantMap opt;
            opt.insert(QStringLiteral("label"), m_RemoteCurrentMappingName + QStringLiteral(" / ") + accum);
            opt.insert(QStringLiteral("mappingId"), m_RemoteCurrentMappingId);
            opt.insert(QStringLiteral("path"), accum);
            m_RemotePathOptions.append(opt);
        }
    }
}

void FileTransferController::listRemote(const QString& mappingId, const QString& path)
{
    if (!remoteReady()) {
        return;
    }

    const QString trimmedMapping = mappingId.trimmed();
    const QString normPath = normalizeRemotePath(path);
    if (trimmedMapping.isEmpty()) {
        if (!m_RemoteCurrentMappingId.isEmpty()) {
            m_RemoteHistory.append({ m_RemoteCurrentMappingId, m_RemoteCurrentPath });
        }
        applyRemoteMappingRoots();
        return;
    }

    startRemoteList(m_Generation.load(), trimmedMapping, normPath, true);
}

void FileTransferController::openRemoteEntry(const QString& entryKey)
{
    const RemoteEntryRecord* rec = findRemoteEntry(entryKey);
    if (!rec || !rec->isDirectory) {
        return;
    }
    listRemote(rec->mappingId, rec->path);
}

void FileTransferController::goRemoteBack()
{
    if (!remoteReady() || m_RemoteHistory.isEmpty()) {
        return;
    }
    const RemoteLocation prev = m_RemoteHistory.takeLast();
    if (prev.mappingId.isEmpty()) {
        applyRemoteMappingRoots();
    } else {
        startRemoteList(m_Generation.load(), prev.mappingId, prev.path, false);
    }
}

void FileTransferController::goRemoteUp()
{
    if (!remoteReady() || m_RemoteCurrentMappingId.isEmpty()) {
        return;
    }
    if (m_RemoteCurrentPath.isEmpty()) {
        m_RemoteHistory.append({ m_RemoteCurrentMappingId, m_RemoteCurrentPath });
        applyRemoteMappingRoots();
        return;
    }
    const QString parent = parentRemotePath(m_RemoteCurrentPath);
    startRemoteList(m_Generation.load(), m_RemoteCurrentMappingId, parent, true);
}

void FileTransferController::refreshRemote()
{
    if (!remoteReady()) {
        retryRemoteConnection();
        return;
    }
    if (m_RemoteCurrentMappingId.isEmpty()) {
        retryRemoteConnection();
        return;
    }
    startRemoteList(m_Generation.load(), m_RemoteCurrentMappingId, m_RemoteCurrentPath, false);
}

void FileTransferController::navigateRemotePathOption(int index)
{
    if (index < 0 || index >= m_RemotePathOptions.size()) {
        return;
    }
    const QVariantMap opt = m_RemotePathOptions.at(index).toMap();
    listRemote(opt.value(QStringLiteral("mappingId")).toString(),
               opt.value(QStringLiteral("path")).toString());
}

void FileTransferController::toggleRemoteSelection(const QString& entryKey)
{
    if (entryKey.isEmpty() || !findRemoteEntry(entryKey)) {
        return;
    }
    if (m_SelectedRemoteKeys.contains(entryKey)) {
        m_SelectedRemoteKeys.removeAll(entryKey);
    } else {
        m_SelectedRemoteKeys.append(entryKey);
    }
    emit remoteSelectionChanged();
}

void FileTransferController::setRemoteSelection(const QStringList& entryKeys)
{
    QStringList valid;
    for (const QString& key : entryKeys) {
        if (findRemoteEntry(key) && !valid.contains(key)) {
            valid.append(key);
        }
    }
    if (m_SelectedRemoteKeys != valid) {
        m_SelectedRemoteKeys = valid;
        emit remoteSelectionChanged();
    }
}

void FileTransferController::selectAllRemote(bool selected)
{
    if (!selected) {
        clearRemoteSelection();
        return;
    }
    QStringList all;
    all.reserve(m_RemoteEntryRecords.size());
    for (const RemoteEntryRecord& rec : m_RemoteEntryRecords) {
        all.append(rec.entryKey);
    }
    if (m_SelectedRemoteKeys != all) {
        m_SelectedRemoteKeys = all;
        emit remoteSelectionChanged();
    }
}

void FileTransferController::clearRemoteSelection()
{
    if (!m_SelectedRemoteKeys.isEmpty()) {
        m_SelectedRemoteKeys.clear();
        emit remoteSelectionChanged();
    }
}

const FileTransferController::RemoteEntryRecord* FileTransferController::findRemoteEntry(const QString& entryKey) const
{
    for (const RemoteEntryRecord& rec : m_RemoteEntryRecords) {
        if (rec.entryKey == entryKey) {
            return &rec;
        }
    }
    return nullptr;
}

// ============================================================================
// Local file system browsing
// ============================================================================

void FileTransferController::navigateLocal(const QString& path)
{
    navigateLocalInternal(path, true);
}

void FileTransferController::navigateLocalInternal(const QString& path, bool pushHistory)
{
    const QString cleaned = path.trimmed().isEmpty()
        ? QString()
        : QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed()));

    if (!cleaned.isEmpty() && !QDir(cleaned).exists()) {
        setNotice(QStringLiteral("warning"), QStringLiteral("本机目录不存在：%1").arg(QDir::toNativeSeparators(cleaned)));
        return;
    }

    if (pushHistory && m_LocalCurrentPath != cleaned) {
        m_LocalHistory.append(m_LocalCurrentPath);
        if (m_LocalHistory.size() > 64) {
            m_LocalHistory.removeFirst();
        }
    }

    m_LocalCurrentPath = cleaned;
    m_LocalDisplayPath = m_LocalCurrentPath.isEmpty()
        ? QStringLiteral("此电脑")
        : QDir::toNativeSeparators(m_LocalCurrentPath);

    m_LocalEntries.clear();
    m_SelectedLocalPaths.clear();

    if (m_LocalCurrentPath.isEmpty()) {
        // "This PC" view: mounted volumes + common user folders
        QList<QStorageInfo> volumes = QStorageInfo::mountedVolumes();
        std::sort(volumes.begin(), volumes.end(), [](const QStorageInfo& a, const QStorageInfo& b) {
            return a.rootPath().compare(b.rootPath(), Qt::CaseInsensitive) < 0;
        });

        QSet<QString> seenRoots;
        for (const QStorageInfo& vol : volumes) {
            if (!vol.isValid() || !vol.isReady()) {
                continue;
            }
            const QString rootPath = QDir::cleanPath(vol.rootPath());
            if (rootPath.isEmpty() || seenRoots.contains(rootPath.toLower())) {
                continue;
            }
            seenRoots.insert(rootPath.toLower());

            QString letter = QDir::toNativeSeparators(rootPath);
            if (letter.endsWith(QLatin1Char('\\')) && letter.size() > 2) {
                letter.chop(1);
            }
            const QString volName = vol.displayName().trimmed();
            QString display;
            if (!volName.isEmpty() && volName.compare(rootPath, Qt::CaseInsensitive) != 0 &&
                volName.compare(letter, Qt::CaseInsensitive) != 0) {
                display = QStringLiteral("%1 (%2)").arg(volName, letter);
            } else {
                display = QStringLiteral("(%1)").arg(letter);
            }

            QVariantMap item;
            item.insert(QStringLiteral("path"), rootPath);
            item.insert(QStringLiteral("name"), display);
            item.insert(QStringLiteral("isDirectory"), true);
            item.insert(QStringLiteral("isDrive"), true);
            item.insert(QStringLiteral("isQuickFolder"), false);
            item.insert(QStringLiteral("kind"), QStringLiteral("drive"));
            item.insert(QStringLiteral("size"), static_cast<qint64>(0));
            item.insert(QStringLiteral("sizeText"), QStringLiteral("--"));
            item.insert(QStringLiteral("modifiedText"), QStringLiteral("--"));
            item.insert(QStringLiteral("typeText"), QStringLiteral("磁盘"));
            m_LocalEntries.append(item);
        }

        struct QuickFolderDef {
            QStandardPaths::StandardLocation loc;
            const char* label;
            const char* kind;
        };
        static const QuickFolderDef kQuickFolders[] = {
            { QStandardPaths::DocumentsLocation, "我的文档", "documents" },
            { QStandardPaths::DesktopLocation,   "桌面",     "desktop" },
            { QStandardPaths::DownloadLocation,  "下载",     "downloads" },
            { QStandardPaths::PicturesLocation,  "图片",     "pictures" },
        };

        for (const QuickFolderDef& qf : kQuickFolders) {
            const QString dirPath = QDir::cleanPath(QStandardPaths::writableLocation(qf.loc));
            const QFileInfo fi(dirPath);
            if (dirPath.isEmpty() || !fi.exists() || !fi.isDir()) {
                continue;
            }
            QVariantMap item;
            item.insert(QStringLiteral("path"), dirPath);
            item.insert(QStringLiteral("name"), QString::fromUtf8(qf.label));
            item.insert(QStringLiteral("isDirectory"), true);
            item.insert(QStringLiteral("isDrive"), false);
            item.insert(QStringLiteral("isQuickFolder"), true);
            item.insert(QStringLiteral("kind"), QString::fromUtf8(qf.kind));
            item.insert(QStringLiteral("size"), static_cast<qint64>(0));
            item.insert(QStringLiteral("sizeText"), QStringLiteral("--"));
            item.insert(QStringLiteral("modifiedText"), formatDateTime(fi.lastModified()));
            item.insert(QStringLiteral("typeText"), QStringLiteral("文件夹"));
            m_LocalEntries.append(item);
        }
    } else {
        const QDir dir(m_LocalCurrentPath);
        const QFileInfoList infos = dir.entryInfoList(
            QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
            QDir::DirsFirst | QDir::IgnoreCase | QDir::Name);
        for (const QFileInfo& fi : infos) {
            const bool isDir = fi.isDir();
            QVariantMap item;
            item.insert(QStringLiteral("path"), QDir::cleanPath(fi.absoluteFilePath()));
            item.insert(QStringLiteral("name"), fi.fileName());
            item.insert(QStringLiteral("isDirectory"), isDir);
            item.insert(QStringLiteral("isDrive"), false);
            item.insert(QStringLiteral("isQuickFolder"), false);
            item.insert(QStringLiteral("kind"), isDir ? QStringLiteral("folder") : QStringLiteral("file"));
            item.insert(QStringLiteral("size"), isDir ? static_cast<qint64>(0) : fi.size());
            item.insert(QStringLiteral("sizeText"), isDir ? QStringLiteral("--") : formatByteSize(fi.size()));
            item.insert(QStringLiteral("modifiedText"), formatDateTime(fi.lastModified()));
            item.insert(QStringLiteral("typeText"), fileTypeLabel(fi.fileName(), isDir, false));
            m_LocalEntries.append(item);
        }
    }

    rebuildLocalPathOptions();
    emit localListingChanged();
    emit localSelectionChanged();
    emit companionStateChanged();
}

void FileTransferController::rebuildLocalPathOptions()
{
    m_LocalPathOptions.clear();
    QSet<QString> seen;

    auto addOption = [&](const QString& label, const QString& path) {
        const QString key = path.toLower();
        if (seen.contains(key)) {
            return;
        }
        seen.insert(key);
        QVariantMap opt;
        opt.insert(QStringLiteral("label"), label);
        opt.insert(QStringLiteral("path"), path);
        m_LocalPathOptions.append(opt);
    };

    addOption(QStringLiteral("此电脑"), QString());

    const QString desktop = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
    if (!desktop.isEmpty() && QDir(desktop).exists()) {
        addOption(QStringLiteral("桌面"), desktop);
    }
    const QString documents = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    if (!documents.isEmpty() && QDir(documents).exists()) {
        addOption(QStringLiteral("我的文档"), documents);
    }
    const QString downloads = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    if (!downloads.isEmpty() && QDir(downloads).exists()) {
        addOption(QStringLiteral("下载"), downloads);
    }
    const QString pictures = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    if (!pictures.isEmpty() && QDir(pictures).exists()) {
        addOption(QStringLiteral("图片"), pictures);
    }

    for (const QStorageInfo& vol : QStorageInfo::mountedVolumes()) {
        if (!vol.isValid() || !vol.isReady()) {
            continue;
        }
        const QString rootPath = QDir::cleanPath(vol.rootPath());
        if (!rootPath.isEmpty()) {
            addOption(QDir::toNativeSeparators(rootPath), rootPath);
        }
    }

    if (!m_LocalCurrentPath.isEmpty()) {
        addOption(QDir::toNativeSeparators(m_LocalCurrentPath), m_LocalCurrentPath);
    }
}

void FileTransferController::openLocalEntry(const QString& path)
{
    const QFileInfo fi(path);
    if (fi.exists() && fi.isDir()) {
        navigateLocal(fi.absoluteFilePath());
    }
}

void FileTransferController::goLocalBack()
{
    if (m_LocalHistory.isEmpty()) {
        return;
    }
    const QString prev = m_LocalHistory.takeLast();
    navigateLocalInternal(prev, false);
}

void FileTransferController::goLocalUp()
{
    if (m_LocalCurrentPath.isEmpty()) {
        return;
    }
    QDir dir(m_LocalCurrentPath);
    if (!dir.cdUp() || QDir::cleanPath(dir.absolutePath()).compare(m_LocalCurrentPath, Qt::CaseInsensitive) == 0) {
        navigateLocalInternal(QString(), true);
        return;
    }
    navigateLocalInternal(dir.absolutePath(), true);
}

void FileTransferController::refreshLocal()
{
    navigateLocalInternal(m_LocalCurrentPath, false);
}

void FileTransferController::navigateLocalPathOption(int index)
{
    if (index < 0 || index >= m_LocalPathOptions.size()) {
        return;
    }
    const QVariantMap opt = m_LocalPathOptions.at(index).toMap();
    navigateLocal(opt.value(QStringLiteral("path")).toString());
}

bool FileTransferController::createLocalFolder(const QString& folderName)
{
    if (m_LocalCurrentPath.isEmpty()) {
        setNotice(QStringLiteral("warning"), QStringLiteral("请先进入一个本机磁盘或文件夹后再新建文件夹。"));
        return false;
    }
    const QString trimmed = folderName.trimmed();
    if (trimmed.isEmpty()) {
        setNotice(QStringLiteral("warning"), QStringLiteral("文件夹名称不能为空。"));
        return false;
    }
    const QString safe = FileMapping::safeFileName(trimmed, QString(), 120);
    if (safe.isEmpty() || safe != trimmed) {
        setNotice(QStringLiteral("warning"), QStringLiteral("文件夹名称包含非法字符（如 \\ / : * ? \" < > |）。"));
        return false;
    }
    QDir dir(m_LocalCurrentPath);
    if (dir.exists(safe)) {
        setNotice(QStringLiteral("warning"), QStringLiteral("同名文件夹已存在：%1").arg(safe));
        return false;
    }
    if (!dir.mkdir(safe)) {
        setNotice(QStringLiteral("error"), QStringLiteral("创建文件夹失败，请检查该目录写入权限。"));
        return false;
    }
    refreshLocal();
    setNotice(QStringLiteral("success"), QStringLiteral("已新建本地文件夹：%1").arg(safe));
    return true;
}

bool FileTransferController::openInLocalExplorer(const QString& path)
{
    QString target = path.trimmed().isEmpty() ? m_LocalCurrentPath : path.trimmed();
    if (target.isEmpty()) {
        target = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    }
    if (target.isEmpty()) {
        target = QDir::homePath();
    }
    const QFileInfo fi(target);
    const QString dirToOpen = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (dirToOpen.isEmpty() || !QDir(dirToOpen).exists()) {
        setNotice(QStringLiteral("warning"), QStringLiteral("本地目录不存在，无法在资源管理器中打开。"));
        return false;
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(dirToOpen));
}

void FileTransferController::toggleLocalSelection(const QString& path)
{
    if (path.isEmpty()) {
        return;
    }
    if (m_SelectedLocalPaths.contains(path)) {
        m_SelectedLocalPaths.removeAll(path);
    } else {
        m_SelectedLocalPaths.append(path);
    }
    emit localSelectionChanged();
    emit companionStateChanged();
}

void FileTransferController::selectAllLocal(bool selected)
{
    if (!selected) {
        clearLocalSelection();
        return;
    }
    QStringList all;
    for (const QVariant& v : m_LocalEntries) {
        const QVariantMap m = v.toMap();
        if (!m.value(QStringLiteral("isDrive")).toBool()) {
            all.append(m.value(QStringLiteral("path")).toString());
        }
    }
    if (m_SelectedLocalPaths != all) {
        m_SelectedLocalPaths = all;
        emit localSelectionChanged();
        emit companionStateChanged();
    }
}

void FileTransferController::clearLocalSelection()
{
    if (!m_SelectedLocalPaths.isEmpty()) {
        m_SelectedLocalPaths.clear();
        emit localSelectionChanged();
        emit companionStateChanged();
    }
}

// ============================================================================
// Download queue (Remote -> Local)
// ============================================================================

bool FileTransferController::downloadSelectedToCurrentLocal()
{
    if (m_SelectedRemoteKeys.isEmpty()) {
        setNotice(QStringLiteral("warning"), QStringLiteral("请先在右侧勾选要下载的远端文件或文件夹。"));
        return false;
    }

    QString destDir = m_LocalCurrentPath;
    if (destDir.isEmpty()) {
        destDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (destDir.isEmpty()) {
            destDir = QDir::homePath();
        }
    }

    const QStringList keys = m_SelectedRemoteKeys;
    const bool ok = downloadEntriesTo(keys, destDir);
    if (ok) {
        clearRemoteSelection();
        if (m_LocalCurrentPath.isEmpty()) {
            setNotice(QStringLiteral("info"),
                      QStringLiteral("当前左侧位于「此电脑」视图，已自动将下载目标设为系统下载目录：%1")
                          .arg(QDir::toNativeSeparators(destDir)));
        }
    }
    return ok;
}

bool FileTransferController::downloadEntriesTo(const QStringList& entryKeys, const QString& targetDir)
{
    if (!remoteReady() || !m_HasActiveComputer) {
        setNotice(QStringLiteral("warning"), QStringLiteral("远端文件映射尚未连接，请先完成连接后再下载。"));
        return false;
    }

    const QString cleanedTarget = QDir::cleanPath(QDir::fromNativeSeparators(targetDir.trimmed()));
    if (cleanedTarget.isEmpty()) {
        setNotice(QStringLiteral("warning"), QStringLiteral("请选择有效的本地目标目录。"));
        return false;
    }
    if (!QDir(cleanedTarget).exists() && !QDir().mkpath(cleanedTarget)) {
        setNotice(QStringLiteral("error"), QStringLiteral("无法访问或创建本地目标目录：%1").arg(QDir::toNativeSeparators(cleanedTarget)));
        return false;
    }

    int queuedCount = 0;
    const quint64 gen = m_Generation.load();

    for (const QString& key : entryKeys) {
        const RemoteEntryRecord* rec = findRemoteEntry(key);
        if (!rec) {
            continue;
        }

        const QString transferId = QStringLiteral("dl-%1").arg(m_NextTransferSeq++);
        const QString mapName = mappingDisplayName(rec->mappingId);
        const QString srcDisplay = rec->path.isEmpty()
            ? mapName
            : (mapName + QLatin1Char('/') + rec->path);

        TransferRecord tr;
        tr.id = transferId;
        tr.generation = gen;
        tr.computer = m_ActiveComputer;
        tr.mappingId = rec->mappingId;
        tr.mappingName = mapName;
        tr.remotePath = rec->path;
        tr.name = rec->name;
        tr.isDirectory = rec->isDirectory;
        tr.knownSize = rec->size;
        tr.targetDir = cleanedTarget;
        tr.sourcePath = srcDisplay;
        tr.destinationDir = QDir::toNativeSeparators(cleanedTarget);
        tr.destinationPath = QDir::toNativeSeparators(QDir(cleanedTarget).filePath(rec->name));
        tr.status = QStringLiteral("queued");
        tr.bytesTransferred = 0;
        tr.totalBytes = static_cast<qint64>(rec->size);
        tr.filesCompleted = 0;
        tr.filesTotal = rec->isDirectory ? 0 : 1;
        tr.cancelFlag = std::make_shared<std::atomic_bool>(false);

        DownloadWorker::Job job;
        job.id = tr.id;
        job.generation = tr.generation;
        job.computer = tr.computer;
        job.mappingId = tr.mappingId;
        job.remotePath = tr.remotePath;
        job.name = tr.name;
        job.isDirectory = tr.isDirectory;
        job.knownSize = tr.knownSize;
        job.targetDir = tr.targetDir;
        job.timeoutMs = m_TimeoutMs;
        job.cancelFlag = tr.cancelFlag;

        m_Transfers.prepend(std::move(tr));
        m_DownloadWorker->enqueue(std::move(job));
        ++queuedCount;
    }

    if (queuedCount == 0) {
        setNotice(QStringLiteral("warning"), QStringLiteral("未找到可下载的远端项目。"));
        return false;
    }

    emit transfersChanged();
    setNotice(QStringLiteral("info"),
              QStringLiteral("已添加 %1 项到下载队列（目标：%2）。")
                  .arg(queuedCount)
                  .arg(QDir::toNativeSeparators(cleanedTarget)));
    return true;
}

void FileTransferController::cancelTransfer(const QString& transferId)
{
    bool changed = false;
    for (auto& rec : m_Transfers) {
        if (rec.id == transferId) {
            if (rec.status == QStringLiteral("queued") ||
                rec.status == QStringLiteral("downloading") ||
                rec.status == QStringLiteral("uploading")) {
                rec.cancelRequested = true;
                if (rec.cancelFlag) {
                    rec.cancelFlag->store(true, std::memory_order_release);
                }
                if (rec.direction == QLatin1String("upload")) {
                    m_UploadEngine.cancelTask(rec.id);
                }
                rec.status = QStringLiteral("cancelling");
                changed = true;
            }
            break;
        }
    }
    if (changed) {
        emit transfersChanged();
    }
}

void FileTransferController::cancelAllTransfers()
{
    bool changed = false;
    bool hasUploadCancel = false;
    for (auto& rec : m_Transfers) {
        if (rec.status == QStringLiteral("queued") ||
            rec.status == QStringLiteral("downloading") ||
            rec.status == QStringLiteral("uploading")) {
            rec.cancelRequested = true;
            if (rec.cancelFlag) {
                rec.cancelFlag->store(true, std::memory_order_release);
            }
            if (rec.direction == QLatin1String("upload")) {
                hasUploadCancel = true;
            }
            rec.status = QStringLiteral("cancelling");
            changed = true;
        }
    }
    if (hasUploadCancel) {
        m_UploadEngine.cancelAll();
    }
    if (changed) {
        emit transfersChanged();
    }
}

void FileTransferController::clearFinishedTransfers()
{
    const int before = m_Transfers.size();
    m_Transfers.erase(
        std::remove_if(m_Transfers.begin(), m_Transfers.end(), [](const TransferRecord& rec) {
            return rec.status == QStringLiteral("completed") ||
                   rec.status == QStringLiteral("cancelled") ||
                   rec.status == QStringLiteral("failed") ||
                   rec.status == QStringLiteral("pending_verify") ||
                   rec.status == QStringLiteral("skipped");
        }),
        m_Transfers.end());
    if (m_Transfers.size() != before) {
        emit transfersChanged();
    }
}

bool FileTransferController::openTransferDestination(const QString& transferId)
{
    for (const TransferRecord& rec : m_Transfers) {
        if (rec.id == transferId) {
            if (rec.direction == QLatin1String("upload")) {
                if (remoteReady() && !rec.mappingId.isEmpty()) {
                    listRemote(rec.mappingId, rec.remoteParentPath);
                    return true;
                }
                return false;
            }
            const QString target = !rec.destinationDir.isEmpty() ? rec.destinationDir : rec.targetDir;
            return openInLocalExplorer(target);
        }
    }
    return false;
}

void FileTransferController::updateTransferProgressOnUi(const QString& transferId,
                                                        const QString& status,
                                                        const QString& errorMessage,
                                                        qint64 bytesTransferred,
                                                        qint64 totalBytes,
                                                        int filesCompleted,
                                                        int filesTotal,
                                                        const QString& destinationPath,
                                                        const QString& destinationDir)
{
    bool found = false;
    QString completedTargetDir;
    for (auto& rec : m_Transfers) {
        if (rec.id != transferId) {
            continue;
        }
        found = true;
        // Ignore stale in-flight progress updates arriving after cancellation was requested
        if (rec.cancelRequested && status == QStringLiteral("downloading")) {
            return;
        }
        rec.status = status;
        rec.errorMessage = errorMessage;
        rec.bytesTransferred = bytesTransferred;
        rec.totalBytes = totalBytes;
        rec.filesCompleted = filesCompleted;
        rec.filesTotal = filesTotal;
        if (!destinationPath.isEmpty()) {
            rec.destinationPath = destinationPath;
            rec.actualTargetName = QFileInfo(destinationPath).fileName();
        }
        if (!destinationDir.isEmpty()) {
            rec.destinationDir = destinationDir;
        }
        if (status == QStringLiteral("completed")) {
            completedTargetDir = rec.targetDir;
        }
        break;
    }

    if (!found) {
        return;
    }

    emit transfersChanged();

    if (!completedTargetDir.isEmpty()) {
        notifyLocalRefreshIfNeeded(completedTargetDir);
    }
}

void FileTransferController::notifyLocalRefreshIfNeeded(const QString& affectedDir)
{
    if (m_LocalCurrentPath.isEmpty() || affectedDir.isEmpty()) {
        return;
    }
    const QString normCur = QDir::cleanPath(m_LocalCurrentPath);
    const QString normAff = QDir::cleanPath(affectedDir);
    if (normCur.compare(normAff, Qt::CaseInsensitive) == 0) {
        refreshLocal();
    }
}

QVariantList FileTransferController::transfers() const
{
    QVariantList out;
    out.reserve(m_Transfers.size());
    for (const TransferRecord& rec : m_Transfers) {
        double progress = 0.0;
        if (rec.status == QStringLiteral("completed")) {
            progress = 1.0;
        } else if (rec.totalBytes > 0) {
            progress = qBound(0.0, static_cast<double>(rec.bytesTransferred) / static_cast<double>(rec.totalBytes), 1.0);
        } else if (rec.filesTotal > 0) {
            progress = qBound(0.0, static_cast<double>(rec.filesCompleted) / static_cast<double>(rec.filesTotal), 1.0);
        }

        const bool isUpload = (rec.direction == QLatin1String("upload"));
        const bool active = rec.status == QStringLiteral("queued") ||
                            rec.status == QStringLiteral("downloading") ||
                            rec.status == QStringLiteral("uploading") ||
                            rec.status == QStringLiteral("cancelling");
        const bool completed = rec.status == QStringLiteral("completed");

        QVariantMap item;
        item.insert(QStringLiteral("id"), rec.id);
        item.insert(QStringLiteral("direction"), rec.direction);
        item.insert(QStringLiteral("directionLabel"), isUpload ? QStringLiteral("上传") : QStringLiteral("下载"));
        item.insert(QStringLiteral("name"), rec.name);
        item.insert(QStringLiteral("actualTargetName"),
                    rec.actualTargetName.isEmpty() ? rec.name : rec.actualTargetName);
        item.insert(QStringLiteral("isDirectory"), rec.isDirectory);
        item.insert(QStringLiteral("status"), rec.status);
        item.insert(QStringLiteral("statusText"),
                    statusTextForTransfer(rec.direction, rec.status, progress,
                                          rec.errorMessage, rec.refreshPending, rec.skippedCount));
        item.insert(QStringLiteral("errorMessage"), rec.errorMessage);
        item.insert(QStringLiteral("skipSummary"), rec.skipSummary);
        item.insert(QStringLiteral("skippedCount"), rec.skippedCount);
        item.insert(QStringLiteral("refreshPending"), rec.refreshPending);
        item.insert(QStringLiteral("bytesTransferred"), rec.bytesTransferred);
        item.insert(QStringLiteral("totalBytes"), rec.totalBytes);
        item.insert(QStringLiteral("progress"), progress);
        item.insert(QStringLiteral("sizeText"),
                    rec.totalBytes > 0 || !rec.isDirectory
                        ? formatByteSize(rec.totalBytes > 0 ? rec.totalBytes : rec.bytesTransferred)
                        : QStringLiteral("%1 个项").arg(rec.filesTotal));
        item.insert(QStringLiteral("sourcePath"), rec.sourcePath);
        item.insert(QStringLiteral("destinationPath"), rec.destinationPath);
        item.insert(QStringLiteral("destinationDir"), rec.destinationDir);
        item.insert(QStringLiteral("remoteMappingId"), rec.mappingId);
        item.insert(QStringLiteral("remoteParentPath"), rec.remoteParentPath);
        item.insert(QStringLiteral("filesCompleted"), rec.filesCompleted);
        item.insert(QStringLiteral("filesTotal"), rec.filesTotal);
        item.insert(QStringLiteral("canCancel"), active);
        item.insert(QStringLiteral("canOpenDir"), !isUpload && completed && QDir(rec.targetDir).exists());
        out.append(item);
    }
    return out;
}

int FileTransferController::completedTransferCount() const
{
    int count = 0;
    for (const TransferRecord& rec : m_Transfers) {
        if (rec.status == QStringLiteral("completed")) {
            ++count;
        }
    }
    return count;
}

int FileTransferController::activeTransferCount() const
{
    int count = 0;
    for (const TransferRecord& rec : m_Transfers) {
        if (rec.status == QStringLiteral("queued") ||
            rec.status == QStringLiteral("downloading") ||
            rec.status == QStringLiteral("uploading") ||
            rec.status == QStringLiteral("cancelling")) {
            ++count;
        }
    }
    return count;
}

bool FileTransferController::hasFinishedTransfers() const
{
    for (const TransferRecord& rec : m_Transfers) {
        if (rec.status == QStringLiteral("completed") ||
            rec.status == QStringLiteral("cancelled") ||
            rec.status == QStringLiteral("failed") ||
            rec.status == QStringLiteral("pending_verify") ||
            rec.status == QStringLiteral("skipped")) {
            return true;
        }
    }
    return false;
}

// ============================================================================
// Bidirectional upload & remote mkdir (Local -> Remote via Upload Companion)
// ============================================================================

bool FileTransferController::createRemoteFolder(const QString& folderName, const QString& onConflict)
{
    if (!currentRemoteWritable()) {
        const QString reason = currentUploadBlockerReason();
        setNotice(QStringLiteral("warning"), reason);
        emit remoteFolderCreateFailed(reason);
        return false;
    }

    const QString trimmed = folderName.trimmed();
    QString validationReason;
    if (!UploadCompanion::Protocol::validateEntryName(trimmed, &validationReason)) {
        const QString reason = validationReason.isEmpty()
            ? QStringLiteral("远端文件夹名称不合法")
            : QStringLiteral("远端文件夹名称不合法：%1").arg(validationReason);
        setNotice(QStringLiteral("warning"), reason);
        emit remoteFolderCreateFailed(reason);
        return false;
    }

    QString policy = onConflict.trimmed().toLower();
    if (policy != QLatin1String("fail") && policy != QLatin1String("rename") && policy != QLatin1String("reuse")) {
        policy = QStringLiteral("rename");
    }

    const quint64 gen = m_Generation.load();
    const quint64 probeSeq = m_CompanionProbeSeq.load();

    CompanionProbeWorker::Job job;
    job.kind = CompanionProbeWorker::JobKind::Mkdir;
    job.generation = gen;
    job.probeSeq = probeSeq;
    job.target = buildCompanionTarget(gen, m_ActiveComputer);
    if (!m_CompanionSelectedHost.isEmpty()) {
        UploadCompanion::CompanionEndpointCandidate preferred;
        preferred.host = m_CompanionSelectedHost;
        preferred.port = m_CompanionSelectedPort;
        job.target.candidates.prepend(preferred);
    }
    job.identity = resolveCompanionIdentity();
    job.probeOptions = m_AutoProbeOptions;
    job.mkdirRequest.mappingId = m_RemoteCurrentMappingId;
    job.mkdirRequest.parentPath = m_RemoteCurrentPath;
    job.mkdirRequest.name = trimmed;
    job.mkdirRequest.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    job.mkdirRequest.onConflict = policy;
    job.controlTimeoutMs = qMax(UploadCompanion::kDefaultControlTimeoutMs, m_TimeoutMs);
    job.cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_CompanionProbeWorker->enqueue(std::move(job));
    return true;
}

bool FileTransferController::requestUploadSelected()
{
    const QString blocker = currentUploadBlockerReason();
    if (!blocker.isEmpty()) {
        setNotice(QStringLiteral("warning"), blocker);
        emit uploadRejected(blocker);
        return false;
    }

    const QStringList paths = m_SelectedLocalPaths;
    const bool ok = uploadLocalPaths(paths);
    if (ok) {
        clearLocalSelection();
    }
    return ok;
}

bool FileTransferController::uploadLocalPaths(const QStringList& localPaths)
{
    // Validate write eligibility independently of current local selection list.
    if (!currentRemoteWritable()) {
        QString reason = currentUploadBlockerReason();
        if (reason.isEmpty()) {
            reason = uploadUnsupportedMessage();
        }
        setNotice(QStringLiteral("warning"), reason);
        emit uploadRejected(reason);
        return false;
    }

    QStringList validPaths;
    for (const QString& rawPath : localPaths) {
        const QString cleaned = rawPath.trimmed();
        if (cleaned.isEmpty()) {
            continue;
        }
        const QFileInfo fi(cleaned);
        if (!fi.exists()) {
            continue;
        }
        validPaths.append(QDir::cleanPath(fi.absoluteFilePath()));
    }

    if (validPaths.isEmpty()) {
        const QString reason = QStringLiteral("未找到可发送的有效本机文件或文件夹。");
        setNotice(QStringLiteral("warning"), reason);
        emit uploadRejected(reason);
        return false;
    }

    const quint64 gen = m_Generation.load();
    const quint64 probeSeq = m_CompanionProbeSeq.load();
    const QString mappingId = m_RemoteCurrentMappingId;
    const QString mappingName = mappingDisplayName(mappingId);
    const QString remoteParentPath = normalizeRemotePath(m_RemoteCurrentPath);
    const quint32 chunkBytes = (m_MaxUploadChunkOverride > 0)
        ? m_MaxUploadChunkOverride
        : (m_CompanionMaxChunkBytes > 0 ? m_CompanionMaxChunkBytes : UploadCompanion::kDefaultMaxChunkBytes);

    UploadCompanion::CompanionHostTarget target = buildCompanionTarget(gen, m_ActiveComputer);
    if (!m_CompanionSelectedHost.isEmpty()) {
        UploadCompanion::CompanionEndpointCandidate preferred;
        preferred.host = m_CompanionSelectedHost;
        preferred.port = m_CompanionSelectedPort;
        target.candidates.prepend(preferred);
    }
    const UploadCompanion::CompanionClientIdentity identity = resolveCompanionIdentity();

    int queuedCount = 0;
    for (const QString& localPath : validPaths) {
        const QFileInfo fi(localPath);
        const bool isDir = fi.isDir();
        const QString itemName = fi.fileName().isEmpty() ? localPath : fi.fileName();
        const qint64 knownBytes = isDir ? 0 : qMax<qint64>(0, fi.size());
        const QString transferId = QStringLiteral("ul-%1").arg(m_NextTransferSeq++);
        const QString expectedRemoteRel = joinRemotePath(remoteParentPath, itemName);

        TransferRecord tr;
        tr.id = transferId;
        tr.direction = QStringLiteral("upload");
        tr.generation = gen;
        tr.computer = m_ActiveComputer;
        tr.mappingId = mappingId;
        tr.mappingName = mappingName;
        tr.remotePath = expectedRemoteRel;
        tr.remoteParentPath = remoteParentPath;
        tr.name = itemName;
        tr.actualTargetName = itemName;
        tr.isDirectory = isDir;
        tr.knownSize = static_cast<quint64>(knownBytes);
        tr.sourcePath = QDir::toNativeSeparators(localPath);
        tr.destinationPath = formatRemoteTargetDisplay(mappingName, expectedRemoteRel);
        tr.destinationDir = formatRemoteTargetDisplay(mappingName, remoteParentPath);
        tr.status = QStringLiteral("queued");
        tr.bytesTransferred = 0;
        tr.totalBytes = knownBytes;
        tr.filesCompleted = 0;
        tr.filesTotal = isDir ? 0 : 1;
        tr.cancelFlag = std::make_shared<std::atomic_bool>(false);

        UploadWorker::Job job;
        job.transferId = tr.id;
        job.generation = gen;
        job.probeSeq = probeSeq;
        job.target = target;
        job.identity = identity;
        job.cancelFlag = tr.cancelFlag;

        job.request.taskId = tr.id;
        job.request.generation = gen;
        job.request.mappingId = mappingId;
        job.request.remoteParentPath = remoteParentPath;
        job.request.mappingRevision = m_CompanionMappingRevision;
        job.request.localPaths = { localPath };
        job.request.maxChunkBytes = chunkBytes;
        job.request.conflictPolicy = QStringLiteral("rename");
        job.request.topDirConflictPolicy = QStringLiteral("rename");
        job.request.maxVerifyAttempts = m_MaxUploadVerifyAttempts;
        job.request.controlTimeoutMs = qMax(UploadCompanion::kDefaultControlTimeoutMs, m_TimeoutMs);
        job.request.chunkIdleTimeoutMs = qMax(UploadCompanion::kDefaultChunkIdleTimeoutMs, m_TimeoutMs);

        m_Transfers.prepend(std::move(tr));
        m_UploadWorker->enqueue(std::move(job));
        ++queuedCount;
    }

    emit transfersChanged();
    setNotice(QStringLiteral("info"),
              QStringLiteral("已添加 %1 项到上传队列（目标：%2）。")
                  .arg(queuedCount)
                  .arg(formatRemoteTargetDisplay(mappingName, remoteParentPath)));
    return true;
}

void FileTransferController::updateUploadProgressOnUi(const UploadCompanion::UploadProgressSnapshot& snapshot)
{
    // Strictly drop stale callbacks from previous host/generation
    if (snapshot.generation != m_Generation.load()) {
        return;
    }

    bool changed = false;
    for (auto& rec : m_Transfers) {
        if (rec.id != snapshot.taskId || rec.generation != snapshot.generation) {
            continue;
        }
        const QString mappedStatus = mapUploadItemStateToTransferStatus(snapshot.state);
        if (rec.cancelRequested && mappedStatus == QLatin1String("uploading")) {
            return;
        }
        // Only apply intermediate states here; terminal state is finalized authoritatively in finishUploadTaskOnUi.
        if (mappedStatus == QLatin1String("queued") || mappedStatus == QLatin1String("uploading")) {
            rec.status = mappedStatus;
        }
        rec.bytesTransferred = static_cast<qint64>(snapshot.bytesConfirmed);
        if (snapshot.totalBytes > 0 || rec.totalBytes == 0) {
            rec.totalBytes = static_cast<qint64>(snapshot.totalBytes);
        }
        rec.filesCompleted = snapshot.itemsCompleted;
        rec.filesTotal = snapshot.itemsTotal;
        if (!snapshot.lastCommittedRemotePath.isEmpty() && !rec.isDirectory) {
            rec.remotePath = snapshot.lastCommittedRemotePath;
            rec.actualTargetName = extractLeafName(snapshot.lastCommittedRemotePath);
            rec.destinationPath = formatRemoteTargetDisplay(rec.mappingName, snapshot.lastCommittedRemotePath);
        }
        changed = true;
        break;
    }

    if (changed) {
        emit transfersChanged();
    }
}

void FileTransferController::finishUploadTaskOnUi(const QString& transferId,
                                                  quint64 generation,
                                                  const QString& mappingId,
                                                  const QString& remoteParentPath,
                                                  const UploadCompanion::UploadTaskResult& result)
{
    // Strictly drop stale completion callbacks from previous host/generation
    if (generation != m_Generation.load()) {
        return;
    }

    bool found = false;
    bool shouldRefreshRemote = false;
    QStringList affectedParents = result.affectedRemoteParentDirs;
    QString finalNoticeKind;
    QString finalNoticeMsg;

    for (auto& rec : m_Transfers) {
        if (rec.id != transferId || rec.generation != generation) {
            continue;
        }
        found = true;

        rec.bytesTransferred = static_cast<qint64>(result.bytesConfirmed);
        if (result.totalBytes > 0 || rec.totalBytes == 0) {
            rec.totalBytes = static_cast<qint64>(result.totalBytes);
        }
        rec.filesCompleted = result.filesCommitted + result.directoriesCreated;
        rec.filesTotal = qMax(rec.filesCompleted, result.items.size());
        rec.skippedCount = result.skippedItems.size();
        if (!result.skippedItems.isEmpty()) {
            QStringList skipParts;
            for (int i = 0; i < qMin(3, result.skippedItems.size()); ++i) {
                const auto& sk = result.skippedItems.at(i);
                skipParts.append(QStringLiteral("%1（%2）").arg(sk.relativePath, sk.reason));
            }
            if (result.skippedItems.size() > 3) {
                skipParts.append(QStringLiteral("等共 %1 项").arg(result.skippedItems.size()));
            }
            rec.skipSummary = skipParts.join(QStringLiteral("；"));
        }

        // Capture authoritative server-assigned final target path/name
        QString actualRemoteRel;
        if (!rec.isDirectory) {
            for (const auto& sub : result.items) {
                if (sub.state == UploadCompanion::UploadItemState::Committed && !sub.remotePath.isEmpty()) {
                    actualRemoteRel = sub.remotePath;
                    break;
                }
            }
        } else {
            for (const auto& sub : result.items) {
                if (sub.kind == UploadCompanion::UploadItemKind::Directory &&
                    sub.state == UploadCompanion::UploadItemState::Committed &&
                    !sub.remotePath.isEmpty()) {
                    actualRemoteRel = sub.remotePath;
                    break;
                }
            }
        }
        if (!actualRemoteRel.isEmpty()) {
            rec.remotePath = actualRemoteRel;
            rec.actualTargetName = extractLeafName(actualRemoteRel);
            rec.destinationPath = formatRemoteTargetDisplay(rec.mappingName, actualRemoteRel);
        }

        using State = UploadCompanion::UploadItemState;
        if (result.finalState == State::Committed) {
            if (result.filesCommitted == 0 && result.directoriesCreated == 0 && !result.skippedItems.isEmpty()) {
                rec.status = QStringLiteral("skipped");
                rec.errorMessage = rec.skipSummary;
                finalNoticeKind = QStringLiteral("warning");
                finalNoticeMsg = QStringLiteral("已跳过 %1：%2").arg(rec.name, rec.skipSummary);
            } else {
                rec.status = QStringLiteral("completed");
                rec.errorMessage.clear();
                shouldRefreshRemote = (result.filesCommitted > 0 || result.directoriesCreated > 0);
                if (!rec.skipSummary.isEmpty()) {
                    finalNoticeKind = QStringLiteral("warning");
                    finalNoticeMsg = QStringLiteral("「%1」已上传至 %2，其中跳过 %3 项：%4")
                        .arg(rec.name, rec.destinationPath)
                        .arg(rec.skippedCount)
                        .arg(rec.skipSummary);
                } else if (rec.actualTargetName != rec.name) {
                    finalNoticeKind = QStringLiteral("success");
                    finalNoticeMsg = QStringLiteral("「%1」已上传（服务端存在同名项，实际保存为 %2）。")
                        .arg(rec.name, rec.actualTargetName);
                }
            }
        } else if (result.finalState == State::PendingVerify) {
            rec.status = QStringLiteral("pending_verify");
            rec.errorMessage = QStringLiteral("提交回执未确认，请刷新远端列表核实（不自动重传）");
            finalNoticeKind = QStringLiteral("warning");
            finalNoticeMsg = QStringLiteral("「%1」处于待核实状态：提交响应丢失且状态核验暂未返回终态，请刷新远端列表确认。").arg(rec.name);
        } else if (result.finalState == State::Cancelled) {
            rec.status = QStringLiteral("cancelled");
            rec.errorMessage.clear();
            if (result.filesCommitted > 0 || result.directoriesCreated > 0) {
                shouldRefreshRemote = true;
            }
        } else {
            rec.status = QStringLiteral("failed");
            rec.errorMessage = localizeCompanionError(result.error, QStringLiteral("上传"));
            if (result.filesCommitted > 0 || result.directoriesCreated > 0) {
                shouldRefreshRemote = true;
                rec.errorMessage = QStringLiteral("部分完成（已提交 %1 项，失败 %2 项）：%3")
                    .arg(result.filesCommitted + result.directoriesCreated)
                    .arg(result.itemsFailed)
                    .arg(rec.errorMessage);
            }
            finalNoticeKind = QStringLiteral("error");
            finalNoticeMsg = QStringLiteral("上传「%1」失败：%2").arg(rec.name, rec.errorMessage);
        }

        break;
    }

    if (!found) {
        return;
    }

    emit transfersChanged();

    if (!finalNoticeMsg.isEmpty()) {
        setNotice(finalNoticeKind, finalNoticeMsg);
    }

    if (shouldRefreshRemote) {
        const QString normParent = normalizeRemotePath(remoteParentPath);
        if (!affectedParents.contains(normParent)) {
            affectedParents.append(normParent);
        }
        schedulePostMutationRemoteRefresh(generation, mappingId, affectedParents, { transferId }, false);
    }
}

void FileTransferController::schedulePostMutationRemoteRefresh(quint64 generation,
                                                               const QString& mappingId,
                                                               const QStringList& affectedParentDirs,
                                                               const QStringList& associatedTransferIds,
                                                               bool isMkdir,
                                                               const QString& createdRemotePath)
{
    if (generation != m_Generation.load() || mappingId.isEmpty()) {
        return;
    }

    bool affectsCurrentView = false;
    for (const QString& rawParent : affectedParentDirs) {
        const QString normParent = normalizeRemotePath(rawParent);
        const QString dirKey = entryKeyFor(mappingId, normParent);
        if (remoteReady() &&
            m_RemoteCurrentMappingId == mappingId &&
            normalizeRemotePath(m_RemoteCurrentPath) == normParent) {
            affectsCurrentView = true;
        } else {
            m_InvalidatedRemoteDirs.insert(dirKey);
        }
    }

    if (affectsCurrentView) {
        startRemoteList(generation,
                        mappingId,
                        m_RemoteCurrentPath,
                        false,
                        !isMkdir,
                        associatedTransferIds,
                        isMkdir,
                        createdRemotePath);
    }
}

void FileTransferController::markTransfersRefreshPending(const QString& mappingId,
                                                         const QString& parentPath,
                                                         const QStringList& transferIds,
                                                         bool pending)
{
    const QString normParent = normalizeRemotePath(parentPath);
    bool changed = false;
    for (auto& rec : m_Transfers) {
        if (rec.direction != QLatin1String("upload") || rec.status != QLatin1String("completed")) {
            continue;
        }
        const bool matchById = !transferIds.isEmpty() && transferIds.contains(rec.id);
        const bool matchByDir = (rec.mappingId == mappingId &&
                                 normalizeRemotePath(rec.remoteParentPath) == normParent);
        if (pending ? matchById : (matchById || matchByDir)) {
            if (rec.refreshPending != pending) {
                rec.refreshPending = pending;
                changed = true;
            }
        }
    }
    if (changed) {
        emit transfersChanged();
    }
}
