#include "companionhostsettings.h"
#include "fakeuploadcompanionclient.h"
#include "uploadcompanionclient.h"
#include "uploadqueueengine.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QProcess>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>
#include <QtTest/QtTest>

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <atomic>
#include <memory>

using namespace UploadCompanion;

namespace {

struct EphemeralCertPair
{
    QSslCertificate cert;
    QSslKey key;
    QByteArray certPem;

    bool isValid() const { return !cert.isNull() && !key.isNull(); }
};

EphemeralCertPair generateSelfSignedEcCert(const QString& commonName)
{
    EphemeralCertPair out;

    EVP_PKEY* pkey = EVP_EC_gen("P-256");
    if (!pkey) {
        return out;
    }

    X509* x509 = X509_new();
    if (!x509) {
        EVP_PKEY_free(pkey);
        return out;
    }

    X509_set_version(x509, 2);
    static std::atomic<long> serialCounter{1000};
    ASN1_INTEGER_set(X509_get_serialNumber(x509), serialCounter.fetch_add(1));
    X509_gmtime_adj(X509_getm_notBefore(x509), -60);
    X509_gmtime_adj(X509_getm_notAfter(x509), 86400);
    X509_set_pubkey(x509, pkey);

    X509_NAME* name = X509_get_subject_name(x509);
    const QByteArray cnUtf8 = commonName.toUtf8();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8,
                               reinterpret_cast<const unsigned char*>(cnUtf8.constData()),
                               cnUtf8.size(), -1, 0);
    X509_set_issuer_name(x509, name);

    if (X509_sign(x509, pkey, EVP_sha256()) == 0) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return out;
    }

    BIO* certBio = BIO_new(BIO_s_mem());
    PEM_write_bio_X509(certBio, x509);
    BUF_MEM* certMem = nullptr;
    BIO_get_mem_ptr(certBio, &certMem);
    out.certPem = QByteArray(certMem->data, static_cast<int>(certMem->length));
    BIO_free(certBio);

    BIO* keyBio = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(keyBio, pkey, nullptr, nullptr, 0, nullptr, nullptr);
    BUF_MEM* keyMem = nullptr;
    BIO_get_mem_ptr(keyBio, &keyMem);
    const QByteArray keyPem(keyMem->data, static_cast<int>(keyMem->length));
    BIO_free(keyBio);

    X509_free(x509);
    EVP_PKEY_free(pkey);

    out.cert = QSslCertificate(out.certPem, QSsl::Pem);
    out.key = QSslKey(keyPem, QSsl::Ec, QSsl::Pem);
    return out;
}

QString sha256FileHex(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    QCryptographicHash h(QCryptographicHash::Sha256);
    QByteArray buf(64 * 1024, Qt::Uninitialized);
    while (!f.atEnd()) {
        const qint64 n = f.read(buf.data(), buf.size());
        if (n <= 0) {
            break;
        }
        h.addData(QByteArrayView(buf.constData(), n));
    }
    return QString::fromLatin1(h.result().toHex()).toLower();
}

bool writeDeterministicFile(const QString& path, quint64 sizeBytes, quint8 seed = 0x3A)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    QByteArray block(256 * 1024, Qt::Uninitialized);
    quint64 remaining = sizeBytes;
    quint64 offset = 0;
    while (remaining > 0) {
        const int n = static_cast<int>(qMin<quint64>(static_cast<quint64>(block.size()), remaining));
        for (int i = 0; i < n; ++i) {
            block[i] = static_cast<char>(((offset + static_cast<quint64>(i)) * 31u + seed) & 0xFFu);
        }
        if (f.write(block.constData(), n) != n) {
            return false;
        }
        offset += static_cast<quint64>(n);
        remaining -= static_cast<quint64>(n);
    }
    f.flush();
    return true;
}

// Real loopback HTTP/1.1 + mTLS companion server built on Qt6 QSslServer.
// Runs in a dedicated QThread so the client under test can execute synchronously
// on the test thread without deadlocking the event loop.
class LoopbackCompanionServer : public QObject
{
    Q_OBJECT

public:
    struct Config
    {
        int protocolVersion = 1;
        QStringList features = Protocol::requiredCoreFeatures();
        QStringList writableMappingIds = {QStringLiteral("m1")};
        quint32 maxChunkBytes = 1024 * 1024;
        QString mappingRevision = QStringLiteral("rev-loopback-1");
        bool requireClientCert = true;
        QSslCertificate allowedClientCert;

        // Fault injections (consumed when triggered unless persistent):
        int inject409OnChunkCall = -1; // 1-based PUT chunk count
        bool inject409Backtrack = false;
        int dropAckOnChunkCall = -1; // 1-based PUT chunk count
        bool dropNextCommitResponse = false;
        bool persistOnDroppedCommit = true;
        bool dropAllStatusRequests = false;
    };

    struct Stats
    {
        std::atomic<int> tlsConnections{0};
        std::atomic<int> httpRequestsReceived{0};
        std::atomic<quint64> httpBodyBytesReceived{0};
        std::atomic<int> capabilityCalls{0};
        std::atomic<int> mkdirCalls{0};
        std::atomic<int> createUploadCalls{0};
        std::atomic<int> putChunkCalls{0};
        std::atomic<int> getStatusCalls{0};
        std::atomic<int> commitCalls{0};
        std::atomic<int> deleteCalls{0};
    };

    LoopbackCompanionServer(const EphemeralCertPair& serverCert,
                            const QString& storageRootDir,
                            const Config& config,
                            QHostAddress bindAddress = QHostAddress::LocalHost)
        : m_ServerCert(serverCert)
        , m_StorageRoot(storageRootDir)
        , m_Config(config)
        , m_BindAddress(bindAddress)
    {
    }

    ~LoopbackCompanionServer() override
    {
        stop();
    }

    bool start()
    {
        m_Thread = new QThread();
        moveToThread(m_Thread);
        bool ok = false;
        QMutex initMutex;
        QWaitCondition initCond;
        bool initDone = false;

        connect(m_Thread, &QThread::started, this, [&]() {
            ok = startInThread();
            QMutexLocker locker(&initMutex);
            initDone = true;
            initCond.wakeOne();
        });

        m_Thread->start();
        {
            QMutexLocker locker(&initMutex);
            while (!initDone) {
                initCond.wait(&initMutex);
            }
        }
        return ok;
    }

    void stop()
    {
        if (!m_Thread) {
            return;
        }
        QMetaObject::invokeMethod(this, [this]() {
            if (m_Server) {
                m_Server->close();
                delete m_Server;
                m_Server = nullptr;
            }
            for (QSslSocket* sock : m_ActiveSockets) {
                sock->abort();
                sock->deleteLater();
            }
            m_ActiveSockets.clear();
        }, Qt::BlockingQueuedConnection);
        m_Thread->quit();
        m_Thread->wait(5000);
        delete m_Thread;
        m_Thread = nullptr;
    }

    quint16 port() const { return m_Port.load(); }
    Stats& stats() { return m_Stats; }

    void updateConfig(const Config& cfg)
    {
        QMutexLocker locker(&m_StateMutex);
        m_Config = cfg;
    }

    QString lastUploadId() const
    {
        QMutexLocker locker(&m_StateMutex);
        return m_LastUploadId;
    }

    QSslCertificate lastSeenClientCert() const
    {
        QMutexLocker locker(&m_StateMutex);
        return m_LastSeenClientCert;
    }

    QString storageRoot() const { return m_StorageRoot; }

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
        QString partFilePath;
        QString finalPath;
        QString sha256;
        QString createRequestId;
        QString commitRequestId;
    };

    struct ConnState
    {
        QByteArray readBuf;
        bool headersParsed = false;
        QByteArray method;
        QByteArray target;
        QHash<QByteArray, QByteArray> headers;
        qint64 contentLength = 0;
    };

    bool startInThread()
    {
        QDir().mkpath(m_StorageRoot);
        m_Server = new QSslServer(this);

        QSslConfiguration sslCfg = QSslConfiguration::defaultConfiguration();
        sslCfg.setProtocol(QSsl::TlsV1_2OrLater);
        sslCfg.setLocalCertificate(m_ServerCert.cert);
        sslCfg.setPrivateKey(m_ServerCert.key);
        sslCfg.setPeerVerifyMode(m_Config.requireClientCert ? QSslSocket::VerifyPeer
                                                            : QSslSocket::VerifyNone);
        m_Server->setSslConfiguration(sslCfg);

        connect(m_Server, &QSslServer::peerVerifyError, this,
                [this](QSslSocket* socket, const QSslError& error) {
                    QMutexLocker locker(&m_StateMutex);
                    const QSslCertificate peer = socket->peerCertificate();
                    if (!m_Config.requireClientCert) {
                        socket->ignoreSslErrors({error});
                        return;
                    }
                    // Enforce strict mTLS allowlist: only self-signed errors on the exact
                    // paired client certificate may be exempted.
                    if (!m_Config.allowedClientCert.isNull() &&
                        peer == m_Config.allowedClientCert &&
                        (error.error() == QSslError::SelfSignedCertificate ||
                         error.error() == QSslError::SelfSignedCertificateInChain ||
                         error.error() == QSslError::UnableToGetLocalIssuerCertificate ||
                         error.error() == QSslError::UnableToVerifyFirstCertificate ||
                         error.error() == QSslError::CertificateUntrusted)) {
                        socket->ignoreSslErrors({error});
                    }
                });

        connect(m_Server, &QSslServer::pendingConnectionAvailable, this, [this]() {
            while (m_Server->hasPendingConnections()) {
                auto* socket = qobject_cast<QSslSocket*>(m_Server->nextPendingConnection());
                if (!socket) {
                    continue;
                }
                ++m_Stats.tlsConnections;
                {
                    QMutexLocker locker(&m_StateMutex);
                    m_LastSeenClientCert = socket->peerCertificate();
                    if (m_Config.requireClientCert &&
                        (m_Config.allowedClientCert.isNull() ||
                         socket->peerCertificate() != m_Config.allowedClientCert)) {
                        socket->abort();
                        socket->deleteLater();
                        continue;
                    }
                }

                m_ActiveSockets.insert(socket);
                auto state = std::make_shared<ConnState>();
                connect(socket, &QSslSocket::disconnected, this, [this, socket]() {
                    m_ActiveSockets.remove(socket);
                    socket->deleteLater();
                });
                connect(socket, &QSslSocket::readyRead, this, [this, socket, state]() {
                    handleSocketData(socket, state);
                });
            }
        });

        if (!m_Server->listen(m_BindAddress, 0)) {
            return false;
        }
        m_Port.store(m_Server->serverPort());
        return true;
    }

    static QByteArray statusReason(int code)
    {
        switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 409: return "Conflict";
        case 410: return "Gone";
        case 413: return "Payload Too Large";
        case 422: return "Unprocessable Entity";
        case 500: return "Internal Server Error";
        default:  return "Error";
        }
    }

    static void writeHttpResponse(QSslSocket* socket, int statusCode, const QByteArray& body,
                                  const QByteArray& contentType = "application/json")
    {
        QByteArray resp;
        resp.append("HTTP/1.1 ");
        resp.append(QByteArray::number(statusCode));
        resp.append(' ');
        resp.append(statusReason(statusCode));
        resp.append("\r\nConnection: keep-alive\r\n");
        if (statusCode != 204) {
            resp.append("Content-Type: ");
            resp.append(contentType);
            resp.append("\r\nContent-Length: ");
            resp.append(QByteArray::number(body.size()));
            resp.append("\r\n\r\n");
            resp.append(body);
        } else {
            resp.append("Content-Length: 0\r\n\r\n");
        }
        socket->write(resp);
        socket->flush();
    }

    static void writeJson(QSslSocket* socket, int statusCode, const QJsonObject& obj)
    {
        writeHttpResponse(socket, statusCode, QJsonDocument(obj).toJson(QJsonDocument::Compact));
    }

    void handleSocketData(QSslSocket* socket, const std::shared_ptr<ConnState>& st)
    {
        st->readBuf.append(socket->readAll());

        for (;;) {
            if (!st->headersParsed) {
                const int headerEnd = st->readBuf.indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const QByteArray headerBlock = st->readBuf.left(headerEnd);
                st->readBuf.remove(0, headerEnd + 4);

                const QList<QByteArray> lines = headerBlock.split('\n');
                if (lines.isEmpty()) {
                    socket->abort();
                    return;
                }
                const QList<QByteArray> reqLine = lines.first().trimmed().split(' ');
                if (reqLine.size() < 2) {
                    socket->abort();
                    return;
                }
                st->method = reqLine.at(0).toUpper();
                st->target = reqLine.at(1);
                st->headers.clear();
                st->contentLength = 0;

                for (int i = 1; i < lines.size(); ++i) {
                    const QByteArray line = lines.at(i).trimmed();
                    const int colon = line.indexOf(':');
                    if (colon > 0) {
                        const QByteArray k = line.left(colon).trimmed().toLower();
                        const QByteArray v = line.mid(colon + 1).trimmed();
                        st->headers.insert(k, v);
                    }
                }
                if (st->headers.contains("content-length")) {
                    st->contentLength = st->headers.value("content-length").toLongLong();
                }
                st->headersParsed = true;
            }

            if (st->readBuf.size() < st->contentLength) {
                return;
            }

            const QByteArray body = st->readBuf.left(st->contentLength);
            st->readBuf.remove(0, st->contentLength);

            const QByteArray method = st->method;
            const QByteArray target = st->target;
            const QHash<QByteArray, QByteArray> headers = st->headers;

            st->headersParsed = false;
            st->contentLength = 0;

            ++m_Stats.httpRequestsReceived;
            m_Stats.httpBodyBytesReceived.fetch_add(static_cast<quint64>(body.size()));

            if (!dispatchRequest(socket, method, target, headers, body)) {
                return; // socket intentionally aborted by fault injection
            }
        }
    }

    QString mappingDirPath(const QString& mappingId) const
    {
        const QString dir = QDir(m_StorageRoot).filePath(mappingId);
        QDir().mkpath(dir);
        return dir;
    }

    QString allocateUniqueFsPath(const QString& mappingId,
                                 const QString& parentPath,
                                 const QString& name,
                                 bool isDir) const
    {
        const QString mapRoot = mappingDirPath(mappingId);
        QString candidateRel = Protocol::joinRelativePath(parentPath, name);
        if (!QFileInfo::exists(QDir(mapRoot).filePath(candidateRel))) {
            return candidateRel;
        }

        QString stem = name;
        QString ext;
        if (!isDir) {
            const int dot = name.lastIndexOf(QLatin1Char('.'));
            if (dot > 0) {
                stem = name.left(dot);
                ext = name.mid(dot);
            }
        }
        for (int i = 1; i < 10000; ++i) {
            const QString renamed = QStringLiteral("%1 (%2)%3").arg(stem).arg(i).arg(ext);
            candidateRel = Protocol::joinRelativePath(parentPath, renamed);
            if (!QFileInfo::exists(QDir(mapRoot).filePath(candidateRel))) {
                return candidateRel;
            }
        }
        return candidateRel;
    }

    bool dispatchRequest(QSslSocket* socket,
                         const QByteArray& method,
                         const QByteArray& rawTarget,
                         const QHash<QByteArray, QByteArray>& headers,
                         const QByteArray& body)
    {
        QMutexLocker locker(&m_StateMutex);

        const QUrl url = QUrl::fromEncoded(rawTarget);
        const QString path = url.path();
        const QUrlQuery query(url);

        // 1. GET /api/v1/companion/capability
        if (method == "GET" && path == QLatin1String("/api/v1/companion/capability")) {
            ++m_Stats.capabilityCalls;
            QJsonObject obj;
            obj.insert(QStringLiteral("version"), m_Config.protocolVersion);
            obj.insert(QStringLiteral("features"), QJsonArray::fromStringList(m_Config.features));
            obj.insert(QStringLiteral("writableMappingIds"),
                       QJsonArray::fromStringList(m_Config.writableMappingIds));
            obj.insert(QStringLiteral("maxChunkBytes"), static_cast<int>(m_Config.maxChunkBytes));
            QJsonObject limits;
            limits.insert(QStringLiteral("maxFileSizeBytes"), QStringLiteral("34359738368"));
            limits.insert(QStringLiteral("maxConcurrentUploadsPerClient"), 2);
            limits.insert(QStringLiteral("maxConcurrentUploadsGlobal"), 4);
            limits.insert(QStringLiteral("idleTimeoutSec"), 60);
            limits.insert(QStringLiteral("sessionMaxLifetimeSec"), 86400);
            obj.insert(QStringLiteral("limits"), limits);
            obj.insert(QStringLiteral("mappingRevision"), m_Config.mappingRevision);
            writeJson(socket, 200, obj);
            return true;
        }

        // 2. POST /api/v1/companion/mkdir
        if (method == "POST" && path == QLatin1String("/api/v1/companion/mkdir")) {
            ++m_Stats.mkdirCalls;
            const QJsonObject req = QJsonDocument::fromJson(body).object();
            const QString mappingId = req.value(QStringLiteral("mappingId")).toString();
            const QString parentPath = req.value(QStringLiteral("parentPath")).toString();
            const QString name = req.value(QStringLiteral("name")).toString();
            const QString requestId = req.value(QStringLiteral("requestId")).toString();
            const QString onConflict = req.value(QStringLiteral("onConflict")).toString();

            if (!m_Config.writableMappingIds.contains(mappingId)) {
                writeJson(socket, 403, {{QStringLiteral("code"), QStringLiteral("mapping_not_writable")},
                                        {QStringLiteral("retryable"), false}});
                return true;
            }
            if (m_MkdirReceipts.contains(requestId)) {
                writeJson(socket, 200, m_MkdirReceipts.value(requestId));
                return true;
            }

            const QString mapRoot = mappingDirPath(mappingId);
            const QString desiredRel = Protocol::joinRelativePath(parentPath, name);
            const QString desiredAbs = QDir(mapRoot).filePath(desiredRel);

            QString finalRel = desiredRel;
            bool created = true;
            if (QFileInfo::exists(desiredAbs)) {
                if (onConflict == QLatin1String("fail")) {
                    writeJson(socket, 409, {{QStringLiteral("code"), QStringLiteral("name_conflict")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }
                if (onConflict == QLatin1String("reuse")) {
                    created = false;
                } else {
                    finalRel = allocateUniqueFsPath(mappingId, parentPath, name, true);
                }
            }

            if (created) {
                QDir().mkpath(QDir(mapRoot).filePath(finalRel));
            }
            QJsonObject resp;
            resp.insert(QStringLiteral("path"), finalRel);
            resp.insert(QStringLiteral("created"), created);
            m_MkdirReceipts.insert(requestId, resp);
            writeJson(socket, created ? 201 : 200, resp);
            return true;
        }

        // 3. POST /api/v1/companion/uploads
        if (method == "POST" && path == QLatin1String("/api/v1/companion/uploads")) {
            ++m_Stats.createUploadCalls;
            const QJsonObject req = QJsonDocument::fromJson(body).object();
            const QString mappingId = req.value(QStringLiteral("mappingId")).toString();
            const QString parentPath = req.value(QStringLiteral("parentPath")).toString();
            const QString name = req.value(QStringLiteral("name")).toString();
            const QString requestId = req.value(QStringLiteral("requestId")).toString();
            const QString conflictPolicy = req.value(QStringLiteral("conflictPolicy")).toString();
            quint64 size = 0;
            if (!Protocol::parseUint64DecimalString(req.value(QStringLiteral("size")), &size)) {
                writeJson(socket, 400, {{QStringLiteral("code"), QStringLiteral("invalid_size")},
                                        {QStringLiteral("retryable"), false}});
                return true;
            }

            if (!m_Config.writableMappingIds.contains(mappingId)) {
                writeJson(socket, 403, {{QStringLiteral("code"), QStringLiteral("mapping_not_writable")},
                                        {QStringLiteral("retryable"), false}});
                return true;
            }

            UploadSession s;
            s.id = QStringLiteral("srv-up-%1").arg(m_NextSessionSeq++);
            s.mappingId = mappingId;
            s.parentPath = parentPath;
            s.name = name;
            s.conflictPolicy = conflictPolicy;
            s.declaredSize = size;
            s.createRequestId = requestId;
            const QString partDir = QDir(m_StorageRoot).filePath(QStringLiteral(".parts"));
            QDir().mkpath(partDir);
            s.partFilePath = QDir(partDir).filePath(QStringLiteral(".moonlight-upload.%1.part").arg(s.id));
            QFile partFile(s.partFilePath);
            if (partFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                partFile.close();
            }

            m_Sessions.insert(s.id, s);
            m_LastUploadId = s.id;

            QJsonObject resp;
            resp.insert(QStringLiteral("id"), s.id);
            resp.insert(QStringLiteral("nextOffset"), QStringLiteral("0"));
            resp.insert(QStringLiteral("maxChunkBytes"), static_cast<int>(m_Config.maxChunkBytes));
            resp.insert(QStringLiteral("expiresInSec"), 60);
            writeJson(socket, 201, resp);
            return true;
        }

        // Routes under /api/v1/companion/uploads/{id}...
        const QString uploadPrefix = QStringLiteral("/api/v1/companion/uploads/");
        if (path.startsWith(uploadPrefix)) {
            const QString tail = path.mid(uploadPrefix.size());
            const QStringList parts = tail.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            if (parts.isEmpty()) {
                writeJson(socket, 404, {{QStringLiteral("code"), QStringLiteral("not_found")},
                                        {QStringLiteral("retryable"), false}});
                return true;
            }
            const QString uploadId = parts.at(0);

            // 4. PUT /api/v1/companion/uploads/{id}/chunks?offset=N
            if (method == "PUT" && parts.size() == 2 && parts.at(1) == QLatin1String("chunks")) {
                const int callNum = ++m_Stats.putChunkCalls;
                auto it = m_Sessions.find(uploadId);
                if (it == m_Sessions.end()) {
                    writeJson(socket, 404, {{QStringLiteral("code"), QStringLiteral("not_found")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }
                UploadSession& s = it.value();

                if (headers.value("content-type").toLower() != "application/octet-stream" ||
                    body.isEmpty() ||
                    static_cast<quint32>(body.size()) > m_Config.maxChunkBytes) {
                    writeJson(socket, 400, {{QStringLiteral("code"), QStringLiteral("invalid_chunk")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }

                bool okOffset = false;
                const quint64 offset = query.queryItemValue(QStringLiteral("offset")).toULongLong(&okOffset, 10);
                if (!okOffset) {
                    writeJson(socket, 400, {{QStringLiteral("code"), QStringLiteral("invalid_offset")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }

                // Optional fault injection: return 409 offset_mismatch with authoritative nextOffset.
                if (m_Config.inject409OnChunkCall == callNum) {
                    m_Config.inject409OnChunkCall = -1;
                    if (!m_Config.inject409Backtrack) {
                        // Simulate server already persisted this chunk earlier, so authoritative nextOffset is ahead.
                        QFile pf(s.partFilePath);
                        if (pf.open(QIODevice::ReadWrite)) {
                            pf.seek(static_cast<qint64>(s.nextOffset));
                            pf.write(body);
                            pf.flush();
                            s.nextOffset += static_cast<quint64>(body.size());
                        }
                    }
                    writeJson(socket, 409,
                              {{QStringLiteral("code"), QStringLiteral("offset_mismatch")},
                               {QStringLiteral("retryable"), true},
                               {QStringLiteral("nextOffset"), Protocol::formatUint64DecimalString(s.nextOffset)}});
                    return true;
                }

                if (offset != s.nextOffset) {
                    writeJson(socket, 409,
                              {{QStringLiteral("code"), QStringLiteral("offset_mismatch")},
                               {QStringLiteral("retryable"), true},
                               {QStringLiteral("nextOffset"), Protocol::formatUint64DecimalString(s.nextOffset)}});
                    return true;
                }

                QFile pf(s.partFilePath);
                if (!pf.open(QIODevice::ReadWrite) || !pf.seek(static_cast<qint64>(offset)) ||
                    pf.write(body) != body.size()) {
                    writeJson(socket, 500, {{QStringLiteral("code"), QStringLiteral("io_error")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }
                pf.flush();
                s.nextOffset += static_cast<quint64>(body.size());

                // Optional fault injection: drop ACK after writing chunk (hold socket silent
                // until client's chunk idle timeout fires, exercising GET /uploads/{id} recovery).
                if (m_Config.dropAckOnChunkCall == callNum) {
                    m_Config.dropAckOnChunkCall = -1;
                    return false;
                }

                writeJson(socket, 200,
                          {{QStringLiteral("nextOffset"), Protocol::formatUint64DecimalString(s.nextOffset)}});
                return true;
            }

            // 5. GET /api/v1/companion/uploads/{id}
            if (method == "GET" && parts.size() == 1) {
                ++m_Stats.getStatusCalls;
                if (m_Config.dropAllStatusRequests) {
                    socket->abort();
                    return false;
                }
                auto it = m_Sessions.find(uploadId);
                if (it == m_Sessions.end()) {
                    writeJson(socket, 404, {{QStringLiteral("code"), QStringLiteral("not_found")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }
                const UploadSession& s = it.value();
                QJsonObject resp;
                resp.insert(QStringLiteral("state"), s.state);
                resp.insert(QStringLiteral("nextOffset"), Protocol::formatUint64DecimalString(s.nextOffset));
                resp.insert(QStringLiteral("mappingId"), s.mappingId);
                resp.insert(QStringLiteral("size"), Protocol::formatUint64DecimalString(s.declaredSize));
                if (!s.finalPath.isEmpty()) {
                    resp.insert(QStringLiteral("finalPath"), s.finalPath);
                }
                if (!s.sha256.isEmpty()) {
                    resp.insert(QStringLiteral("sha256"), s.sha256);
                }
                writeJson(socket, 200, resp);
                return true;
            }

            // 6. POST /api/v1/companion/uploads/{id}/commit
            if (method == "POST" && parts.size() == 2 && parts.at(1) == QLatin1String("commit")) {
                ++m_Stats.commitCalls;
                auto it = m_Sessions.find(uploadId);
                if (it == m_Sessions.end()) {
                    writeJson(socket, 404, {{QStringLiteral("code"), QStringLiteral("not_found")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }
                UploadSession& s = it.value();
                const QJsonObject req = QJsonDocument::fromJson(body).object();
                quint64 reqSize = 0;
                const QString reqSha = req.value(QStringLiteral("sha256")).toString().toLower();
                const QString reqId = req.value(QStringLiteral("requestId")).toString();
                if (!Protocol::parseUint64DecimalString(req.value(QStringLiteral("size")), &reqSize)) {
                    writeJson(socket, 400, {{QStringLiteral("code"), QStringLiteral("invalid_size")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }

                if (s.state == QLatin1String("committed")) {
                    if (s.commitRequestId == reqId) {
                        writeJson(socket, 200,
                                  {{QStringLiteral("state"), QStringLiteral("committed")},
                                   {QStringLiteral("mappingId"), s.mappingId},
                                   {QStringLiteral("finalPath"), s.finalPath},
                                   {QStringLiteral("size"), Protocol::formatUint64DecimalString(s.declaredSize)},
                                   {QStringLiteral("sha256"), s.sha256}});
                        return true;
                    }
                    writeJson(socket, 409, {{QStringLiteral("code"), QStringLiteral("already_committed")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }

                const QString actualSha = sha256FileHex(s.partFilePath);
                const quint64 actualSize = static_cast<quint64>(QFileInfo(s.partFilePath).size());
                if (actualSize != reqSize || s.declaredSize != reqSize || actualSha != reqSha) {
                    writeJson(socket, 422, {{QStringLiteral("code"), QStringLiteral("integrity_mismatch")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }

                const bool dropCommit = m_Config.dropNextCommitResponse;
                if (dropCommit) {
                    m_Config.dropNextCommitResponse = false;
                    if (!m_Config.persistOnDroppedCommit) {
                        socket->abort();
                        return false;
                    }
                }

                const QString mapRoot = mappingDirPath(s.mappingId);
                const QString finalRel = allocateUniqueFsPath(s.mappingId, s.parentPath, s.name, false);
                const QString finalAbs = QDir(mapRoot).filePath(finalRel);
                QDir().mkpath(QFileInfo(finalAbs).absolutePath());
                if (!QFile::rename(s.partFilePath, finalAbs)) {
                    writeJson(socket, 500, {{QStringLiteral("code"), QStringLiteral("rename_failed")},
                                            {QStringLiteral("retryable"), false}});
                    return true;
                }

                s.state = QStringLiteral("committed");
                s.finalPath = finalRel;
                s.sha256 = actualSha;
                s.commitRequestId = reqId;

                if (dropCommit) {
                    socket->abort();
                    return false;
                }

                writeJson(socket, 201,
                          {{QStringLiteral("state"), QStringLiteral("committed")},
                           {QStringLiteral("mappingId"), s.mappingId},
                           {QStringLiteral("finalPath"), s.finalPath},
                           {QStringLiteral("size"), Protocol::formatUint64DecimalString(s.declaredSize)},
                           {QStringLiteral("sha256"), s.sha256}});
                return true;
            }

            // 7. DELETE /api/v1/companion/uploads/{id}
            if (method == "DELETE" && parts.size() == 1) {
                ++m_Stats.deleteCalls;
                auto it = m_Sessions.find(uploadId);
                if (it == m_Sessions.end()) {
                    writeHttpResponse(socket, 204, QByteArray());
                    return true;
                }
                UploadSession& s = it.value();
                if (s.state == QLatin1String("committed")) {
                    writeJson(socket, 409,
                              {{QStringLiteral("code"), QStringLiteral("already_committed")},
                               {QStringLiteral("retryable"), false},
                               {QStringLiteral("state"), QStringLiteral("committed")},
                               {QStringLiteral("finalPath"), s.finalPath}});
                    return true;
                }
                s.state = QStringLiteral("cancelled");
                QFile::remove(s.partFilePath);
                writeHttpResponse(socket, 204, QByteArray());
                return true;
            }
        }

        writeJson(socket, 404, {{QStringLiteral("code"), QStringLiteral("unknown_endpoint")},
                                {QStringLiteral("retryable"), false}});
        return true;
    }

    EphemeralCertPair m_ServerCert;
    QString m_StorageRoot;
    QHostAddress m_BindAddress;
    mutable QMutex m_StateMutex;
    Config m_Config;
    Stats m_Stats;

    QThread* m_Thread = nullptr;
    QSslServer* m_Server = nullptr;
    QSet<QSslSocket*> m_ActiveSockets;
    std::atomic<quint16> m_Port{0};

    QHash<QString, UploadSession> m_Sessions;
    QHash<QString, QJsonObject> m_MkdirReceipts;
    QString m_LastUploadId;
    QSslCertificate m_LastSeenClientCert;
    quint64 m_NextSessionSeq = 1;
};

// Local blackhole TCP server: accepts connections and intentionally never replies.
class BlackholeTcpServer : public QObject
{
    Q_OBJECT

public:
    BlackholeTcpServer() = default;
    ~BlackholeTcpServer() override { stop(); }

    bool start()
    {
        m_Thread = new QThread();
        moveToThread(m_Thread);
        bool ok = false;
        QMutex m;
        QWaitCondition cv;
        bool ready = false;
        connect(m_Thread, &QThread::started, this, [&]() {
            m_Server = new QTcpServer(this);
            connect(m_Server, &QTcpServer::newConnection, this, [this]() {
                while (m_Server->hasPendingConnections()) {
                    QTcpSocket* s = m_Server->nextPendingConnection();
                    m_HeldSockets.append(s);
                }
            });
            ok = m_Server->listen(QHostAddress::LocalHost, 0);
            if (ok) {
                m_Port.store(m_Server->serverPort());
            }
            QMutexLocker l(&m);
            ready = true;
            cv.wakeOne();
        });
        m_Thread->start();
        QMutexLocker l(&m);
        while (!ready) {
            cv.wait(&m);
        }
        return ok;
    }

    void stop()
    {
        if (!m_Thread) return;
        QMetaObject::invokeMethod(this, [this]() {
            for (QTcpSocket* s : m_HeldSockets) {
                s->abort();
                s->deleteLater();
            }
            m_HeldSockets.clear();
            if (m_Server) {
                m_Server->close();
                delete m_Server;
                m_Server = nullptr;
            }
        }, Qt::BlockingQueuedConnection);
        m_Thread->quit();
        m_Thread->wait(5000);
        delete m_Thread;
        m_Thread = nullptr;
    }

    quint16 port() const { return m_Port.load(); }

private:
    QThread* m_Thread = nullptr;
    QTcpServer* m_Server = nullptr;
    QList<QTcpSocket*> m_HeldSockets;
    std::atomic<quint16> m_Port{0};
};

CompanionHostTarget makeTarget(const QString& uuid,
                               quint64 gen,
                               const QSslCertificate& serverCert,
                               const QString& host,
                               quint16 port)
{
    CompanionHostTarget t;
    t.hostUuid = uuid;
    t.generation = gen;
    t.serverCert = serverCert;
    t.port = port;
    t.candidates.append(CompanionEndpointCandidate{host, port, false});
    return t;
}

} // namespace

class Rc5UploadTransportTest : public QObject
{
    Q_OBJECT

private:
    EphemeralCertPair m_ServerCertA;
    EphemeralCertPair m_ServerCertB;
    EphemeralCertPair m_ClientCertPaired;
    EphemeralCertPair m_ClientCertUnpaired;

private slots:
    void initTestCase()
    {
        QVERIFY2(QSslSocket::supportsSsl(), "Qt SSL backend is unavailable (check OpenSSL DLLs in PATH)");
        m_ServerCertA = generateSelfSignedEcCert(QStringLiteral("rc5-server-a"));
        m_ServerCertB = generateSelfSignedEcCert(QStringLiteral("rc5-server-b"));
        m_ClientCertPaired = generateSelfSignedEcCert(QStringLiteral("rc5-client-paired"));
        m_ClientCertUnpaired = generateSelfSignedEcCert(QStringLiteral("rc5-client-unpaired"));

        QVERIFY2(m_ServerCertA.isValid(), "Failed to generate ephemeral Server A cert/key");
        QVERIFY2(m_ServerCertB.isValid(), "Failed to generate ephemeral Server B cert/key");
        QVERIFY2(m_ClientCertPaired.isValid(), "Failed to generate ephemeral Paired Client cert/key");
        QVERIFY2(m_ClientCertUnpaired.isValid(), "Failed to generate ephemeral Unpaired Client cert/key");
        QVERIFY(m_ServerCertA.cert != m_ServerCertB.cert);
        QVERIFY(m_ClientCertPaired.cert != m_ClientCertUnpaired.cert);
    }

    // 1. 正确 pin + mTLS 握手、capability 校验（未知 major / 缺核心 feature 禁写）、IPv6 URL
    void testMtlsHandshakeAndCapabilityValidation()
    {
        QTemporaryDir rootDir;
        QVERIFY(rootDir.isValid());

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        cfg.writableMappingIds = {QStringLiteral("m1"), QStringLiteral("m2")};
        cfg.maxChunkBytes = 512 * 1024;
        cfg.mappingRevision = QStringLiteral("rev-42");

        LoopbackCompanionServer server(m_ServerCertA, rootDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        const CompanionClientIdentity pairedId{m_ClientCertPaired.cert, m_ClientCertPaired.key};
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          pairedId);

        const CapabilityResponse cap = client.probeCapability();
        QVERIFY2(cap.ok, qPrintable(cap.error.message));
        QCOMPARE(cap.version, 1);
        QVERIFY(cap.isWritableProtocolCompatible);
        QCOMPARE(cap.writableMappingIds, QStringList({QStringLiteral("m1"), QStringLiteral("m2")}));
        QCOMPARE(cap.maxChunkBytes, static_cast<quint32>(512 * 1024));
        QCOMPARE(cap.limits.maxFileSizeBytes, 34359738368ull);
        QCOMPARE(cap.limits.maxConcurrentUploadsPerClient, 2);
        QCOMPARE(cap.limits.maxConcurrentUploadsGlobal, 4);
        QCOMPARE(cap.limits.idleTimeoutSec, 60);
        QCOMPARE(cap.limits.sessionMaxLifetimeSec, 86400);
        QCOMPARE(cap.mappingRevision, QStringLiteral("rev-42"));
        QVERIFY(cap.isMappingWritable(QStringLiteral("m1")));
        QVERIFY(!cap.isMappingWritable(QStringLiteral("m-readonly")));
        QCOMPARE(server.lastSeenClientCert(), m_ClientCertPaired.cert);

        // Unpaired client certificate must be rejected by server mTLS handshake.
        QtUploadCompanionClient unpairedClient;
        const CompanionClientIdentity unpairedId{m_ClientCertUnpaired.cert, m_ClientCertUnpaired.key};
        unpairedClient.bindTarget(makeTarget(QStringLiteral("host-a"), 2, m_ServerCertA.cert,
                                             QStringLiteral("127.0.0.1"), server.port()),
                                  unpairedId);
        const int reqsBeforeUnpaired = server.stats().httpRequestsReceived.load();
        const CapabilityResponse unpairedResp = unpairedClient.probeCapability();
        QVERIFY(!unpairedResp.ok);
        QCOMPARE(server.stats().httpRequestsReceived.load(), reqsBeforeUnpaired);

        // Unknown major version -> must refuse write capability.
        cfg.protocolVersion = 2;
        server.updateConfig(cfg);
        const CapabilityResponse v2Cap = client.probeCapability();
        QVERIFY(!v2Cap.ok);
        QVERIFY(!v2Cap.isWritableProtocolCompatible);
        QVERIFY(v2Cap.writableMappingIds.isEmpty());
        QCOMPARE(v2Cap.error.kind, CompanionErrorKind::ProtocolError);

        // Missing core feature ("commit_sha256") -> must refuse write capability.
        cfg.protocolVersion = 1;
        cfg.features = {QStringLiteral("capability"), QStringLiteral("mkdir"),
                        QStringLiteral("chunked_upload"), QStringLiteral("cancel")};
        server.updateConfig(cfg);
        const CapabilityResponse missingFeatCap = client.probeCapability();
        QVERIFY(!missingFeatCap.ok);
        QVERIFY(!missingFeatCap.isWritableProtocolCompatible);
        QVERIFY(missingFeatCap.writableMappingIds.isEmpty());
        QCOMPARE(missingFeatCap.error.kind, CompanionErrorKind::ProtocolError);

        // IPv6 host URL formatting via QUrl::setHost (both bare ::1 and bracketed [::1]).
        const QUrl v6Bare = Protocol::buildEndpointUrl(QStringLiteral("::1"), 48021, QStringLiteral("/capability"));
        const QUrl v6Bracket = Protocol::buildEndpointUrl(QStringLiteral("[::1]"), 48021, QStringLiteral("/capability"));
        QVERIFY(v6Bare.isValid());
        QVERIFY(v6Bracket.isValid());
        QCOMPARE(v6Bare.toString(), QStringLiteral("https://[::1]:48021/api/v1/companion/capability"));
        QCOMPARE(v6Bracket.toString(), QStringLiteral("https://[::1]:48021/api/v1/companion/capability"));

        // Optional real IPv6 loopback handshake if host supports ::1.
        cfg.features = Protocol::requiredCoreFeatures();
        LoopbackCompanionServer ipv6Server(m_ServerCertA, rootDir.path(), cfg, QHostAddress::LocalHostIPv6);
        if (ipv6Server.start()) {
            QtUploadCompanionClient v6Client;
            v6Client.bindTarget(makeTarget(QStringLiteral("host-v6"), 3, m_ServerCertA.cert,
                                           QStringLiteral("[::1]"), ipv6Server.port()),
                                pairedId);
            const CapabilityResponse v6Cap = v6Client.probeCapability();
            QVERIFY2(v6Cap.ok, qPrintable(v6Cap.error.message));
            QCOMPARE(v6Cap.selectedHost, QStringLiteral("::1"));
        }
    }

    // 2. 错服务端 pin 在发任何 HTTP 正文前中止（服务端收到的 HTTP 请求数和正文数均为 0！）
    void testWrongServerPinAbortsBeforeHttpBody()
    {
        QTemporaryDir rootDir;
        QVERIFY(rootDir.isValid());

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        // Server presents ServerCertB, while client pins ServerCertA.
        LoopbackCompanionServer serverB(m_ServerCertB, rootDir.path(), cfg);
        QVERIFY(serverB.start());

        QtUploadCompanionClient client;
        const CompanionClientIdentity pairedId{m_ClientCertPaired.cert, m_ClientCertPaired.key};
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 10, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), serverB.port()),
                          pairedId);

        const CapabilityResponse cap = client.probeCapability();
        QVERIFY(!cap.ok);
        QCOMPARE(cap.error.kind, CompanionErrorKind::TlsPinMismatch);
        QCOMPARE(serverB.stats().httpRequestsReceived.load(), 0);
        QCOMPARE(serverB.stats().httpBodyBytesReceived.load(), static_cast<quint64>(0));

        // Attempt a PUT chunk with a 64 KiB payload: must abort before sending any HTTP body.
        const QByteArray sensitivePayload(64 * 1024, 'S');
        const PutChunkResponse putResp = client.uploadChunk(QStringLiteral("up-1"), 0, sensitivePayload);
        QVERIFY(!putResp.ok);
        QCOMPARE(putResp.error.kind, CompanionErrorKind::TlsPinMismatch);
        QCOMPARE(serverB.stats().httpRequestsReceived.load(), 0);
        QCOMPARE(serverB.stats().httpBodyBytesReceived.load(), static_cast<quint64>(0));
    }

    // 3. 跨主机复用 client 时清连接池、绝不串用旧主机 pin
    void testCrossHostReuseClearsConnectionCache()
    {
        QTemporaryDir rootA;
        QTemporaryDir rootB;
        QVERIFY(rootA.isValid() && rootB.isValid());

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        LoopbackCompanionServer serverA(m_ServerCertA, rootA.path(), cfg);
        LoopbackCompanionServer serverB(m_ServerCertB, rootB.path(), cfg);
        QVERIFY(serverA.start());
        QVERIFY(serverB.start());

        QtUploadCompanionClient client;
        const CompanionClientIdentity pairedId{m_ClientCertPaired.cert, m_ClientCertPaired.key};

        // Warm up persistent keep-alive TLS connection to Host A.
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), serverA.port()),
                          pairedId);
        const CapabilityResponse capA = client.probeCapability();
        QVERIFY2(capA.ok, qPrintable(capA.error.message));
        const int serverAReqsAfterFirst = serverA.stats().httpRequestsReceived.load();
        QCOMPARE(serverAReqsAfterFirst, 1);

        // Switch the SAME client instance to Host B (with ServerCertB) pointing to Server B -> succeeds.
        client.bindTarget(makeTarget(QStringLiteral("host-b"), 2, m_ServerCertB.cert,
                                     QStringLiteral("127.0.0.1"), serverB.port()),
                          pairedId);
        const CapabilityResponse capB = client.probeCapability();
        QVERIFY2(capB.ok, qPrintable(capB.error.message));
        QCOMPARE(serverB.stats().httpRequestsReceived.load(), 1);

        // Re-warm Host A connection.
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 3, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), serverA.port()),
                          pairedId);
        QVERIFY(client.probeCapability().ok);
        const int serverAReqsAfterWarmup = serverA.stats().httpRequestsReceived.load();
        QCOMPARE(serverAReqsAfterWarmup, 2);

        // Now bind Host B's pin (ServerCertB) to Server A's exact host:port!
        // Because bindTarget clears the connection cache, it MUST NOT reuse Host A's cached TLS socket.
        client.bindTarget(makeTarget(QStringLiteral("host-b"), 4, m_ServerCertB.cert,
                                     QStringLiteral("127.0.0.1"), serverA.port()),
                          pairedId);
        const CapabilityResponse mismatch = client.probeCapability();
        QVERIFY(!mismatch.ok);
        QCOMPARE(mismatch.error.kind, CompanionErrorKind::TlsPinMismatch);
        QCOMPARE(serverA.stats().httpRequestsReceived.load(), serverAReqsAfterWarmup);
    }

    // 4. 0 字节文件、中文名多文件真实环回 mTLS 上传与 SHA-256 校验
    void testZeroByteAndChineseMultiFileUpload()
    {
        QTemporaryDir srcDir;
        QTemporaryDir srvDir;
        QVERIFY(srcDir.isValid() && srvDir.isValid());

        const QString zeroPath = QDir(srcDir.path()).filePath(QStringLiteral("空文件.txt"));
        const QString cn1Path = QDir(srcDir.path()).filePath(QStringLiteral("测试报告_2026.txt"));
        const QString cn2Path = QDir(srcDir.path()).filePath(QStringLiteral("中文 文件 (甲).bin"));
        QVERIFY(writeDeterministicFile(zeroPath, 0));
        QVERIFY(writeDeterministicFile(cn1Path, 37 * 1024 + 19, 0x11));
        QVERIFY(writeDeterministicFile(cn2Path, 190 * 1024 + 5, 0x77));

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        cfg.maxChunkBytes = 64 * 1024;
        LoopbackCompanionServer server(m_ServerCertA, srvDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});
        const CapabilityResponse cap = client.probeCapability();
        QVERIFY(cap.ok);

        UploadQueueEngine engine;
        UploadTaskRequest req;
        req.taskId = QStringLiteral("task-zero-cn");
        req.generation = 1;
        req.mappingId = QStringLiteral("m1");
        req.mappingRevision = cap.mappingRevision;
        req.maxChunkBytes = cap.maxChunkBytes;
        req.localPaths = {zeroPath, cn1Path, cn2Path};

        const UploadTaskResult res = engine.executeTask(client, req);
        QCOMPARE(res.finalState, UploadItemState::Committed);
        QCOMPARE(res.filesCommitted, 3);
        QCOMPARE(res.itemsFailed, 0);

        const QString mapRoot = QDir(srvDir.path()).filePath(QStringLiteral("m1"));
        const QString zeroRemote = QDir(mapRoot).filePath(QStringLiteral("空文件.txt"));
        const QString cn1Remote = QDir(mapRoot).filePath(QStringLiteral("测试报告_2026.txt"));
        const QString cn2Remote = QDir(mapRoot).filePath(QStringLiteral("中文 文件 (甲).bin"));

        QVERIFY(QFileInfo::exists(zeroRemote));
        QCOMPARE(QFileInfo(zeroRemote).size(), static_cast<qint64>(0));
        QCOMPARE(sha256FileHex(zeroRemote),
                 QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

        QCOMPARE(sha256FileHex(cn1Remote), sha256FileHex(cn1Path));
        QCOMPARE(sha256FileHex(cn2Remote), sha256FileHex(cn2Path));
        QCOMPARE(QFileInfo(cn1Remote).size(), QFileInfo(cn1Path).size());
        QCOMPARE(QFileInfo(cn2Remote).size(), QFileInfo(cn2Path).size());
    }

    // 5. 含空目录多层递归 + 服务端顶层重命名不串目录
    void testNestedDirectoryWithEmptyDirsAndTopLevelRename()
    {
        QTemporaryDir srcDir;
        QTemporaryDir srvDir;
        QVERIFY(srcDir.isValid() && srvDir.isValid());

        const QString topDir = QDir(srcDir.path()).filePath(QStringLiteral("项目资料"));
        const QString emptyChild = QDir(topDir).filePath(QStringLiteral("空子目录"));
        const QString nestedDir = QDir(topDir).filePath(QStringLiteral("二级目录"));
        const QString deepEmpty = QDir(nestedDir).filePath(QStringLiteral("深层空目录"));
        QVERIFY(QDir().mkpath(emptyChild));
        QVERIFY(QDir().mkpath(deepEmpty));

        const QString rootFile = QDir(topDir).filePath(QStringLiteral("根文件.dat"));
        const QString nestedFile = QDir(nestedDir).filePath(QStringLiteral("说明.txt"));
        QVERIFY(writeDeterministicFile(rootFile, 12345, 0x22));
        QVERIFY(writeDeterministicFile(nestedFile, 54321, 0x44));

        // Pre-create an existing directory with the same top-level name on the server
        // so POST /mkdir must rename it to "项目资料 (1)".
        const QString mapRoot = QDir(srvDir.path()).filePath(QStringLiteral("m1"));
        const QString preExistingDir = QDir(mapRoot).filePath(QStringLiteral("项目资料"));
        QVERIFY(QDir().mkpath(preExistingDir));

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        LoopbackCompanionServer server(m_ServerCertA, srvDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});
        QVERIFY(client.probeCapability().ok);

        UploadQueueEngine engine;
        UploadTaskRequest req;
        req.taskId = QStringLiteral("task-nested-rename");
        req.generation = 1;
        req.mappingId = QStringLiteral("m1");
        req.localPaths = {topDir};

        const UploadTaskResult res = engine.executeTask(client, req);
        QCOMPARE(res.finalState, UploadItemState::Committed);
        QCOMPARE(res.directoriesCreated, 4);
        QCOMPARE(res.filesCommitted, 2);

        // Verify ALL directories (including empty ones) and files landed under "项目资料 (1)".
        const QString renamedTop = QDir(mapRoot).filePath(QStringLiteral("项目资料 (1)"));
        QVERIFY(QFileInfo(renamedTop).isDir());
        QVERIFY(QFileInfo(QDir(renamedTop).filePath(QStringLiteral("空子目录"))).isDir());
        QVERIFY(QFileInfo(QDir(renamedTop).filePath(QStringLiteral("二级目录/深层空目录"))).isDir());
        QCOMPARE(sha256FileHex(QDir(renamedTop).filePath(QStringLiteral("根文件.dat"))),
                 sha256FileHex(rootFile));
        QCOMPARE(sha256FileHex(QDir(renamedTop).filePath(QStringLiteral("二级目录/说明.txt"))),
                 sha256FileHex(nestedFile));

        // Verify pre-existing "项目资料" remained completely untouched (no cross-directory leak).
        QVERIFY(QDir(preExistingDir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
    }

    // 6. 流式大文件分块（> 20 MiB），校验 SHA-256 与单次读取缓冲 <= maxChunkBytes、1 块在途
    void testStreamingLargeFileOver20MiB()
    {
        QTemporaryDir srcDir;
        QTemporaryDir srvDir;
        QVERIFY(srcDir.isValid() && srvDir.isValid());

        constexpr quint64 kLargeSize = 21ull * 1024ull * 1024ull + 137ull; // 21 MiB + 137 B
        constexpr quint32 kChunkLimit = 1024u * 1024u;                    // 1 MiB
        const QString largePath = QDir(srcDir.path()).filePath(QStringLiteral("stream_21mib.bin"));
        QVERIFY(writeDeterministicFile(largePath, kLargeSize, 0x5B));
        const QString expectedSha = sha256FileHex(largePath);

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        cfg.maxChunkBytes = kChunkLimit;
        LoopbackCompanionServer server(m_ServerCertA, srvDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});
        QVERIFY(client.probeCapability().ok);

        quint64 lastProgressBytes = 0;
        bool monotonic = true;
        int progressUpdates = 0;

        UploadQueueEngine engine;
        UploadTaskRequest req;
        req.taskId = QStringLiteral("task-large-21mib");
        req.generation = 1;
        req.mappingId = QStringLiteral("m1");
        req.maxChunkBytes = kChunkLimit;
        req.localPaths = {largePath};

        const UploadTaskResult res = engine.executeTask(client, req, [&](const UploadProgressSnapshot& snap) {
            if (snap.bytesConfirmed < lastProgressBytes) {
                monotonic = false;
            }
            lastProgressBytes = snap.bytesConfirmed;
            ++progressUpdates;
        });

        QCOMPARE(res.finalState, UploadItemState::Committed);
        QCOMPARE(res.filesCommitted, 1);
        QCOMPARE(res.bytesConfirmed, kLargeSize);
        QVERIFY(monotonic);
        QVERIFY(progressUpdates >= 22);
        QVERIFY(res.metrics.peakReadBufferBytes <= kChunkLimit);
        QCOMPARE(res.metrics.maxInFlightChunks, 1);
        QCOMPARE(res.metrics.totalChunksSent, static_cast<quint64>(22));

        const QString remoteFile = QDir(srvDir.path()).filePath(QStringLiteral("m1/stream_21mib.bin"));
        QCOMPARE(static_cast<quint64>(QFileInfo(remoteFile).size()), kLargeSize);
        QCOMPARE(sha256FileHex(remoteFile), expectedSha);
    }

    // 7. offset 409 冲突纠正、chunk ACK 丢失对账、commit 幂等与响应丢失后 GET 对账及 PendingVerify
    void testOffset409RecoveryChunkAckLossAndCommitLoss()
    {
        QTemporaryDir srcDir;
        QTemporaryDir srvDir;
        QVERIFY(srcDir.isValid() && srvDir.isValid());

        const QString fileA = QDir(srcDir.path()).filePath(QStringLiteral("conflict_ahead.bin"));
        const QString fileB = QDir(srcDir.path()).filePath(QStringLiteral("conflict_backtrack.bin"));
        const QString fileC = QDir(srcDir.path()).filePath(QStringLiteral("ack_loss.bin"));
        const QString fileD = QDir(srcDir.path()).filePath(QStringLiteral("commit_loss_recovered.bin"));
        const QString fileE = QDir(srcDir.path()).filePath(QStringLiteral("commit_loss_pending.bin"));

        QVERIFY(writeDeterministicFile(fileA, 150 * 1024, 0x10));
        QVERIFY(writeDeterministicFile(fileB, 150 * 1024, 0x20));
        QVERIFY(writeDeterministicFile(fileC, 150 * 1024, 0x30));
        QVERIFY(writeDeterministicFile(fileD, 90 * 1024, 0x40));
        QVERIFY(writeDeterministicFile(fileE, 90 * 1024, 0x50));

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        cfg.maxChunkBytes = 64 * 1024;
        LoopbackCompanionServer server(m_ServerCertA, srvDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});
        QVERIFY(client.probeCapability().ok);
        UploadQueueEngine engine;

        // 7a. 409 offset_mismatch where server authoritative nextOffset is ahead (chunk persisted).
        cfg.inject409OnChunkCall = server.stats().putChunkCalls.load() + 2;
        cfg.inject409Backtrack = false;
        server.updateConfig(cfg);
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-409-ahead");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {fileA};
            const UploadTaskResult res = engine.executeTask(client, req);
            QCOMPARE(res.finalState, UploadItemState::Committed);
            QVERIFY(res.metrics.offsetConflictsResolved >= 1);
            QCOMPARE(sha256FileHex(QDir(srvDir.path()).filePath(QStringLiteral("m1/conflict_ahead.bin"))),
                     sha256FileHex(fileA));
        }

        // 7b. 409 offset_mismatch where server requires retry from earlier offset (backtrack).
        cfg.inject409OnChunkCall = server.stats().putChunkCalls.load() + 2;
        cfg.inject409Backtrack = true;
        server.updateConfig(cfg);
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-409-backtrack");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {fileB};
            const UploadTaskResult res = engine.executeTask(client, req);
            QCOMPARE(res.finalState, UploadItemState::Committed);
            QVERIFY(res.metrics.offsetConflictsResolved >= 1);
            QCOMPARE(sha256FileHex(QDir(srvDir.path()).filePath(QStringLiteral("m1/conflict_backtrack.bin"))),
                     sha256FileHex(fileB));
        }

        // 7c. Chunk ACK dropped on the wire -> GET /uploads/{id} reconciles nextOffset and finishes.
        cfg.inject409OnChunkCall = -1;
        cfg.dropAckOnChunkCall = server.stats().putChunkCalls.load() + 1;
        server.updateConfig(cfg);
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-ack-loss");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.chunkIdleTimeoutMs = 250;
            req.localPaths = {fileC};
            const UploadTaskResult res = engine.executeTask(client, req);
            QCOMPARE(res.finalState, UploadItemState::Committed);
            QVERIFY(res.metrics.statusVerifyCalls >= 1);
            QCOMPARE(sha256FileHex(QDir(srvDir.path()).filePath(QStringLiteral("m1/ack_loss.bin"))),
                     sha256FileHex(fileC));
        }

        // 7d. Commit response dropped after server persisted -> GET /uploads/{id} verifies Committed.
        cfg.dropAckOnChunkCall = -1;
        cfg.dropNextCommitResponse = true;
        cfg.persistOnDroppedCommit = true;
        cfg.dropAllStatusRequests = false;
        server.updateConfig(cfg);
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-commit-loss-recover");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {fileD};
            const UploadTaskResult res = engine.executeTask(client, req);
            QCOMPARE(res.finalState, UploadItemState::Committed);
            QVERIFY(res.metrics.statusVerifyCalls >= 1);
            QCOMPARE(sha256FileHex(QDir(srvDir.path()).filePath(QStringLiteral("m1/commit_loss_recovered.bin"))),
                     sha256FileHex(fileD));
        }

        // Direct commit idempotency check: same requestId returns 200 with committed receipt.
        {
            CreateUploadRequest cr;
            cr.mappingId = QStringLiteral("m1");
            cr.name = QStringLiteral("idempotent_commit.txt");
            cr.size = 0;
            cr.requestId = QStringLiteral("idem-create-1");
            const CreateUploadResponse created = client.createUpload(cr);
            QVERIFY(created.ok);

            CommitUploadRequest cm;
            cm.size = 0;
            cm.sha256 = QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
            cm.requestId = QStringLiteral("idem-commit-1");
            const CommitUploadResponse first = client.commitUpload(created.id, cm);
            const CommitUploadResponse second = client.commitUpload(created.id, cm);
            QVERIFY(first.ok);
            QVERIFY(second.ok);
            QCOMPARE(first.finalPath, second.finalPath);
            QCOMPARE(second.state, QStringLiteral("committed"));
        }

        // 7e. Commit response dropped AND subsequent GET status unreachable -> MUST mark PendingVerify!
        cfg.dropNextCommitResponse = true;
        cfg.persistOnDroppedCommit = true;
        cfg.dropAllStatusRequests = true;
        server.updateConfig(cfg);
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-pending-verify");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.maxVerifyAttempts = 2;
            req.localPaths = {fileE};
            const UploadTaskResult res = engine.executeTask(client, req);
            QCOMPARE(res.finalState, UploadItemState::PendingVerify);
            QCOMPARE(res.error.kind, CompanionErrorKind::PendingVerify);
            QCOMPARE(res.itemsPendingVerify, 1);
            QCOMPARE(res.filesCommitted, 0);
            QCOMPARE(res.metrics.cancelDeletesIssued, 0);
            QVERIFY(res.metrics.statusVerifyCalls >= 2);
        }
    }

    // 8. 源文件传输中途大小变化中止 + 本地 NTFS junction 跳过并报告
    void testSourceFileModifiedMidTransferAndJunctionSkipped()
    {
        QTemporaryDir srcDir;
        QTemporaryDir outsideDir;
        QTemporaryDir srvDir;
        QVERIFY(srcDir.isValid() && outsideDir.isValid() && srvDir.isValid());

        const QString changingFile = QDir(srcDir.path()).filePath(QStringLiteral("mutable.bin"));
        QVERIFY(writeDeterministicFile(changingFile, 192 * 1024, 0x61));

        const QString normalFile = QDir(srcDir.path()).filePath(QStringLiteral("safe_doc.txt"));
        QVERIFY(writeDeterministicFile(normalFile, 4096, 0x62));

        // Create an outside sentinel directory + file, and an NTFS junction inside srcDir.
        const QString sentinelFile = QDir(outsideDir.path()).filePath(QStringLiteral("secret_sentinel.txt"));
        QVERIFY(writeDeterministicFile(sentinelFile, 1024, 0x63));

        const QString junctionPath = QDir(srcDir.path()).filePath(QStringLiteral("link_outside"));
        {
            QProcess proc;
            proc.start(QStringLiteral("cmd.exe"),
                       {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                        QDir::toNativeSeparators(junctionPath),
                        QDir::toNativeSeparators(outsideDir.path())});
            QVERIFY(proc.waitForFinished(5000));
            QCOMPARE(proc.exitCode(), 0);
        }
        QVERIFY(UploadQueueEngine::isReparseOrSymLink(junctionPath));

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        cfg.maxChunkBytes = 64 * 1024;
        LoopbackCompanionServer server(m_ServerCertA, srvDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});
        QVERIFY(client.probeCapability().ok);

        UploadQueueEngine engine;

        // 8a. Modify source file size mid-transfer (after first chunk confirmed) -> must abort + DELETE.
        bool mutated = false;
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-mid-mutate");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {changingFile};
            const UploadTaskResult res = engine.executeTask(client, req, [&](const UploadProgressSnapshot& snap) {
                if (!mutated && snap.bytesConfirmed >= 64 * 1024) {
                    mutated = true;
                    QFile f(changingFile);
                    if (f.open(QIODevice::Append)) {
                        f.write("EXTRA_BYTES_APPENDED_MID_TRANSFER");
                        f.flush();
                    }
                }
            });
            QVERIFY(mutated);
            QCOMPARE(res.finalState, UploadItemState::Failed);
            QCOMPARE(res.error.kind, CompanionErrorKind::LocalFileError);
            QCOMPARE(res.filesCommitted, 0);
            QVERIFY(res.metrics.cancelDeletesIssued >= 1);
            QVERIFY(!QFileInfo::exists(QDir(srvDir.path()).filePath(QStringLiteral("m1/mutable.bin"))));
        }

        // 8b. Upload normal file + junction -> junction must be skipped and reported, normal file committed.
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-skip-junction");
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {junctionPath, normalFile};
            const UploadTaskResult res = engine.executeTask(client, req);
            QCOMPARE(res.finalState, UploadItemState::Committed);
            QCOMPARE(res.filesCommitted, 1);
            QCOMPARE(res.skippedItems.size(), 1);
            QCOMPARE(QDir::cleanPath(res.skippedItems.first().localPath), QDir::cleanPath(junctionPath));
            QVERIFY(!res.skippedItems.first().reason.isEmpty());
            QVERIFY(QFileInfo::exists(QDir(srvDir.path()).filePath(QStringLiteral("m1/safe_doc.txt"))));
            QVERIFY(!QFileInfo::exists(QDir(srvDir.path()).filePath(QStringLiteral("m1/link_outside/secret_sentinel.txt"))));
        }
    }

    // 9. 取消中途调 DELETE 停止上传并保留先前已提交项、409 already_committed、世代切换中断旧任务
    void testCancelMidTransferKeepsCommittedAndGenerationSwitchAborts()
    {
        QTemporaryDir srcDir;
        QTemporaryDir srvDir;
        QVERIFY(srcDir.isValid() && srvDir.isValid());

        const QString firstFile = QDir(srcDir.path()).filePath(QStringLiteral("01_committed.bin"));
        const QString secondFile = QDir(srcDir.path()).filePath(QStringLiteral("02_cancelled.bin"));
        const QString genFile = QDir(srcDir.path()).filePath(QStringLiteral("03_gen_switch.bin"));
        QVERIFY(writeDeterministicFile(firstFile, 32 * 1024, 0x71));
        QVERIFY(writeDeterministicFile(secondFile, 256 * 1024, 0x72));
        QVERIFY(writeDeterministicFile(genFile, 256 * 1024, 0x73));

        LoopbackCompanionServer::Config cfg;
        cfg.allowedClientCert = m_ClientCertPaired.cert;
        cfg.maxChunkBytes = 64 * 1024;
        LoopbackCompanionServer server(m_ServerCertA, srvDir.path(), cfg);
        QVERIFY(server.start());

        QtUploadCompanionClient client;
        client.bindTarget(makeTarget(QStringLiteral("host-a"), 1, m_ServerCertA.cert,
                                     QStringLiteral("127.0.0.1"), server.port()),
                          CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});
        QVERIFY(client.probeCapability().ok);

        UploadQueueEngine engine;
        engine.setActiveGeneration(10);

        // 9a. Cancel during second file after first file is already committed.
        bool cancelTriggered = false;
        const int deletesBefore = server.stats().deleteCalls.load();
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-cancel-mid");
            req.generation = 10;
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {firstFile, secondFile};
            const UploadTaskResult res = engine.executeTask(client, req, [&](const UploadProgressSnapshot& snap) {
                // First file (32 KiB) committed, second file sent at least 1 chunk (64 KiB) -> cancel!
                if (!cancelTriggered && snap.itemsCompleted >= 1 && snap.bytesConfirmed >= (32 + 64) * 1024) {
                    cancelTriggered = true;
                    engine.cancelTask(req.taskId);
                }
            });

            QVERIFY(cancelTriggered);
            QCOMPARE(res.finalState, UploadItemState::Cancelled);
            QCOMPARE(res.filesCommitted, 1);
            QVERIFY(res.metrics.cancelDeletesIssued >= 1);
            QVERIFY(server.stats().deleteCalls.load() > deletesBefore);

            // First committed file MUST remain intact on server; second file MUST NOT exist.
            const QString remoteFirst = QDir(srvDir.path()).filePath(QStringLiteral("m1/01_committed.bin"));
            const QString remoteSecond = QDir(srvDir.path()).filePath(QStringLiteral("m1/02_cancelled.bin"));
            QVERIFY(QFileInfo::exists(remoteFirst));
            QCOMPARE(sha256FileHex(remoteFirst), sha256FileHex(firstFile));
            QVERIFY(!QFileInfo::exists(remoteSecond));
        }

        // DELETE on an already committed uploadId returns 409 already_committed without deleting file.
        {
            CreateUploadRequest cr;
            cr.mappingId = QStringLiteral("m1");
            cr.name = QStringLiteral("keep_after_delete.txt");
            cr.size = 0;
            cr.requestId = QStringLiteral("req-keep-1");
            const CreateUploadResponse created = client.createUpload(cr);
            QVERIFY(created.ok);

            CommitUploadRequest cm;
            cm.size = 0;
            cm.sha256 = QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
            cm.requestId = QStringLiteral("req-keep-commit-1");
            QVERIFY(client.commitUpload(created.id, cm).ok);

            const CancelUploadResponse delCommitted = client.cancelUpload(created.id);
            QVERIFY(!delCommitted.ok);
            QVERIFY(delCommitted.alreadyCommitted);
            QCOMPARE(delCommitted.state, QStringLiteral("committed"));
            QCOMPARE(delCommitted.finalPath, QStringLiteral("keep_after_delete.txt"));
            QVERIFY(QFileInfo::exists(QDir(srvDir.path()).filePath(QStringLiteral("m1/keep_after_delete.txt"))));
        }

        // 9b. Generation switch immediately aborts older generation task and sends DELETE.
        bool genSwitched = false;
        const int deletesBeforeGen = server.stats().deleteCalls.load();
        {
            UploadTaskRequest req;
            req.taskId = QStringLiteral("task-gen-old");
            req.generation = 10;
            req.mappingId = QStringLiteral("m1");
            req.maxChunkBytes = 64 * 1024;
            req.localPaths = {genFile};
            const UploadTaskResult res = engine.executeTask(client, req, [&](const UploadProgressSnapshot& snap) {
                if (!genSwitched && snap.bytesConfirmed >= 64 * 1024) {
                    genSwitched = true;
                    engine.setActiveGeneration(11);
                }
            });
            QVERIFY(genSwitched);
            QCOMPARE(res.finalState, UploadItemState::Cancelled);
            QCOMPARE(res.filesCommitted, 0);
            QVERIFY(server.stats().deleteCalls.load() > deletesBeforeGen);
            QVERIFY(!QFileInfo::exists(QDir(srvDir.path()).filePath(QStringLiteral("m1/03_gen_switch.bin"))));
        }
    }

    // 10. CompanionHostSettings 持久化、非法端口回退、UUID 百分号编码与零污染
    void testCompanionHostSettingsPersistenceAndValidation()
    {
        QTemporaryDir iniDir;
        QVERIFY(iniDir.isValid());
        const QString iniPath = QDir(iniDir.path()).filePath(QStringLiteral("companion_settings.ini"));

        const QString weirdUuid = QStringLiteral("host/a:b%c 中文 {99}");
        const QString expectedEncoded = CompanionHostSettings::encodeHostUuid(weirdUuid);
        QVERIFY(!expectedEncoded.contains(QLatin1Char('/')));
        QVERIFY(!expectedEncoded.contains(QLatin1Char(':')));
        QVERIFY(expectedEncoded.contains(QLatin1String("%2F")));
        QCOMPARE(CompanionHostSettings::keyPrefixForHost(weirdUuid),
                 QStringLiteral("FileTransferCompanion/") + expectedEncoded);

        {
            CompanionHostSettings store(iniPath);
            // Defaults when absent.
            const CompanionHostConfig def = store.load(weirdUuid);
            QVERIFY(def.enabled);
            QCOMPARE(def.port, static_cast<quint16>(48021));
            QCOMPARE(def.wanPort, static_cast<quint16>(0));
            QCOMPARE(def.effectivePort(false), static_cast<quint16>(48021));
            QCOMPARE(def.effectivePort(true), static_cast<quint16>(48021));
            QVERIFY(!store.hasEntry(weirdUuid));

            // Save custom valid ports & reload.
            CompanionHostConfig custom;
            custom.enabled = false;
            custom.port = 48123;
            custom.wanPort = 59001;
            QVERIFY(store.save(weirdUuid, custom));
            QVERIFY(store.hasEntry(weirdUuid));
        }

        {
            CompanionHostSettings reloaded(iniPath);
            const CompanionHostConfig loaded = reloaded.load(weirdUuid);
            QCOMPARE(loaded.enabled, false);
            QCOMPARE(loaded.port, static_cast<quint16>(48123));
            QCOMPARE(loaded.wanPort, static_cast<quint16>(59001));
            QCOMPARE(loaded.effectivePort(false), static_cast<quint16>(48123));
            QCOMPARE(loaded.effectivePort(true), static_cast<quint16>(59001));
        }

        // Inject invalid port values directly into QSettings -> must safely fall back.
        {
            QSettings raw(iniPath, QSettings::IniFormat);
            const QString prefix = CompanionHostSettings::keyPrefixForHost(weirdUuid);

            raw.setValue(prefix + QStringLiteral("/port"), 0);
            raw.setValue(prefix + QStringLiteral("/wanPort"), 65536);
            raw.sync();
            CompanionHostSettings checker(iniPath);
            CompanionHostConfig cfg1 = checker.load(weirdUuid);
            QCOMPARE(cfg1.port, CompanionHostSettings::kDefaultPort);
            QCOMPARE(cfg1.wanPort, static_cast<quint16>(0));

            raw.setValue(prefix + QStringLiteral("/port"), QStringLiteral("not-a-port"));
            raw.setValue(prefix + QStringLiteral("/wanPort"), -42);
            raw.sync();
            CompanionHostConfig cfg2 = checker.load(weirdUuid);
            QCOMPARE(cfg2.port, CompanionHostSettings::kDefaultPort);
            QCOMPARE(cfg2.wanPort, static_cast<quint16>(0));

            // Verify zero pollution: only FileTransferCompanion top-level group exists.
            const QStringList topGroups = raw.childGroups();
            QCOMPARE(topGroups, QStringList({QStringLiteral("FileTransferCompanion")}));
            QVERIFY(raw.childKeys().isEmpty());

            QVERIFY(checker.remove(weirdUuid));
            QVERIFY(!checker.hasEntry(weirdUuid));
        }
    }

    // 11. 无伴侣黑洞端口超时预算（快速超时退出且不阻塞调用方主事件循环）
    void testBlackholeTimeoutBudgetNonBlocking()
    {
        // Verify frozen default timeout budgets.
        QCOMPARE(kDefaultProbeSingleAddressTimeoutMs, 800);
        QCOMPARE(kDefaultProbeTotalBudgetMs, 1500);
        QCOMPARE(kDefaultManualRetryProbeBudgetMs, 5000);

        BlackholeTcpServer blackhole;
        QVERIFY(blackhole.start());

        CompanionHostTarget target;
        target.hostUuid = QStringLiteral("host-blackhole");
        target.generation = 1;
        target.serverCert = m_ServerCertA.cert;
        target.port = blackhole.port();
        target.candidates.append(CompanionEndpointCandidate{QStringLiteral("127.0.0.1"), blackhole.port(), false});
        target.candidates.append(CompanionEndpointCandidate{QStringLiteral("localhost"), blackhole.port(), false});

        const CompanionClientIdentity pairedId{m_ClientCertPaired.cert, m_ClientCertPaired.key};

        // Run probe on a background worker thread and verify main thread ticks freely while probing.
        std::atomic<bool> probeDone{false};
        CapabilityResponse probeResult;
        qint64 elapsedMs = 0;

        QThread* worker = QThread::create([&]() {
            QElapsedTimer timer;
            timer.start();
            QtUploadCompanionClient client;
            client.bindTarget(target, pairedId);
            ProbeOptions opts;
            opts.singleAddressTimeoutMs = 250;
            opts.totalBudgetMs = 500;
            probeResult = client.probeCapability(opts);
            elapsedMs = timer.elapsed();
            probeDone.store(true, std::memory_order_release);
        });

        int mainThreadTicks = 0;
        QTimer tickTimer;
        tickTimer.setInterval(20);
        QObject::connect(&tickTimer, &QTimer::timeout, [&]() { ++mainThreadTicks; });
        tickTimer.start();

        worker->start();
        QElapsedTimer waitGuard;
        waitGuard.start();
        while (!probeDone.load(std::memory_order_acquire) && waitGuard.elapsed() < 4000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        tickTimer.stop();
        worker->wait(2000);
        delete worker;

        QVERIFY(probeDone.load());
        QVERIFY(!probeResult.ok);
        QCOMPARE(probeResult.error.kind, CompanionErrorKind::Timeout);
        QVERIFY2(elapsedMs >= 400 && elapsedMs < 1500,
                 qPrintable(QStringLiteral("Unexpected blackhole probe duration: %1 ms").arg(elapsedMs)));
        QVERIFY2(mainThreadTicks >= 5,
                 qPrintable(QStringLiteral("Main thread was blocked; ticks=%1").arg(mainThreadTicks)));
    }

    // 12. 内存 Fake/Mock 工厂自测（确保卡 C 在 rc3_file_transfer 中可零摩擦直接复用）
    void testFakeClientFactoryForCardC()
    {
        QTemporaryDir srcDir;
        QVERIFY(srcDir.isValid());

        const QString f1 = QDir(srcDir.path()).filePath(QStringLiteral("demo.txt"));
        QVERIFY(writeDeterministicFile(f1, 100 * 1024, 0x33));

        FakeUploadCompanionClient::Behavior bh;
        bh.maxChunkBytes = 32 * 1024;
        bh.dropNextChunkAck = true;
        bh.dropNextCommitResponse = true;
        bh.commitStillPersistsOnDroppedResponse = true;
        bh.existingPathsByMapping[QStringLiteral("m1")].insert(QStringLiteral("demo.txt"));

        auto fake = std::make_shared<FakeUploadCompanionClient>(bh);
        auto factory = FakeUploadCompanionClient::factoryForSharedInstance(fake);
        auto client = factory(
            makeTarget(QStringLiteral("fake-host"), 1, m_ServerCertA.cert, QStringLiteral("127.0.0.1"), 48021),
            CompanionClientIdentity{m_ClientCertPaired.cert, m_ClientCertPaired.key});

        const CapabilityResponse cap = client->probeCapability();
        QVERIFY(cap.ok);
        QVERIFY(cap.isMappingWritable(QStringLiteral("m1")));

        UploadQueueEngine engine;
        UploadTaskRequest req;
        req.taskId = QStringLiteral("fake-task-1");
        req.mappingId = QStringLiteral("m1");
        req.maxChunkBytes = cap.maxChunkBytes;
        req.localPaths = {f1};

        const UploadTaskResult res = engine.executeTask(*client, req);
        QCOMPARE(res.finalState, UploadItemState::Committed);
        QCOMPARE(res.filesCommitted, 1);
        QCOMPARE(fake->committedFiles().size(), 1);
        QCOMPARE(fake->committedFiles().first().finalPath, QStringLiteral("demo (1).txt"));
        QCOMPARE(fake->committedFiles().first().sha256, sha256FileHex(f1));
        QVERIFY(fake->counters().getStatusCalls >= 2);
    }
};

QTEST_MAIN(Rc5UploadTransportTest)
#include "main.moc"
