#include "uploadcompanionclient.h"

#include "backend/pairedcertificate.h"

#include <QDeadlineTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QSslError>
#include <QSslSocket>
#include <QTimer>
#include <QUrlQuery>

#include <cmath>
#include <limits>

namespace UploadCompanion {

namespace {

bool canIgnorePinnedSslErrors(const QSslCertificate& pinned, const QList<QSslError>& errors)
{
    if (!PairedCertificate::canIgnoreErrors(pinned, errors)) {
        return false;
    }

    for (const QSslError& error : errors) {
        switch (error.error()) {
        case QSslError::UnableToGetIssuerCertificate:
        case QSslError::UnableToVerifyFirstCertificate:
        case QSslError::SelfSignedCertificate:
        case QSslError::SelfSignedCertificateInChain:
        case QSslError::UnableToGetLocalIssuerCertificate:
        case QSslError::HostNameMismatch:
        case QSslError::CertificateUntrusted:
        case QSslError::SubjectIssuerMismatch:
        case QSslError::AuthorityIssuerSerialNumberMismatch:
            continue;
        default:
            // Never exempt expiry, not-yet-valid, signature failure, revocation, or other fatal errors.
            return false;
        }
    }
    return true;
}

bool isCancelled(const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    return cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire);
}

bool isStrictNonNegativeInt(const QJsonValue& value, int* out)
{
    if (!value.isDouble()) {
        return false;
    }
    const double d = value.toDouble(-1.0);
    if (!std::isfinite(d) || d < 0.0 || d > static_cast<double>(std::numeric_limits<int>::max())) {
        return false;
    }
    const double truncated = std::floor(d);
    if (truncated != d) {
        return false;
    }
    if (out != nullptr) {
        *out = static_cast<int>(truncated);
    }
    return true;
}

bool isStrictPositiveUint32(const QJsonValue& value, quint32* out)
{
    if (!value.isDouble()) {
        return false;
    }
    const double d = value.toDouble(-1.0);
    if (!std::isfinite(d) || d < 1.0 || d > static_cast<double>(std::numeric_limits<quint32>::max())) {
        return false;
    }
    const double truncated = std::floor(d);
    if (truncated != d) {
        return false;
    }
    if (out != nullptr) {
        *out = static_cast<quint32>(truncated);
    }
    return true;
}

CompanionErrorKind mapHttpStatusToErrorKind(int httpStatus)
{
    switch (httpStatus) {
    case 400: return CompanionErrorKind::BadRequest;
    case 403: return CompanionErrorKind::Forbidden;
    case 404: return CompanionErrorKind::NotFound;
    case 409: return CompanionErrorKind::Conflict;
    case 410: return CompanionErrorKind::Expired;
    case 413: return CompanionErrorKind::PayloadTooLarge;
    case 422: return CompanionErrorKind::IntegrityMismatch;
    case 429: return CompanionErrorKind::RateLimited;
    case 503: return CompanionErrorKind::ServiceUnavailable;
    case 507: return CompanionErrorKind::InsufficientStorage;
    default:  return CompanionErrorKind::ProtocolError;
    }
}

bool isReservedWindowsDeviceName(const QString& segment)
{
    // Windows treats reserved names with or without extensions (e.g. CON, CON.txt, LPT1.tar.gz) as devices.
    const int dotIdx = segment.indexOf(QLatin1Char('.'));
    const QString stem = (dotIdx >= 0 ? segment.left(dotIdx) : segment).toUpper();
    if (stem == QLatin1String("CON") ||
        stem == QLatin1String("PRN") ||
        stem == QLatin1String("AUX") ||
        stem == QLatin1String("NUL") ||
        stem == QLatin1String("CLOCK$")) {
        return true;
    }

    if (stem.size() == 4 && (stem.startsWith(QLatin1String("COM")) || stem.startsWith(QLatin1String("LPT")))) {
        const QChar digit = stem.at(3);
        if (digit >= QLatin1Char('1') && digit <= QLatin1Char('9')) {
            return true;
        }
    }

    // Windows also treats superscript digits 1/2/3 in COM/LPT aliases specially.
    if (stem.size() == 4 && (stem.startsWith(QLatin1String("COM")) || stem.startsWith(QLatin1String("LPT")))) {
        const ushort code = stem.at(3).unicode();
        if (code == 0x00B9 || code == 0x00B2 || code == 0x00B3) {
            return true;
        }
    }

    return false;
}

QString encodeUploadIdSegment(const QString& uploadId)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(uploadId));
}

bool parseJsonObject(const QByteArray& body, QJsonObject* outObj, QString* outErr)
{
    if (body.size() > kMaxJsonResponseBytes) {
        if (outErr != nullptr) {
            *outErr = QStringLiteral("Companion JSON response exceeded maximum allowed size");
        }
        return false;
    }
    QJsonParseError parseError {};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (outErr != nullptr) {
            *outErr = QStringLiteral("Invalid JSON response from upload companion: %1")
                          .arg(parseError.errorString());
        }
        return false;
    }
    if (outObj != nullptr) {
        *outObj = doc.object();
    }
    return true;
}

} // namespace

QString errorKindToString(CompanionErrorKind kind)
{
    switch (kind) {
    case CompanionErrorKind::None:                return QStringLiteral("none");
    case CompanionErrorKind::Cancelled:           return QStringLiteral("cancelled");
    case CompanionErrorKind::Timeout:             return QStringLiteral("timeout");
    case CompanionErrorKind::NetworkError:        return QStringLiteral("network_error");
    case CompanionErrorKind::TlsPinMismatch:      return QStringLiteral("tls_pin_mismatch");
    case CompanionErrorKind::TlsHandshakeFailed:  return QStringLiteral("tls_handshake_failed");
    case CompanionErrorKind::ProtocolError:       return QStringLiteral("protocol_error");
    case CompanionErrorKind::BadRequest:          return QStringLiteral("bad_request");
    case CompanionErrorKind::Forbidden:           return QStringLiteral("forbidden");
    case CompanionErrorKind::NotFound:            return QStringLiteral("not_found");
    case CompanionErrorKind::Conflict:            return QStringLiteral("conflict");
    case CompanionErrorKind::Expired:             return QStringLiteral("expired");
    case CompanionErrorKind::PayloadTooLarge:     return QStringLiteral("payload_too_large");
    case CompanionErrorKind::IntegrityMismatch:   return QStringLiteral("integrity_mismatch");
    case CompanionErrorKind::RateLimited:         return QStringLiteral("rate_limited");
    case CompanionErrorKind::ServiceUnavailable:  return QStringLiteral("service_unavailable");
    case CompanionErrorKind::InsufficientStorage: return QStringLiteral("insufficient_storage");
    case CompanionErrorKind::LocalFileError:      return QStringLiteral("local_file_error");
    case CompanionErrorKind::PendingVerify:       return QStringLiteral("pending_verify");
    }
    return QStringLiteral("unknown");
}

bool CompanionHostTarget::isValid() const
{
    if (hostUuid.isEmpty() || serverCert.isNull()) {
        return false;
    }
    return !resolvedCandidates().isEmpty();
}

QList<CompanionEndpointCandidate> CompanionHostTarget::resolvedCandidates() const
{
    QList<CompanionEndpointCandidate> out;
    QSet<QString> seen;

    const quint16 basePort = CompanionHostSettings::isValidPort(port)
                                 ? port
                                 : CompanionHostSettings::kDefaultPort;

    for (const CompanionEndpointCandidate& raw : candidates) {
        const QString cleanHost = Protocol::stripIpv6Brackets(raw.host.trimmed());
        if (cleanHost.isEmpty()) {
            continue;
        }

        quint16 effectivePort = basePort;
        if (CompanionHostSettings::isValidPort(raw.port)) {
            effectivePort = raw.port;
        } else if (raw.isWan && CompanionHostSettings::isValidPort(wanPort)) {
            effectivePort = wanPort;
        }

        const QString dedupKey = cleanHost.toLower() + QLatin1Char('|') + QString::number(effectivePort);
        if (seen.contains(dedupKey)) {
            continue;
        }
        seen.insert(dedupKey);

        CompanionEndpointCandidate resolved;
        resolved.host = cleanHost;
        resolved.port = effectivePort;
        resolved.isWan = raw.isWan;
        out.append(resolved);
    }

    return out;
}

namespace Protocol {

QStringList requiredCoreFeatures()
{
    return {
        QStringLiteral("capability"),
        QStringLiteral("mkdir"),
        QStringLiteral("chunked_upload"),
        QStringLiteral("commit_sha256"),
        QStringLiteral("cancel")
    };
}

bool hasAllCoreFeatures(const QStringList& features)
{
    for (const QString& required : requiredCoreFeatures()) {
        if (!features.contains(required)) {
            return false;
        }
    }
    return true;
}

bool parseUint64DecimalString(const QJsonValue& value, quint64* out)
{
    if (!value.isString()) {
        return false;
    }
    const QString str = value.toString();
    if (str.isEmpty()) {
        return false;
    }
    for (const QChar ch : str) {
        if (ch < QLatin1Char('0') || ch > QLatin1Char('9')) {
            return false;
        }
    }
    bool ok = false;
    const quint64 parsed = str.toULongLong(&ok, 10);
    if (!ok) {
        return false;
    }
    if (out != nullptr) {
        *out = parsed;
    }
    return true;
}

QString formatUint64DecimalString(quint64 value)
{
    return QString::number(value);
}

bool isSha256HexLower(const QString& hex)
{
    if (hex.size() != 64) {
        return false;
    }
    for (const QChar ch : hex) {
        const bool isDigit = (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'));
        const bool isLowerHex = (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'));
        if (!isDigit && !isLowerHex) {
            return false;
        }
    }
    return true;
}

QString stripIpv6Brackets(const QString& host)
{
    if (host.size() >= 2 && host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']'))) {
        return host.mid(1, host.size() - 2);
    }
    return host;
}

QUrl buildEndpointUrl(const QString& host, quint16 port, const QString& subPath, const QString& rawQuery)
{
    const QString cleanHost = stripIpv6Brackets(host.trimmed());
    if (cleanHost.isEmpty() || !CompanionHostSettings::isValidPort(port)) {
        return {};
    }

    QUrl url;
    url.setScheme(QStringLiteral("https"));
    url.setHost(cleanHost);
    url.setPort(static_cast<int>(port));

    QString fullPath = QLatin1String(kApiBasePath);
    if (!subPath.isEmpty()) {
        if (!subPath.startsWith(QLatin1Char('/'))) {
            fullPath.append(QLatin1Char('/'));
        }
        fullPath.append(subPath);
    }
    url.setPath(fullPath, QUrl::DecodedMode);
    if (!rawQuery.isEmpty()) {
        url.setQuery(rawQuery, QUrl::DecodedMode);
    }
    return url;
}

bool validateEntryName(const QString& name, QString* reason)
{
    if (name.isEmpty()) {
        if (reason != nullptr) *reason = QStringLiteral("Entry name must not be empty");
        return false;
    }
    if (name == QLatin1String(".") || name == QLatin1String("..")) {
        if (reason != nullptr) *reason = QStringLiteral("Dot path segments are not allowed");
        return false;
    }
    if (name.endsWith(QLatin1Char(' ')) || name.endsWith(QLatin1Char('.'))) {
        if (reason != nullptr) *reason = QStringLiteral("Entry name must not end with space or dot");
        return false;
    }
    if (name.startsWith(QLatin1String(".moonlight-upload."), Qt::CaseInsensitive)) {
        if (reason != nullptr) *reason = QStringLiteral("Internal reserved upload prefix is not allowed");
        return false;
    }
    if (name.size() > 255) {
        if (reason != nullptr) *reason = QStringLiteral("Entry name exceeds 255 characters");
        return false;
    }

    for (const QChar ch : name) {
        const ushort code = ch.unicode();
        if (code < 0x20 || code == 0x7F) {
            if (reason != nullptr) *reason = QStringLiteral("Control characters are not allowed in entry name");
            return false;
        }
        if (ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':') ||
            ch == QLatin1Char('*') || ch == QLatin1Char('?') || ch == QLatin1Char('"') ||
            ch == QLatin1Char('<') || ch == QLatin1Char('>') || ch == QLatin1Char('|')) {
            if (reason != nullptr) *reason = QStringLiteral("Forbidden path character in entry name");
            return false;
        }
    }

    if (isReservedWindowsDeviceName(name)) {
        if (reason != nullptr) *reason = QStringLiteral("Reserved Windows device name is not allowed");
        return false;
    }

    return true;
}

bool validateRelativePath(const QString& relativePath, bool allowEmpty, QString* reason)
{
    if (relativePath.isEmpty()) {
        if (allowEmpty) {
            return true;
        }
        if (reason != nullptr) *reason = QStringLiteral("Relative path must not be empty");
        return false;
    }

    if (relativePath.startsWith(QLatin1Char('/')) ||
        relativePath.endsWith(QLatin1Char('/')) ||
        relativePath.contains(QLatin1Char('\\'))) {
        if (reason != nullptr) *reason = QStringLiteral("Relative path must use forward slashes without leading/trailing slash");
        return false;
    }

    if (relativePath.size() > 4096) {
        if (reason != nullptr) *reason = QStringLiteral("Relative path exceeds maximum length");
        return false;
    }

    const QStringList segments = relativePath.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    if (segments.size() > kMaxRelativePathDepth) {
        if (reason != nullptr) *reason = QStringLiteral("Relative path exceeds maximum depth");
        return false;
    }

    for (const QString& segment : segments) {
        if (!validateEntryName(segment, reason)) {
            return false;
        }
    }

    return true;
}

QString joinRelativePath(const QString& parentPath, const QString& childName)
{
    if (parentPath.isEmpty()) {
        return childName;
    }
    if (childName.isEmpty()) {
        return parentPath;
    }
    return parentPath + QLatin1Char('/') + childName;
}

QString parentRelativePath(const QString& relativePath)
{
    const int slash = relativePath.lastIndexOf(QLatin1Char('/'));
    if (slash <= 0) {
        return {};
    }
    return relativePath.left(slash);
}

} // namespace Protocol

QtUploadCompanionClient::QtUploadCompanionClient(QObject* parent)
    : QObject(parent)
{
}

QtUploadCompanionClient::~QtUploadCompanionClient()
{
    clearConnectionCache();
}

void QtUploadCompanionClient::ensureNetworkManager()
{
    if (!m_Nam) {
        m_Nam = std::make_unique<QNetworkAccessManager>();
        // Companion endpoints are LAN / Tailscale / direct-mapped hosts; never route through system proxy.
        m_Nam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    }
}

void QtUploadCompanionClient::reconfigurePinEnforcement()
{
    ensureNetworkManager();

    if (m_PinEnforceConn) {
        disconnect(m_PinEnforceConn);
        m_PinEnforceConn = {};
    }
    if (m_PinTrackConn) {
        disconnect(m_PinTrackConn);
        m_PinTrackConn = {};
    }
    if (m_SslErrorsConn) {
        disconnect(m_SslErrorsConn);
        m_SslErrorsConn = {};
    }

    const QSslCertificate pinned = m_Target.serverCert;

    // PairedCertificate::enforce checks the peer leaf certificate on encrypted()
    // before HTTP data is transmitted and clears cached connections on pin change.
    m_PinEnforceConn = PairedCertificate::enforce(m_Nam.get(), this, pinned);

    m_PinTrackConn = connect(
        m_Nam.get(), &QNetworkAccessManager::encrypted, this,
        [this, pinned](QNetworkReply* reply) {
            if (!PairedCertificate::matches(pinned, reply->sslConfiguration().peerCertificate())) {
                m_CurrentReplyPinMismatch = true;
                m_CurrentReplySslReason = QStringLiteral("Server leaf certificate does not match pinned host certificate");
                reply->abort();
            }
        });

    m_SslErrorsConn = connect(
        m_Nam.get(), &QNetworkAccessManager::sslErrors, this,
        [this, pinned](QNetworkReply* reply, const QList<QSslError>& errors) {
            if (canIgnorePinnedSslErrors(pinned, errors)) {
                reply->ignoreSslErrors(errors);
                return;
            }

            m_CurrentReplySslError = true;
            const QSslCertificate peer = reply->sslConfiguration().peerCertificate();
            if (!PairedCertificate::matches(pinned, peer)) {
                m_CurrentReplyPinMismatch = true;
                m_CurrentReplySslReason = QStringLiteral("Server certificate pin mismatch during TLS handshake");
            } else {
                QStringList descriptions;
                for (const QSslError& err : errors) {
                    if (!PairedCertificate::matches(pinned, err.certificate())) {
                        m_CurrentReplyPinMismatch = true;
                    }
                    descriptions.append(err.errorString());
                }
                m_CurrentReplySslReason = descriptions.join(QStringLiteral("; "));
            }
            // Abort immediately before any HTTP headers or payload bytes can be sent.
            reply->abort();
        });
}

void QtUploadCompanionClient::bindTarget(const CompanionHostTarget& target,
                                         const CompanionClientIdentity& identity)
{
    const bool identityChanged =
        (target.hostUuid != m_Target.hostUuid) ||
        (target.generation != m_Target.generation) ||
        (target.serverCert != m_Target.serverCert) ||
        (identity.clientCert != m_Identity.clientCert);

    m_Target = target;
    m_Identity = identity;

    if (identityChanged || !m_Nam) {
        m_ActiveHost.clear();
        m_ActivePort = 0;
        clearConnectionCache();
        reconfigurePinEnforcement();
    }
}

void QtUploadCompanionClient::clearConnectionCache()
{
    if (m_Nam) {
        m_Nam->clearConnectionCache();
        m_Nam->clearAccessCache();
    }
}

bool QtUploadCompanionClient::hasActiveEndpoint() const
{
    return !m_ActiveHost.isEmpty() && CompanionHostSettings::isValidPort(m_ActivePort);
}

QSslConfiguration QtUploadCompanionClient::buildSslConfiguration() const
{
    QSslConfiguration sslConfig = QSslConfiguration::defaultConfiguration();
    sslConfig.setProtocol(QSsl::TlsV1_2OrLater);
    sslConfig.setPeerVerifyMode(QSslSocket::VerifyPeer);
    sslConfig.setLocalCertificate(m_Identity.clientCert);
    sslConfig.setPrivateKey(m_Identity.clientKey);
    // Disable TLS session ticket reuse across handshakes to keep identity checks explicit.
    sslConfig.setSessionTicket(QByteArray());
    return sslConfig;
}

QtUploadCompanionClient::RawHttpResponse QtUploadCompanionClient::executeRequest(
    const QByteArray& method,
    const QString& host,
    quint16 port,
    const QString& subPath,
    const QString& rawQuery,
    const QByteArray& contentType,
    const QByteArray& requestBody,
    int timeoutMs,
    bool idleResetOnProgress,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    RawHttpResponse result;

    if (isCancelled(cancelFlag)) {
        result.transportError.kind = CompanionErrorKind::Cancelled;
        result.transportError.message = QStringLiteral("Request cancelled before start");
        return result;
    }

    if (!m_Target.isValid() || m_Target.serverCert.isNull()) {
        result.transportError.kind = CompanionErrorKind::BadRequest;
        result.transportError.message = QStringLiteral("Companion host target or pinned server certificate is missing");
        return result;
    }

    if (!m_Identity.isValid()) {
        result.transportError.kind = CompanionErrorKind::TlsHandshakeFailed;
        result.transportError.message = QStringLiteral("Client mTLS certificate or private key is missing");
        return result;
    }

    const QUrl url = Protocol::buildEndpointUrl(host, port, subPath, rawQuery);
    if (!url.isValid()) {
        result.transportError.kind = CompanionErrorKind::BadRequest;
        result.transportError.message = QStringLiteral("Invalid upload companion endpoint URL");
        return result;
    }

    ensureNetworkManager();
    if (!m_PinEnforceConn) {
        reconfigurePinEnforcement();
    }

    m_CurrentReplyPinMismatch = false;
    m_CurrentReplySslError = false;
    m_CurrentReplySslReason.clear();

    QNetworkRequest request(url);
    request.setSslConfiguration(buildSslConfiguration());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::AutoDeleteReplyOnFinishAttribute, false);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("Accept", "application/json");
    if (!contentType.isEmpty()) {
        request.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
    }
    if (method == "POST" || method == "PUT") {
        request.setHeader(QNetworkRequest::ContentLengthHeader, requestBody.size());
    }

    QNetworkReply* reply = nullptr;
    if (method == "GET") {
        reply = m_Nam->get(request);
    } else if (method == "POST") {
        reply = m_Nam->post(request, requestBody);
    } else if (method == "PUT") {
        reply = m_Nam->put(request, requestBody);
    } else if (method == "DELETE") {
        reply = m_Nam->deleteResource(request);
    } else {
        result.transportError.kind = CompanionErrorKind::ProtocolError;
        result.transportError.message = QStringLiteral("Unsupported HTTP method");
        return result;
    }

    QEventLoop loop;
    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    const int effectiveTimeoutMs = qMax(50, timeoutMs);

    bool timedOut = false;
    bool cancelled = false;
    qint64 lastUploadSent = 0;
    qint64 lastDownloadReceived = 0;

    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeoutTimer, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        reply->abort();
        loop.quit();
    });

    if (idleResetOnProgress) {
        connect(reply, &QNetworkReply::uploadProgress, &timeoutTimer,
                [&](qint64 bytesSent, qint64) {
                    if (bytesSent > lastUploadSent && timeoutTimer.isActive()) {
                        lastUploadSent = bytesSent;
                        timeoutTimer.start(effectiveTimeoutMs);
                    }
                });
        connect(reply, &QNetworkReply::downloadProgress, &timeoutTimer,
                [&](qint64 bytesReceived, qint64) {
                    if (bytesReceived > lastDownloadReceived && timeoutTimer.isActive()) {
                        lastDownloadReceived = bytesReceived;
                        timeoutTimer.start(effectiveTimeoutMs);
                    }
                });
    }

    QTimer cancelPollTimer;
    if (cancelFlag != nullptr) {
        cancelPollTimer.setInterval(25);
        connect(&cancelPollTimer, &QTimer::timeout, &loop, [&]() {
            if (isCancelled(cancelFlag)) {
                cancelled = true;
                reply->abort();
                loop.quit();
            }
        });
        cancelPollTimer.start();
    }

    timeoutTimer.start(effectiveTimeoutMs);
    if (!reply->isFinished()) {
        loop.exec();
    }
    timeoutTimer.stop();
    cancelPollTimer.stop();

    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError netErr = reply->error();
    const QString netErrString = reply->errorString();
    const QSslCertificate peerCert = reply->sslConfiguration().peerCertificate();
    const QByteArray responseBody = reply->isOpen() ? reply->readAll() : QByteArray();
    delete reply;

    if (cancelled || isCancelled(cancelFlag)) {
        result.transportError.kind = CompanionErrorKind::Cancelled;
        result.transportError.message = QStringLiteral("Upload companion request cancelled");
        return result;
    }

    if (m_CurrentReplyPinMismatch) {
        result.transportError.kind = CompanionErrorKind::TlsPinMismatch;
        result.transportError.message = m_CurrentReplySslReason.isEmpty()
                                            ? QStringLiteral("Server certificate pin mismatch")
                                            : m_CurrentReplySslReason;
        return result;
    }

    if (m_CurrentReplySslError) {
        result.transportError.kind = CompanionErrorKind::TlsHandshakeFailed;
        result.transportError.message = m_CurrentReplySslReason.isEmpty()
                                            ? QStringLiteral("TLS handshake failed")
                                            : m_CurrentReplySslReason;
        return result;
    }

    if (timedOut) {
        result.transportError.kind = CompanionErrorKind::Timeout;
        result.transportError.retryable = true;
        result.transportError.message = QStringLiteral("Upload companion request timed out after %1 ms")
                                            .arg(effectiveTimeoutMs);
        return result;
    }

    if (httpStatus >= 300 && httpStatus < 400) {
        result.transportError.kind = CompanionErrorKind::NetworkError;
        result.transportError.httpStatus = httpStatus;
        result.transportError.message = QStringLiteral("HTTP redirects are forbidden for upload companion");
        return result;
    }

    if (httpStatus == 0) {
        if (netErr == QNetworkReply::SslHandshakeFailedError) {
            result.transportError.kind = CompanionErrorKind::TlsHandshakeFailed;
            result.transportError.message = netErrString;
        } else if (netErr == QNetworkReply::TimeoutError) {
            result.transportError.kind = CompanionErrorKind::Timeout;
            result.transportError.retryable = true;
            result.transportError.message = netErrString;
        } else {
            result.transportError.kind = CompanionErrorKind::NetworkError;
            result.transportError.retryable = true;
            result.transportError.message = netErrString;
        }
        return result;
    }

    // Defense-in-depth post-handshake pin verification.
    if (!PairedCertificate::matches(m_Target.serverCert, peerCert)) {
        result.transportError.kind = CompanionErrorKind::TlsPinMismatch;
        result.transportError.message = QStringLiteral("Peer certificate does not match pinned host certificate");
        return result;
    }

    result.transportOk = true;
    result.httpStatus = httpStatus;
    result.body = responseBody;
    return result;
}

CompanionError QtUploadCompanionClient::parseHttpError(int httpStatus, const QByteArray& body) const
{
    CompanionError err;
    err.httpStatus = httpStatus;
    err.kind = mapHttpStatusToErrorKind(httpStatus);

    if (!body.isEmpty() && body.size() <= kMaxJsonResponseBytes) {
        QJsonParseError parseError {};
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
            const QJsonObject obj = doc.object();
            err.code = obj.value(QStringLiteral("code")).toString();
            err.retryable = obj.value(QStringLiteral("retryable")).toBool(false);
            if (obj.contains(QStringLiteral("nextOffset"))) {
                quint64 parsedOffset = 0;
                if (Protocol::parseUint64DecimalString(obj.value(QStringLiteral("nextOffset")), &parsedOffset)) {
                    err.nextOffset = parsedOffset;
                }
            }
            err.state = obj.value(QStringLiteral("state")).toString();
            err.finalPath = obj.value(QStringLiteral("finalPath")).toString();
            err.message = obj.value(QStringLiteral("message")).toString();
        }
    }

    if (err.message.isEmpty()) {
        err.message = err.code.isEmpty()
                          ? QStringLiteral("Companion returned HTTP %1").arg(httpStatus)
                          : QStringLiteral("Companion returned HTTP %1 (%2)").arg(httpStatus).arg(err.code);
    }

    return err;
}

CapabilityResponse QtUploadCompanionClient::probeCapability(
    const ProbeOptions& options,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    CapabilityResponse resp;

    if (!m_Target.isValid()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = QStringLiteral("Missing paired host target or candidate addresses");
        return resp;
    }
    if (!m_Identity.isValid()) {
        resp.error.kind = CompanionErrorKind::TlsHandshakeFailed;
        resp.error.message = QStringLiteral("Missing client mTLS identity");
        return resp;
    }

    const int totalBudgetMs = options.manualRetry && options.totalBudgetMs == kDefaultProbeTotalBudgetMs
                                  ? kDefaultManualRetryProbeBudgetMs
                                  : qMax(100, options.totalBudgetMs);
    const int singleTimeoutMs = qMax(50, options.singleAddressTimeoutMs);

    const QList<CompanionEndpointCandidate> candidates = m_Target.resolvedCandidates();
    QDeadlineTimer totalDeadline(totalBudgetMs);

    CompanionError lastError;
    lastError.kind = CompanionErrorKind::Timeout;
    lastError.message = QStringLiteral("No companion endpoint responded within probe budget");

    for (const CompanionEndpointCandidate& candidate : candidates) {
        if (isCancelled(cancelFlag)) {
            resp.error.kind = CompanionErrorKind::Cancelled;
            resp.error.message = QStringLiteral("Capability probe cancelled");
            return resp;
        }

        const qint64 remainingMs = totalDeadline.remainingTime();
        if (remainingMs <= 0) {
            lastError.kind = CompanionErrorKind::Timeout;
            lastError.retryable = true;
            lastError.message = QStringLiteral("Companion probe total budget (%1 ms) exhausted")
                                    .arg(totalBudgetMs);
            break;
        }

        const int attemptTimeoutMs = static_cast<int>(qMin<qint64>(singleTimeoutMs, remainingMs));
        const RawHttpResponse raw = executeRequest(
            "GET",
            candidate.host,
            candidate.port,
            QStringLiteral("/capability"),
            QString(),
            QByteArray(),
            QByteArray(),
            attemptTimeoutMs,
            false,
            cancelFlag);

        if (!raw.transportOk) {
            lastError = raw.transportError;
            // Pin mismatch or explicit cancellation is definitive: do not mask by trying other addresses.
            if (raw.transportError.kind == CompanionErrorKind::Cancelled ||
                raw.transportError.kind == CompanionErrorKind::TlsPinMismatch) {
                resp.error = raw.transportError;
                return resp;
            }
            continue;
        }

        if (raw.httpStatus != 200) {
            resp.error = parseHttpError(raw.httpStatus, raw.body);
            return resp;
        }

        QJsonObject obj;
        QString parseErr;
        if (!parseJsonObject(raw.body, &obj, &parseErr)) {
            resp.error.kind = CompanionErrorKind::ProtocolError;
            resp.error.message = parseErr;
            return resp;
        }

        int version = 0;
        if (!isStrictNonNegativeInt(obj.value(QStringLiteral("version")), &version)) {
            resp.error.kind = CompanionErrorKind::ProtocolError;
            resp.error.message = QStringLiteral("Companion capability missing valid integer version");
            return resp;
        }
        resp.version = version;

        const QJsonArray featuresArray = obj.value(QStringLiteral("features")).toArray();
        for (const QJsonValue& item : featuresArray) {
            if (item.isString()) {
                resp.features.append(item.toString());
            }
        }

        if (resp.version != kProtocolVersion || !Protocol::hasAllCoreFeatures(resp.features)) {
            resp.isWritableProtocolCompatible = false;
            resp.writableMappingIds.clear();
            resp.ok = false;
            resp.error.kind = CompanionErrorKind::ProtocolError;
            resp.error.code = QStringLiteral("incompatible_capability");
            resp.error.message = QStringLiteral(
                "Upload companion capability is incompatible (version=%1); write access disabled")
                                     .arg(resp.version);
            return resp;
        }

        quint32 maxChunk = 0;
        if (!isStrictPositiveUint32(obj.value(QStringLiteral("maxChunkBytes")), &maxChunk)) {
            resp.isWritableProtocolCompatible = false;
            resp.ok = false;
            resp.error.kind = CompanionErrorKind::ProtocolError;
            resp.error.message = QStringLiteral("Companion capability missing valid maxChunkBytes");
            return resp;
        }
        resp.maxChunkBytes = qMin(maxChunk, kMaxSafeChunkBytes);

        const QJsonArray writableArray = obj.value(QStringLiteral("writableMappingIds")).toArray();
        for (const QJsonValue& item : writableArray) {
            if (item.isString() && !item.toString().isEmpty()) {
                resp.writableMappingIds.append(item.toString());
            }
        }

        const QJsonObject limitsObj = obj.value(QStringLiteral("limits")).toObject();
        if (!limitsObj.isEmpty()) {
            if (limitsObj.contains(QStringLiteral("maxFileSizeBytes"))) {
                quint64 maxFileBytes = 0;
                if (!Protocol::parseUint64DecimalString(
                        limitsObj.value(QStringLiteral("maxFileSizeBytes")), &maxFileBytes)) {
                    resp.isWritableProtocolCompatible = false;
                    resp.ok = false;
                    resp.error.kind = CompanionErrorKind::ProtocolError;
                    resp.error.message = QStringLiteral("Companion limits.maxFileSizeBytes must be a decimal uint64 string");
                    return resp;
                }
                resp.limits.maxFileSizeBytes = maxFileBytes;
            }
            isStrictNonNegativeInt(limitsObj.value(QStringLiteral("maxConcurrentUploadsPerClient")),
                                   &resp.limits.maxConcurrentUploadsPerClient);
            isStrictNonNegativeInt(limitsObj.value(QStringLiteral("maxConcurrentUploadsGlobal")),
                                   &resp.limits.maxConcurrentUploadsGlobal);
            isStrictNonNegativeInt(limitsObj.value(QStringLiteral("idleTimeoutSec")),
                                   &resp.limits.idleTimeoutSec);
            isStrictNonNegativeInt(limitsObj.value(QStringLiteral("sessionMaxLifetimeSec")),
                                   &resp.limits.sessionMaxLifetimeSec);
        }

        resp.mappingRevision = obj.value(QStringLiteral("mappingRevision")).toString();
        resp.isWritableProtocolCompatible = true;
        resp.selectedHost = candidate.host;
        resp.selectedPort = candidate.port;
        resp.ok = true;

        m_ActiveHost = candidate.host;
        m_ActivePort = candidate.port;
        return resp;
    }

    resp.error = lastError;
    return resp;
}

MkdirResponse QtUploadCompanionClient::createDirectory(
    const MkdirRequest& request,
    int timeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    MkdirResponse resp;

    if (!hasActiveEndpoint()) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.message = QStringLiteral("Companion endpoint not probed before createDirectory");
        return resp;
    }

    QString validationError;
    if (request.mappingId.isEmpty() ||
        !Protocol::validateRelativePath(request.parentPath, true, &validationError) ||
        !Protocol::validateEntryName(request.name, &validationError) ||
        request.requestId.isEmpty()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = validationError.isEmpty()
                                 ? QStringLiteral("Invalid mkdir request parameters")
                                 : validationError;
        return resp;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("mappingId"), request.mappingId);
    payload.insert(QStringLiteral("parentPath"), request.parentPath);
    payload.insert(QStringLiteral("name"), request.name);
    payload.insert(QStringLiteral("requestId"), request.requestId);
    payload.insert(QStringLiteral("onConflict"),
                   request.onConflict.isEmpty() ? QStringLiteral("rename") : request.onConflict);

    const RawHttpResponse raw = executeRequest(
        "POST",
        m_ActiveHost,
        m_ActivePort,
        QStringLiteral("/mkdir"),
        QString(),
        QByteArrayLiteral("application/json; charset=utf-8"),
        QJsonDocument(payload).toJson(QJsonDocument::Compact),
        timeoutMs,
        false,
        cancelFlag);

    if (!raw.transportOk) {
        resp.error = raw.transportError;
        return resp;
    }

    if (raw.httpStatus != 200 && raw.httpStatus != 201) {
        resp.error = parseHttpError(raw.httpStatus, raw.body);
        return resp;
    }

    QJsonObject obj;
    QString parseErr;
    if (!parseJsonObject(raw.body, &obj, &parseErr)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = parseErr;
        return resp;
    }

    const QString createdPath = obj.value(QStringLiteral("path")).toString();
    if (!Protocol::validateRelativePath(createdPath, false, &validationError)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Companion returned invalid directory path: %1").arg(validationError);
        return resp;
    }

    resp.path = createdPath;
    resp.created = obj.value(QStringLiteral("created")).toBool(raw.httpStatus == 201);
    resp.ok = true;
    return resp;
}

CreateUploadResponse QtUploadCompanionClient::createUpload(
    const CreateUploadRequest& request,
    int timeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    CreateUploadResponse resp;

    if (!hasActiveEndpoint()) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.message = QStringLiteral("Companion endpoint not probed before createUpload");
        return resp;
    }

    QString validationError;
    if (request.mappingId.isEmpty() ||
        !Protocol::validateRelativePath(request.parentPath, true, &validationError) ||
        !Protocol::validateEntryName(request.name, &validationError) ||
        request.requestId.isEmpty()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = validationError.isEmpty()
                                 ? QStringLiteral("Invalid createUpload request parameters")
                                 : validationError;
        return resp;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("mappingId"), request.mappingId);
    payload.insert(QStringLiteral("parentPath"), request.parentPath);
    payload.insert(QStringLiteral("name"), request.name);
    payload.insert(QStringLiteral("size"), Protocol::formatUint64DecimalString(request.size));
    payload.insert(QStringLiteral("requestId"), request.requestId);
    payload.insert(QStringLiteral("conflictPolicy"),
                   request.conflictPolicy.isEmpty() ? QStringLiteral("rename") : request.conflictPolicy);
    payload.insert(QStringLiteral("mappingRevision"), request.mappingRevision);

    const RawHttpResponse raw = executeRequest(
        "POST",
        m_ActiveHost,
        m_ActivePort,
        QStringLiteral("/uploads"),
        QString(),
        QByteArrayLiteral("application/json; charset=utf-8"),
        QJsonDocument(payload).toJson(QJsonDocument::Compact),
        timeoutMs,
        false,
        cancelFlag);

    if (!raw.transportOk) {
        resp.error = raw.transportError;
        return resp;
    }

    if (raw.httpStatus != 200 && raw.httpStatus != 201) {
        resp.error = parseHttpError(raw.httpStatus, raw.body);
        return resp;
    }

    QJsonObject obj;
    QString parseErr;
    if (!parseJsonObject(raw.body, &obj, &parseErr)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = parseErr;
        return resp;
    }

    resp.id = obj.value(QStringLiteral("id")).toString();
    if (resp.id.isEmpty()) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Companion createUpload response missing upload id");
        return resp;
    }

    if (!Protocol::parseUint64DecimalString(obj.value(QStringLiteral("nextOffset")), &resp.nextOffset)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Companion createUpload response missing valid nextOffset string");
        return resp;
    }

    quint32 serverMaxChunk = 0;
    if (!isStrictPositiveUint32(obj.value(QStringLiteral("maxChunkBytes")), &serverMaxChunk)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Companion createUpload response missing valid maxChunkBytes");
        return resp;
    }
    resp.maxChunkBytes = qMin(serverMaxChunk, kMaxSafeChunkBytes);

    isStrictNonNegativeInt(obj.value(QStringLiteral("expiresInSec")), &resp.expiresInSec);
    resp.ok = true;
    return resp;
}

PutChunkResponse QtUploadCompanionClient::uploadChunk(
    const QString& uploadId,
    quint64 offset,
    const QByteArray& chunkData,
    int idleTimeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    PutChunkResponse resp;

    if (!hasActiveEndpoint()) {
        // Fallback: if caller explicitly calls uploadChunk without prior probe (e.g. unit test),
        // use the first resolved candidate while still enforcing strict TLS pin.
        const QList<CompanionEndpointCandidate> resolved = m_Target.resolvedCandidates();
        if (resolved.isEmpty()) {
            resp.error.kind = CompanionErrorKind::NetworkError;
            resp.error.message = QStringLiteral("Companion endpoint not available");
            return resp;
        }
        m_ActiveHost = resolved.first().host;
        m_ActivePort = resolved.first().port;
    }

    if (uploadId.isEmpty() || chunkData.isEmpty()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = QStringLiteral("uploadChunk requires non-empty uploadId and chunkData");
        return resp;
    }

    const QString subPath = QStringLiteral("/uploads/%1/chunks").arg(encodeUploadIdSegment(uploadId));
    const QString query = QStringLiteral("offset=%1").arg(Protocol::formatUint64DecimalString(offset));

    const RawHttpResponse raw = executeRequest(
        "PUT",
        m_ActiveHost,
        m_ActivePort,
        subPath,
        query,
        QByteArrayLiteral("application/octet-stream"),
        chunkData,
        idleTimeoutMs,
        true,
        cancelFlag);

    if (!raw.transportOk) {
        resp.error = raw.transportError;
        return resp;
    }

    if (raw.httpStatus != 200) {
        resp.error = parseHttpError(raw.httpStatus, raw.body);
        return resp;
    }

    QJsonObject obj;
    QString parseErr;
    if (!parseJsonObject(raw.body, &obj, &parseErr)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = parseErr;
        return resp;
    }

    if (!Protocol::parseUint64DecimalString(obj.value(QStringLiteral("nextOffset")), &resp.nextOffset)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Companion chunk response missing valid nextOffset string");
        return resp;
    }

    resp.ok = true;
    return resp;
}

UploadStatusResponse QtUploadCompanionClient::getUploadStatus(
    const QString& uploadId,
    int timeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    UploadStatusResponse resp;

    if (!hasActiveEndpoint()) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.message = QStringLiteral("Companion endpoint not probed before getUploadStatus");
        return resp;
    }

    if (uploadId.isEmpty()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = QStringLiteral("uploadId must not be empty");
        return resp;
    }

    const QString subPath = QStringLiteral("/uploads/%1").arg(encodeUploadIdSegment(uploadId));
    const RawHttpResponse raw = executeRequest(
        "GET",
        m_ActiveHost,
        m_ActivePort,
        subPath,
        QString(),
        QByteArray(),
        QByteArray(),
        timeoutMs,
        false,
        cancelFlag);

    if (!raw.transportOk) {
        resp.error = raw.transportError;
        return resp;
    }

    if (raw.httpStatus != 200) {
        resp.error = parseHttpError(raw.httpStatus, raw.body);
        return resp;
    }

    QJsonObject obj;
    QString parseErr;
    if (!parseJsonObject(raw.body, &obj, &parseErr)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = parseErr;
        return resp;
    }

    resp.state = obj.value(QStringLiteral("state")).toString();
    if (resp.state != QLatin1String("open") &&
        resp.state != QLatin1String("committed") &&
        resp.state != QLatin1String("cancelled") &&
        resp.state != QLatin1String("expired")) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Unexpected upload state in status response");
        return resp;
    }

    if (!Protocol::parseUint64DecimalString(obj.value(QStringLiteral("nextOffset")), &resp.nextOffset)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Status response missing valid nextOffset string");
        return resp;
    }

    if (obj.contains(QStringLiteral("size"))) {
        if (!Protocol::parseUint64DecimalString(obj.value(QStringLiteral("size")), &resp.size)) {
            resp.error.kind = CompanionErrorKind::ProtocolError;
            resp.error.message = QStringLiteral("Status response contains invalid size string");
            return resp;
        }
    }

    resp.mappingId = obj.value(QStringLiteral("mappingId")).toString();
    resp.finalPath = obj.value(QStringLiteral("finalPath")).toString();
    resp.sha256 = obj.value(QStringLiteral("sha256")).toString();
    resp.ok = true;
    return resp;
}

CommitUploadResponse QtUploadCompanionClient::commitUpload(
    const QString& uploadId,
    const CommitUploadRequest& request,
    int timeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    CommitUploadResponse resp;

    if (!hasActiveEndpoint()) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.message = QStringLiteral("Companion endpoint not probed before commitUpload");
        return resp;
    }

    if (uploadId.isEmpty() || !Protocol::isSha256HexLower(request.sha256) || request.requestId.isEmpty()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = QStringLiteral("Invalid commitUpload request parameters");
        return resp;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("size"), Protocol::formatUint64DecimalString(request.size));
    payload.insert(QStringLiteral("sha256"), request.sha256);
    payload.insert(QStringLiteral("requestId"), request.requestId);

    const QString subPath = QStringLiteral("/uploads/%1/commit").arg(encodeUploadIdSegment(uploadId));
    const RawHttpResponse raw = executeRequest(
        "POST",
        m_ActiveHost,
        m_ActivePort,
        subPath,
        QString(),
        QByteArrayLiteral("application/json; charset=utf-8"),
        QJsonDocument(payload).toJson(QJsonDocument::Compact),
        timeoutMs,
        false,
        cancelFlag);

    if (!raw.transportOk) {
        resp.error = raw.transportError;
        return resp;
    }

    if (raw.httpStatus != 200 && raw.httpStatus != 201) {
        resp.error = parseHttpError(raw.httpStatus, raw.body);
        return resp;
    }

    QJsonObject obj;
    QString parseErr;
    if (!parseJsonObject(raw.body, &obj, &parseErr)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = parseErr;
        return resp;
    }

    resp.state = obj.value(QStringLiteral("state")).toString();
    if (resp.state != QLatin1String("committed")) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Commit response state is not 'committed'");
        return resp;
    }

    if (!Protocol::parseUint64DecimalString(obj.value(QStringLiteral("size")), &resp.size)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Commit response missing valid size string");
        return resp;
    }

    resp.mappingId = obj.value(QStringLiteral("mappingId")).toString();
    resp.finalPath = obj.value(QStringLiteral("finalPath")).toString();
    resp.sha256 = obj.value(QStringLiteral("sha256")).toString();
    if (resp.finalPath.isEmpty() || !Protocol::isSha256HexLower(resp.sha256)) {
        resp.error.kind = CompanionErrorKind::ProtocolError;
        resp.error.message = QStringLiteral("Commit response missing valid finalPath or sha256");
        return resp;
    }

    resp.ok = true;
    return resp;
}

CancelUploadResponse QtUploadCompanionClient::cancelUpload(
    const QString& uploadId,
    int timeoutMs,
    const std::shared_ptr<std::atomic_bool>& cancelFlag)
{
    CancelUploadResponse resp;

    if (!hasActiveEndpoint()) {
        resp.error.kind = CompanionErrorKind::NetworkError;
        resp.error.message = QStringLiteral("Companion endpoint not probed before cancelUpload");
        return resp;
    }

    if (uploadId.isEmpty()) {
        resp.error.kind = CompanionErrorKind::BadRequest;
        resp.error.message = QStringLiteral("uploadId must not be empty");
        return resp;
    }

    const QString subPath = QStringLiteral("/uploads/%1").arg(encodeUploadIdSegment(uploadId));
    const RawHttpResponse raw = executeRequest(
        "DELETE",
        m_ActiveHost,
        m_ActivePort,
        subPath,
        QString(),
        QByteArray(),
        QByteArray(),
        timeoutMs,
        false,
        cancelFlag);

    if (!raw.transportOk) {
        resp.error = raw.transportError;
        return resp;
    }

    if (raw.httpStatus == 204) {
        resp.ok = true;
        return resp;
    }

    resp.error = parseHttpError(raw.httpStatus, raw.body);
    if (raw.httpStatus == 409 && resp.error.code == QLatin1String("already_committed")) {
        resp.alreadyCommitted = true;
        resp.state = resp.error.state.isEmpty() ? QStringLiteral("committed") : resp.error.state;
        resp.finalPath = resp.error.finalPath;
    }
    return resp;
}

UploadCompanionClientFactory QtUploadCompanionClient::productionFactory()
{
    return [](const CompanionHostTarget& target, const CompanionClientIdentity& identity) {
        auto client = std::make_shared<QtUploadCompanionClient>();
        client->bindTarget(target, identity);
        return std::static_pointer_cast<IUploadCompanionClient>(client);
    };
}

} // namespace UploadCompanion
