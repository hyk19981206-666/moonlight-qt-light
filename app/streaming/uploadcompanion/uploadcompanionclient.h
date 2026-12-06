#pragma once

#include "companionhostsettings.h"

#include <QByteArray>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class QNetworkAccessManager;

namespace UploadCompanion {

inline constexpr int kProtocolVersion = 1;
inline constexpr const char* kApiBasePath = "/api/v1/companion";
inline constexpr int kDefaultProbeSingleAddressTimeoutMs = 800;
inline constexpr int kDefaultProbeTotalBudgetMs = 1500;
inline constexpr int kDefaultManualRetryProbeBudgetMs = 5000;
inline constexpr int kDefaultControlTimeoutMs = 10000;
inline constexpr int kDefaultChunkIdleTimeoutMs = 30000;
inline constexpr quint32 kDefaultMaxChunkBytes = 1024u * 1024u;
inline constexpr quint32 kMaxSafeChunkBytes = 16u * 1024u * 1024u;
inline constexpr qint64 kMaxJsonResponseBytes = 256 * 1024;
inline constexpr int kMaxRelativePathDepth = 64;

enum class CompanionErrorKind
{
    None = 0,
    Cancelled,
    Timeout,
    NetworkError,
    TlsPinMismatch,
    TlsHandshakeFailed,
    ProtocolError,
    BadRequest,          // 400
    Forbidden,           // 403
    NotFound,            // 404
    Conflict,            // 409
    Expired,             // 410
    PayloadTooLarge,     // 413
    IntegrityMismatch,   // 422
    RateLimited,         // 429
    ServiceUnavailable,  // 503
    InsufficientStorage, // 507
    LocalFileError,
    PendingVerify
};

QString errorKindToString(CompanionErrorKind kind);

struct CompanionError
{
    CompanionErrorKind kind = CompanionErrorKind::None;
    int httpStatus = 0;
    QString code;
    bool retryable = false;
    std::optional<quint64> nextOffset;
    QString state;
    QString finalPath;
    QString message;

    bool isOk() const { return kind == CompanionErrorKind::None; }
};

struct CompanionClientIdentity
{
    QSslCertificate clientCert;
    QSslKey clientKey;

    bool isValid() const
    {
        return !clientCert.isNull() && !clientKey.isNull();
    }

    static CompanionClientIdentity fromSslConfiguration(const QSslConfiguration& config)
    {
        CompanionClientIdentity id;
        id.clientCert = config.localCertificate();
        id.clientKey = config.privateKey();
        return id;
    }
};

struct CompanionEndpointCandidate
{
    QString host;
    quint16 port = 0; // 0 means inherit from CompanionHostTarget (port or wanPort)
    bool isWan = false;
};

struct CompanionHostTarget
{
    QString hostUuid;
    quint64 generation = 0;
    QSslCertificate serverCert;
    quint16 port = CompanionHostSettings::kDefaultPort;
    quint16 wanPort = 0;
    QList<CompanionEndpointCandidate> candidates;

    bool isValid() const;
    QList<CompanionEndpointCandidate> resolvedCandidates() const;
};

struct ProbeOptions
{
    int singleAddressTimeoutMs = kDefaultProbeSingleAddressTimeoutMs;
    int totalBudgetMs = kDefaultProbeTotalBudgetMs;
    bool manualRetry = false;

    static ProbeOptions manualRetryDefaults()
    {
        ProbeOptions opts;
        opts.singleAddressTimeoutMs = kDefaultManualRetryProbeBudgetMs;
        opts.totalBudgetMs = kDefaultManualRetryProbeBudgetMs;
        opts.manualRetry = true;
        return opts;
    }
};

struct CapabilityLimits
{
    quint64 maxFileSizeBytes = 0;
    int maxConcurrentUploadsPerClient = 0;
    int maxConcurrentUploadsGlobal = 0;
    int idleTimeoutSec = 0;
    int sessionMaxLifetimeSec = 0;
};

struct CapabilityResponse
{
    bool ok = false;
    int version = 0;
    QStringList features;
    QStringList writableMappingIds;
    quint32 maxChunkBytes = 0;
    CapabilityLimits limits;
    QString mappingRevision;
    bool isWritableProtocolCompatible = false;
    QString selectedHost;
    quint16 selectedPort = 0;
    CompanionError error;

    bool isMappingWritable(const QString& mappingId) const
    {
        return ok && isWritableProtocolCompatible &&
               !mappingId.isEmpty() && writableMappingIds.contains(mappingId);
    }
};

struct MkdirRequest
{
    QString mappingId;
    QString parentPath;
    QString name;
    QString requestId;
    QString onConflict = QStringLiteral("rename"); // "rename" | "fail" | "reuse"
};

struct MkdirResponse
{
    bool ok = false;
    QString path;
    bool created = false;
    CompanionError error;
};

struct CreateUploadRequest
{
    QString mappingId;
    QString parentPath;
    QString name;
    quint64 size = 0;
    QString requestId;
    QString conflictPolicy = QStringLiteral("rename"); // "rename" | "fail"
    QString mappingRevision;
};

struct CreateUploadResponse
{
    bool ok = false;
    QString id;
    quint64 nextOffset = 0;
    quint32 maxChunkBytes = 0;
    int expiresInSec = 0;
    CompanionError error;
};

struct PutChunkResponse
{
    bool ok = false;
    quint64 nextOffset = 0;
    CompanionError error;
};

struct UploadStatusResponse
{
    bool ok = false;
    QString state; // "open" | "committed" | "cancelled" | "expired"
    quint64 nextOffset = 0;
    QString mappingId;
    QString finalPath;
    quint64 size = 0;
    QString sha256;
    CompanionError error;
};

struct CommitUploadRequest
{
    quint64 size = 0;
    QString sha256; // 64-char lowercase hex
    QString requestId;
};

struct CommitUploadResponse
{
    bool ok = false;
    QString state;
    QString mappingId;
    QString finalPath;
    quint64 size = 0;
    QString sha256;
    CompanionError error;
};

struct CancelUploadResponse
{
    bool ok = false;
    bool alreadyCommitted = false;
    QString state;
    QString finalPath;
    CompanionError error;
};

// Shared protocol helpers (single source of truth for validation & formatting).
namespace Protocol {

QStringList requiredCoreFeatures();
bool hasAllCoreFeatures(const QStringList& features);
bool parseUint64DecimalString(const QJsonValue& value, quint64* out);
QString formatUint64DecimalString(quint64 value);
bool isSha256HexLower(const QString& hex);
QString stripIpv6Brackets(const QString& host);
QUrl buildEndpointUrl(const QString& host, quint16 port, const QString& subPath,
                      const QString& rawQuery = QString());
bool validateEntryName(const QString& name, QString* reason = nullptr);
bool validateRelativePath(const QString& relativePath, bool allowEmpty, QString* reason = nullptr);
QString joinRelativePath(const QString& parentPath, const QString& childName);
QString parentRelativePath(const QString& relativePath);

} // namespace Protocol

class IUploadCompanionClient
{
public:
    virtual ~IUploadCompanionClient() = default;

    virtual void bindTarget(const CompanionHostTarget& target,
                            const CompanionClientIdentity& identity) = 0;
    virtual QString boundHostUuid() const = 0;
    virtual quint64 boundGeneration() const = 0;
    virtual void clearConnectionCache() = 0;

    virtual CapabilityResponse probeCapability(
        const ProbeOptions& options = {},
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;

    virtual MkdirResponse createDirectory(
        const MkdirRequest& request,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;

    virtual CreateUploadResponse createUpload(
        const CreateUploadRequest& request,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;

    virtual PutChunkResponse uploadChunk(
        const QString& uploadId,
        quint64 offset,
        const QByteArray& chunkData,
        int idleTimeoutMs = kDefaultChunkIdleTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;

    virtual UploadStatusResponse getUploadStatus(
        const QString& uploadId,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;

    virtual CommitUploadResponse commitUpload(
        const QString& uploadId,
        const CommitUploadRequest& request,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;

    virtual CancelUploadResponse cancelUpload(
        const QString& uploadId,
        int timeoutMs = kDefaultControlTimeoutMs,
        const std::shared_ptr<std::atomic_bool>& cancelFlag = nullptr) = 0;
};

using UploadCompanionClientPtr = std::shared_ptr<IUploadCompanionClient>;
using UploadCompanionClientFactory = std::function<UploadCompanionClientPtr(
    const CompanionHostTarget&, const CompanionClientIdentity&)>;

class QtUploadCompanionClient : public QObject, public IUploadCompanionClient
{
    Q_OBJECT

public:
    explicit QtUploadCompanionClient(QObject* parent = nullptr);
    ~QtUploadCompanionClient() override;

    void bindTarget(const CompanionHostTarget& target,
                    const CompanionClientIdentity& identity) override;
    QString boundHostUuid() const override { return m_Target.hostUuid; }
    quint64 boundGeneration() const override { return m_Target.generation; }
    void clearConnectionCache() override;

    QString activeHost() const { return m_ActiveHost; }
    quint16 activePort() const { return m_ActivePort; }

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

    static UploadCompanionClientFactory productionFactory();

private:
    struct RawHttpResponse
    {
        bool transportOk = false;
        int httpStatus = 0;
        QByteArray body;
        CompanionError transportError;
    };

    void ensureNetworkManager();
    void reconfigurePinEnforcement();
    bool hasActiveEndpoint() const;
    QSslConfiguration buildSslConfiguration() const;

    RawHttpResponse executeRequest(const QByteArray& method,
                                   const QString& host,
                                   quint16 port,
                                   const QString& subPath,
                                   const QString& rawQuery,
                                   const QByteArray& contentType,
                                   const QByteArray& requestBody,
                                   int timeoutMs,
                                   bool idleResetOnProgress,
                                   const std::shared_ptr<std::atomic_bool>& cancelFlag);

    CompanionError parseHttpError(int httpStatus, const QByteArray& body) const;

    CompanionHostTarget m_Target;
    CompanionClientIdentity m_Identity;
    QString m_ActiveHost;
    quint16 m_ActivePort = 0;

    std::unique_ptr<QNetworkAccessManager> m_Nam;
    QMetaObject::Connection m_PinEnforceConn;
    QMetaObject::Connection m_PinTrackConn;
    QMetaObject::Connection m_SslErrorsConn;

    bool m_CurrentReplyPinMismatch = false;
    bool m_CurrentReplySslError = false;
    QString m_CurrentReplySslReason;
};

} // namespace UploadCompanion
