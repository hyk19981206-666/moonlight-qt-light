#include "imageutils.h"

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHostAddress>
#include <QImage>
#include <QJSEngine>
#include <QLibrary>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtTest>
#include <rhi/qrhi.h>

#include <cmath>
#include <cstring>
#include <functional>
#include <memory>

namespace {

bool colorClose(const QColor& a, const QColor& b, int tol = 12)
{
    return qAbs(a.red() - b.red()) <= tol &&
           qAbs(a.green() - b.green()) <= tol &&
           qAbs(a.blue() - b.blue()) <= tol;
}

QColor sampleLogical(const QImage& img, qreal dpr, qreal lx, qreal ly)
{
    const int px = qBound(0, qRound(lx * dpr), img.width() - 1);
    const int py = qBound(0, qRound(ly * dpr), img.height() - 1);
    return img.pixelColor(px, py);
}

QQuickItem* findVisualChild(QQuickItem* root, const QString& objectName)
{
    if (!root) {
        return nullptr;
    }
    if (root->objectName() == objectName) {
        return root;
    }
    const auto children = root->childItems();
    for (QQuickItem* child : children) {
        if (QQuickItem* found = findVisualChild(child, objectName)) {
            return found;
        }
    }
    return nullptr;
}

bool hasPixelMatching(const QImage& img, qreal dpr, const QRectF& logicalRect,
                      const QColor& target, int tol = 16)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    for (int y = sub.top(); y <= sub.bottom(); ++y) {
        for (int x = sub.left(); x <= sub.right(); ++x) {
            if (colorClose(img.pixelColor(x, y), target, tol)) {
                return true;
            }
        }
    }
    return false;
}

int countBrightWhitePixels(const QImage& img, qreal dpr, const QRectF& logicalRect, int threshold = 225)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    int count = 0;
    for (int y = sub.top(); y <= sub.bottom(); ++y) {
        for (int x = sub.left(); x <= sub.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.red() >= threshold && c.green() >= threshold && c.blue() >= threshold) {
                ++count;
            }
        }
    }
    return count;
}

double regionGradientEnergy(const QImage& img, qreal dpr, const QRectF& logicalRect)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    if (sub.width() < 3 || sub.height() < 3) {
        return 0.0;
    }
    double sum = 0.0;
    qint64 count = 0;
    for (int y = sub.top(); y < sub.bottom(); ++y) {
        for (int x = sub.left(); x < sub.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            const QColor rx = img.pixelColor(x + 1, y);
            const QColor dy = img.pixelColor(x, y + 1);
            const int gx = qAbs(c.red() - rx.red()) + qAbs(c.green() - rx.green()) + qAbs(c.blue() - rx.blue());
            const int gy = qAbs(c.red() - dy.red()) + qAbs(c.green() - dy.green()) + qAbs(c.blue() - dy.blue());
            sum += static_cast<double>(gx + gy);
            ++count;
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 0.0;
}

double regionMeanLuma(const QImage& img, qreal dpr, const QRectF& logicalRect)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    if (sub.isEmpty()) {
        return 0.0;
    }
    double sum = 0.0;
    qint64 count = 0;
    for (int y = sub.top(); y <= sub.bottom(); ++y) {
        for (int x = sub.left(); x <= sub.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            sum += 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue();
            ++count;
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 0.0;
}

QByteArray makeEncodedTestImage(const QColor& primary, const QColor& accent, const char* format)
{
    QImage img(640, 320, QImage::Format_RGB32);
    img.fill(primary);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int y = 0; y < img.height(); y += 16) {
        for (int x = 0; x < img.width(); x += 16) {
            if (((x / 16) + (y / 16)) % 2 == 0) {
                p.fillRect(x, y, 8, 8, accent);
            }
        }
    }
    p.end();

    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, format, 92);
    return bytes;
}

// High-detail synthetic landscape cover (golden canyon + bright blue sky + crisp architectural ribs)
// so both automated sharpness metrics and visual review clearly distinguish default vs hover blur.
QImage makeRichCoverWallpaper()
{
    QImage img(1200, 480, QImage::Format_ARGB32);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Sky gradient
    QLinearGradient sky(0, 0, 0, 200);
    sky.setColorAt(0.0, QColor(0x52, 0x9E, 0xE6));
    sky.setColorAt(1.0, QColor(0xB8, 0xDB, 0xF5));
    p.fillRect(0, 0, 1200, 220, sky);

    // Sun glow
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xFF, 0xF6, 0xD2, 210));
    p.drawEllipse(QPointF(680, 62), 68, 68);

    // Golden rock formations
    QLinearGradient rock(0, 100, 0, 480);
    rock.setColorAt(0.0, QColor(0xD8, 0x9C, 0x26));
    rock.setColorAt(0.5, QColor(0xA6, 0x6D, 0x16));
    rock.setColorAt(1.0, QColor(0x5C, 0x3B, 0x0C));
    p.setBrush(rock);
    QPolygonF ridge;
    ridge << QPointF(0, 480) << QPointF(0, 120) << QPointF(180, 68)
          << QPointF(390, 96) << QPointF(540, 185) << QPointF(690, 152)
          << QPointF(880, 62) << QPointF(1070, 92) << QPointF(1200, 130)
          << QPointF(1200, 480);
    p.drawPolygon(ridge);

    // Arched cave alcoves
    p.setBrush(QColor(0x3D, 0x28, 0x0B));
    p.drawEllipse(QRectF(90, 185, 360, 260));
    p.drawEllipse(QRectF(770, 185, 340, 250));
    p.setBrush(QColor(0x6E, 0x4A, 0x15));
    p.drawEllipse(QRectF(125, 210, 290, 220));
    p.drawEllipse(QRectF(805, 210, 270, 210));

    // Natural layered canyon rock facets & carved masonry blocks (high spatial detail without artificial cage look)
    p.setRenderHint(QPainter::Antialiasing, true);
    for (int row = 0; row < 12; ++row) {
        const int y = 86 + row * 24;
        const int offset = (row % 2) * 28;
        for (int col = 0; col < 22; ++col) {
            const int x = 24 + col * 54 + offset;
            if (x > 1160) continue;
            const int shade = ((row * 7 + col * 13) % 5);
            const QColor facet = (shade == 0) ? QColor(0xE8, 0xB8, 0x4A, 175)
                               : (shade == 1) ? QColor(0x8C, 0x5B, 0x12, 165)
                               : (shade == 2) ? QColor(0xF2, 0xCE, 0x6B, 140)
                               : (shade == 3) ? QColor(0x4F, 0x32, 0x09, 170)
                               : QColor(0xC2, 0x89, 0x22, 155);
            p.setBrush(facet);
            p.setPen(QPen(QColor(0x2B, 0x1A, 0x05, 190), 2));
            p.drawRoundedRect(QRectF(x, y, 42, 16), 3, 3);
        }
    }
    p.end();
    return img;
}

} // namespace

class LocalHttpServer : public QObject
{
    Q_OBJECT
public:
    struct Response {
        int statusCode = 200;
        QByteArray contentType = "application/octet-stream";
        QByteArray body;
        QByteArray headers;
    };

    std::function<Response(const QString& path)> handler;
    QStringList receivedPaths;

    bool start()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* sock = m_server.nextPendingConnection()) {
                connect(sock, &QTcpSocket::readyRead, this, [this, sock]() {
                    const QByteArray req = sock->readAll();
                    const int lineEnd = req.indexOf("\r\n");
                    const QByteArray reqLine = lineEnd > 0 ? req.left(lineEnd) : req;
                    const QList<QByteArray> parts = reqLine.split(' ');
                    const QString path = parts.size() >= 2 ? QString::fromUtf8(parts[1]) : QStringLiteral("/");
                    receivedPaths.append(path);

                    Response resp;
                    if (handler) {
                        resp = handler(path);
                    } else {
                        resp.statusCode = 404;
                        resp.body = "Not Found";
                    }
                    if (resp.statusCode == 0)
                        return;

                    const QByteArray statusText = (resp.statusCode == 200) ? "OK" : "Error";
                    QByteArray wire;
                    wire += "HTTP/1.1 " + QByteArray::number(resp.statusCode) + " " + statusText + "\r\n";
                    wire += "Content-Type: " + resp.contentType + "\r\n";
                    wire += "Content-Length: " + QByteArray::number(resp.body.size()) + "\r\n";
                    wire += resp.headers;
                    wire += "Connection: close\r\n\r\n";
                    wire += resp.body;
                    sock->write(wire);
                    sock->flush();
                    sock->disconnectFromHost();
                });
                connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            }
        });
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const { return m_server.serverPort(); }
    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(port()); }

private:
    QTcpServer m_server;
};

class UntrustedTlsServer : public QTcpServer
{
public:
    int connections = 0;
    int applicationBytes = 0;

protected:
    void incomingConnection(qintptr descriptor) override
    {
        // Self-signed, loopback-only fixture. This key is exclusively for this test.
        const QSslCertificate cert(R"(-----BEGIN CERTIFICATE-----
MIIBNjCB3KADAgECAgF9MAoGCCqGSM49BAMCMBkxFzAVBgNVBAMMDlJDNCBsb2Nh
bCB0ZXN0MCAXDTIwMDEwMTAwMDAwMFoYDzIwNTAwMTAxMDAwMDAwWjAZMRcwFQYD
VQQDDA5SQzQgbG9jYWwgdGVzdDBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABKFC
Ao0VDm7mFy17uQ2AGcQ0DzcCvTZTQj8KPBVgki9uLHr7EeML7WxEPhjuEW5zZUug
MuFU62tc1mMONfQWHV6jEzARMA8GA1UdEQQIMAaHBH8AAAEwCgYIKoZIzj0EAwID
SQAwRgIhAJv1ktu2YjlvORiLNbqa5uF6GnGU7dj8pUs80kSjNwF6AiEArwGF1Q40
Ahlog8U1LHjCb/HKiF+WetrB1QWdTLS61w8=
-----END CERTIFICATE-----
)");
        // DER-encoded loopback-only test fixture key (used exclusively by this local unit test).
        const QByteArray testKeyDer = QByteArray::fromBase64(
            "MHcCAQEEIOSUyb47xhaucXpFLBz0yEPUPAx2HwJi/2JovIU1TIR8oAoGCCqGSM49"
            "AwEHoUQDQgAEoUICjRUObuYXLXu5DYAZxDQPNwK9NlNCPwo8FWCSL24sevsR4wvt"
            "bEQ+GO4RbnNlS6Ay4VTra1zWYw419BYdXg==");
        const QSslKey key(testKeyDer, QSsl::Ec, QSsl::Der);
        auto *socket = new QSslSocket(this);
        if (cert.isNull() || key.isNull() || !socket->setSocketDescriptor(descriptor)) {
            socket->deleteLater();
            return;
        }
        ++connections;
        socket->setLocalCertificate(cert);
        socket->setPrivateKey(key);
        socket->setPeerVerifyMode(QSslSocket::VerifyNone);
        connect(socket, &QSslSocket::readyRead, socket, [this, socket] {
            applicationBytes += socket->readAll().size();
        });
        connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
        socket->startServerEncryption();
    }
};

class MockStreamingPreferences : public QObject
{
    Q_OBJECT
public:
    enum BackgroundSource {
        BGS_PHOTOGRAPHY,
        BGS_ANIME,
        BGS_API,
        BGS_LOCAL,
        BGS_NONE,
    };
    Q_ENUM(BackgroundSource)

    Q_PROPERTY(BackgroundSource backgroundSource READ backgroundSource WRITE setBackgroundSource NOTIFY backgroundConfigurationChanged)
    Q_PROPERTY(QString backgroundImageApi READ backgroundImageApi WRITE setBackgroundImageApi NOTIFY backgroundConfigurationChanged)
    Q_PROPERTY(QString backgroundImageLocalPath READ backgroundImageLocalPath WRITE setBackgroundImageLocalPath NOTIFY backgroundConfigurationChanged)
    Q_PROPERTY(int backgroundOverlayOpacity READ backgroundOverlayOpacity WRITE setBackgroundOverlayOpacity NOTIFY backgroundOverlayOpacityChanged)
    Q_PROPERTY(bool backgroundSetupCompleted READ backgroundSetupCompleted WRITE setBackgroundSetupCompleted NOTIFY backgroundSetupCompletedChanged)

    BackgroundSource backgroundSource() const { return m_source; }
    void setBackgroundSource(BackgroundSource src)
    {
        const bool wasSetup = m_setupCompleted;
        const bool changed = (m_source != src);
        m_source = src;
        setBackgroundSetupCompleted(true);
        if (changed || !wasSetup) {
            emit backgroundConfigurationChanged();
        }
    }

    QString backgroundImageApi() const { return m_api; }
    void setBackgroundImageApi(const QString& url)
    {
        const QString trimmed = url.trimmed();
        const BackgroundSource src = trimmed.isEmpty() ? BGS_PHOTOGRAPHY : BGS_API;
        const bool wasSetup = m_setupCompleted;
        const bool changed = (m_api != trimmed) || (m_source != src);
        m_api = trimmed;
        m_source = src;
        setBackgroundSetupCompleted(true);
        if (changed || !wasSetup) {
            emit backgroundConfigurationChanged();
        }
    }

    QString backgroundImageLocalPath() const { return m_localPath; }
    void setBackgroundImageLocalPath(const QString& path)
    {
        const QString trimmed = path.trimmed();
        const BackgroundSource src = trimmed.isEmpty() ? BGS_PHOTOGRAPHY : BGS_LOCAL;
        const bool wasSetup = m_setupCompleted;
        const bool changed = (m_localPath != trimmed) || (m_source != src);
        m_localPath = trimmed;
        m_source = src;
        setBackgroundSetupCompleted(true);
        if (changed || !wasSetup) {
            emit backgroundConfigurationChanged();
        }
    }

    int backgroundOverlayOpacity() const { return m_opacity; }
    void setBackgroundOverlayOpacity(int op)
    {
        op = qBound(0, op, 100);
        if (m_opacity != op) {
            m_opacity = op;
            emit backgroundOverlayOpacityChanged();
        }
    }

    bool backgroundSetupCompleted() const { return m_setupCompleted; }
    void setBackgroundSetupCompleted(bool v)
    {
        if (m_setupCompleted != v) {
            m_setupCompleted = v;
            emit backgroundSetupCompletedChanged();
        }
    }

    Q_INVOKABLE void save() { ++saveCount; }
    Q_INVOKABLE void resetBackgroundConfiguration()
    {
        m_source = BGS_PHOTOGRAPHY;
        m_api.clear();
        m_localPath.clear();
        m_opacity = 72;
        setBackgroundSetupCompleted(true);
        emit backgroundConfigurationChanged();
    }

    int saveCount = 0;

signals:
    void backgroundConfigurationChanged();
    void backgroundOverlayOpacityChanged();
    void backgroundSetupCompletedChanged();

private:
    BackgroundSource m_source = BGS_NONE;
    QString m_api;
    QString m_localPath;
    int m_opacity = 72;
    bool m_setupCompleted = true;
};

static MockStreamingPreferences* s_mockPrefs = nullptr;
static WallpaperNetwork s_wallpaperNetwork;

class TestImageUtils : public ImageUtils
{
public:
    explicit TestImageUtils(QObject *parent = nullptr) : ImageUtils(parent, s_wallpaperNetwork) {}
};

class FakeWallpaperReply : public QNetworkReply
{
public:
    FakeWallpaperReply(const QNetworkRequest &request, const LocalHttpServer::Response &response,
                       QNetworkReply::NetworkError error = QNetworkReply::NoError, int delayMs = 0,
                       const QUrl &redirect = {})
        : m_data(response.body)
    {
        setRequest(request);
        setUrl(request.url());
        setHeader(QNetworkRequest::ContentTypeHeader, QString::fromLatin1(response.contentType));
        setHeader(QNetworkRequest::ContentLengthHeader, response.body.size());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, response.statusCode);
        if (!redirect.isEmpty())
            setAttribute(QNetworkRequest::RedirectionTargetAttribute, redirect);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        QTimer::singleShot(delayMs, this, [this, error] {
            if (error != NoError)
                setError(error, "unsanitized request error: " + url().toString());
            finish();
        });
    }

    void abort() override
    {
        if (!isFinished()) {
            setError(OperationCanceledError, QStringLiteral("aborted"));
            finish();
        }
    }

    qint64 bytesAvailable() const override
    {
        return m_data.size() - m_offset + QNetworkReply::bytesAvailable();
    }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const qint64 count = qMin(maxSize, qint64(m_data.size() - m_offset));
        if (count == 0)
            return -1;
        std::memcpy(data, m_data.constData() + m_offset, size_t(count));
        m_offset += count;
        return count;
    }

private:
    void finish()
    {
        if (isFinished())
            return;
        setFinished(true);
        if (!m_data.isEmpty())
            emit readyRead();
        emit finished();
    }

    QByteArray m_data;
    qint64 m_offset = 0;
};

class OffscreenQmlScene
{
public:
    OffscreenQmlScene(const QUrl& qmlUrl, int logicalW, int logicalH, qreal dpr,
                      const QByteArray &qml = {})
        : m_dpr(dpr), m_logicalSize(logicalW, logicalH)
    {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        m_renderControl = std::make_unique<QQuickRenderControl>();
        m_window = std::make_unique<QQuickWindow>(m_renderControl.get());
        m_window->setGeometry(0, 0, logicalW, logicalH);

        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));

        m_component = std::make_unique<QQmlComponent>(m_engine.get());
        if (qml.isEmpty())
            m_component->loadUrl(qmlUrl);
        else
            m_component->setData(qml, qmlUrl);
        if (m_component->isError()) {
            qWarning() << "QML errors:" << m_component->errors();
            return;
        }
        QObject* obj = m_component->create();
        m_rootItem = qobject_cast<QQuickItem*>(obj);
        if (!m_rootItem) {
            delete obj;
            return;
        }
        m_rootItem->setParentItem(m_window->contentItem());
        m_rootItem->setSize(QSizeF(logicalW, logicalH));

        if (!m_renderControl->initialize()) {
            qWarning() << "QQuickRenderControl::initialize() failed";
            return;
        }
        QRhi* rhi = m_renderControl->rhi();
        if (!rhi) {
            return;
        }

        const QSize pixelSize(qRound(logicalW * dpr), qRound(logicalH * dpr));
        m_texture.reset(rhi->newTexture(QRhiTexture::RGBA8, pixelSize, 1,
                                        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!m_texture->create()) {
            return;
        }
        m_dsBuffer.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixelSize, 1));
        if (!m_dsBuffer->create()) {
            return;
        }
        m_rt.reset(rhi->newTextureRenderTarget({ m_texture.get(), m_dsBuffer.get() }));
        m_rpDesc.reset(m_rt->newCompatibleRenderPassDescriptor());
        m_rt->setRenderPassDescriptor(m_rpDesc.get());
        if (!m_rt->create()) {
            return;
        }

        QQuickRenderTarget qrt = QQuickRenderTarget::fromRhiRenderTarget(m_rt.get());
        qrt.setDevicePixelRatio(dpr);
        m_window->setRenderTarget(qrt);
        m_ready = true;
    }

    ~OffscreenQmlScene()
    {
        if (m_renderControl) {
            m_renderControl->invalidate();
        }
        m_rt.reset();
        m_rpDesc.reset();
        m_dsBuffer.reset();
        m_texture.reset();
        m_rootItem = nullptr;
        m_component.reset();
        m_window.reset();
        m_engine.reset();
        m_renderControl.reset();
    }

    bool isReady() const { return m_ready; }
    QQuickItem* rootItem() const { return m_rootItem; }
    QQuickWindow* window() const { return m_window.get(); }
    qreal dpr() const { return m_dpr; }

    QImage renderFrame()
    {
        if (!m_ready) {
            return {};
        }
        QRhi* rhi = m_renderControl->rhi();
        m_renderControl->polishItems();
        m_renderControl->beginFrame();
        m_renderControl->sync();
        m_renderControl->render();

        QRhiReadbackResult rb;
        bool completed = false;
        rb.completed = [&completed]() { completed = true; };
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(m_texture.get()), &rb);
        m_renderControl->commandBuffer()->resourceUpdate(batch);
        m_renderControl->endFrame();
        if (!completed) {
            rhi->finish();
        }
        if (rb.data.isEmpty() || !rb.pixelSize.isValid()) {
            return {};
        }
        QImage img(reinterpret_cast<const uchar*>(rb.data.constData()),
                   rb.pixelSize.width(), rb.pixelSize.height(),
                   QImage::Format_RGBA8888_Premultiplied);
        QImage out = img.copy();
        if (rhi->isYUpInFramebuffer()) {
            out = out.flipped(Qt::Vertical);
        }
        out.setDevicePixelRatio(m_dpr);
        return out;
    }

    void sendMouseMove(const QPointF& pos)
    {
        QMouseEvent ev(QEvent::MouseMove, pos, pos, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &ev);
    }

    void sendMouseClick(const QPointF& pos, Qt::MouseButton button = Qt::LeftButton)
    {
        QMouseEvent press(QEvent::MouseButtonPress, pos, pos, button, button, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, pos, button, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &release);
    }

    void settleAndRender(int totalMs = 260)
    {
        const int steps = qMax(2, totalMs / 25);
        for (int i = 0; i < steps; ++i) {
            QCoreApplication::processEvents();
            QTest::qWait(25);
            renderFrame();
        }
    }

private:
    qreal m_dpr = 2.0;
    QSize m_logicalSize;
    std::unique_ptr<QQuickRenderControl> m_renderControl;
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QQmlComponent> m_component;
    QQuickItem* m_rootItem = nullptr;
    std::unique_ptr<QRhiTexture> m_texture;
    std::unique_ptr<QRhiRenderBuffer> m_dsBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> m_rt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_rpDesc;
    bool m_ready = false;
};

class CoverAndBgTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        s_wallpaperNetwork = {};
        s_wallpaperNetwork.cacheDirectory = m_cache.path();
        // Any unexpected non-loopback destination is confined to loopback.
        s_wallpaperNetwork.systemProxies = [](const QNetworkProxyQuery &) {
            return QList<QNetworkProxy>{ QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 1) };
        };
        QSettings settings;
        settings.clear();
        settings.sync();
    }

    void initTestCase()
    {
        QVERIFY(m_cache.isValid());
        QCOMPARE(qGuiApp->platformName(), QStringLiteral("offscreen"));
        qInfo() << "Effective DPR:" << qGuiApp->devicePixelRatio();
        s_mockPrefs = new MockStreamingPreferences();
        qmlRegisterType<TestImageUtils>("ImageUtils", 1, 0, "ImageUtils");
        qmlRegisterSingletonType<MockStreamingPreferences>(
            "StreamingPreferences", 1, 0, "StreamingPreferences",
            [](QQmlEngine *, QJSEngine *) -> QObject * {
                QJSEngine::setObjectOwnership(s_mockPrefs, QJSEngine::CppOwnership);
                return s_mockPrefs;
            });
    }

    void cleanupTestCase()
    {
        delete s_mockPrefs;
        s_mockPrefs = nullptr;
    }

    void imageUtilsBingJsonTwoHopAndLoopGuard()
    {
        LocalHttpServer server;
        QVERIFY(server.start());

        const QByteArray relJpg = makeEncodedTestImage(QColor(0x1E, 0x62, 0xB8), QColor(0xF5, 0xB0, 0x27), "JPEG");
        const QByteArray absPng = makeEncodedTestImage(QColor(0x2B, 0x8A, 0x57), QColor(0xEE, 0xEE, 0xEE), "PNG");
        const QByteArray directJpg = makeEncodedTestImage(QColor(0xB8, 0x2F, 0x6E), QColor(0x33, 0xCC, 0xDD), "JPEG");
        QVERIFY(relJpg.size() > 1024);
        QVERIFY(absPng.size() > 1024);
        QVERIFY(directJpg.size() > 1024);

        const QString base = server.baseUrl();
        server.handler = [&](const QString& path) -> LocalHttpServer::Response {
            if (path.startsWith(QStringLiteral("/HPImageArchive.aspx"))) {
                return { 200, "application/json; charset=utf-8",
                         QByteArray("{\"images\":[{\"url\":\"/th?id=OHR.TestRel_1920x1080.jpg&rf=1\"}]}") };
            }
            if (path == QStringLiteral("/th?id=OHR.TestRel_1920x1080.jpg&rf=1")) {
                return { 200, "image/jpeg", relJpg };
            }
            if (path == QStringLiteral("/bing-abs")) {
                const QByteArray json = QStringLiteral("{\"images\":[{\"url\":\"%1/abs-image.png\"}]}").arg(base).toUtf8();
                return { 200, "application/json", json };
            }
            if (path == QStringLiteral("/abs-image.png")) {
                return { 200, "image/png", absPng };
            }
            if (path == QStringLiteral("/bing-loop")) {
                // Intentionally pad > 1024 bytes so 2nd hop hits decodeBackground failure rather than small-size check too
                QByteArray pad(1100, ' ');
                return { 200, "application/json",
                         QByteArray("{\"images\":[{\"url\":\"/bing-loop\"}],\"pad\":\"") + pad + QByteArray("\"}") };
            }
            if (path == QStringLiteral("/direct.jpg")) {
                return { 200, "image/jpeg", directJpg };
            }
            return { 500, "text/plain", "Internal Server Error" };
        };

        ImageUtils utils(nullptr, s_wallpaperNetwork);

        // 1. Bing JSON relative URL 2-hop fetch
        {
            server.receivedPaths.clear();
            QSignalSpy readySpy(&utils, &ImageUtils::backgroundReady);
            QSignalSpy errorSpy(&utils, &ImageUtils::backgroundError);
            QVERIFY(utils.fetchAndSaveRandomBackground(base + QStringLiteral("/HPImageArchive.aspx?format=js&idx=0&n=1&mkt=zh-CN")));
            QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
            QCOMPARE(errorSpy.count(), 0);
            QCOMPARE(server.receivedPaths.size(), 2);
            QVERIFY(server.receivedPaths[0].startsWith(QStringLiteral("/HPImageArchive.aspx")));
            QCOMPARE(server.receivedPaths[1], QStringLiteral("/th?id=OHR.TestRel_1920x1080.jpg&rf=1"));
            const QString savedPath = readySpy.at(0).at(0).toString();
            QVERIFY(QFileInfo::exists(savedPath));
            QImage decoded(savedPath);
            QVERIFY(!decoded.isNull());
            QCOMPARE(decoded.size(), QSize(640, 320));
        }

        // 2. Bing JSON absolute URL 2-hop fetch
        {
            server.receivedPaths.clear();
            QSignalSpy readySpy(&utils, &ImageUtils::backgroundReady);
            QSignalSpy errorSpy(&utils, &ImageUtils::backgroundError);
            QVERIFY(utils.fetchAndSaveRandomBackground(base + QStringLiteral("/bing-abs")));
            QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
            QCOMPARE(errorSpy.count(), 0);
            QCOMPARE(server.receivedPaths, QStringList({ QStringLiteral("/bing-abs"), QStringLiteral("/abs-image.png") }));
            QVERIFY(QFileInfo::exists(readySpy.at(0).at(0).toString()));
        }

        // 3. Anti-loop guard: JSON pointing to JSON must stop after at most 1 JSON redirect and emit backgroundError
        {
            server.receivedPaths.clear();
            QSignalSpy readySpy(&utils, &ImageUtils::backgroundReady);
            QSignalSpy errorSpy(&utils, &ImageUtils::backgroundError);
            QVERIFY(utils.fetchAndSaveRandomBackground(base + QStringLiteral("/bing-loop")));
            QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 8000);
            QCOMPARE(readySpy.count(), 0);
            // 1 initial JSON fetch + up to 3 attempts on redirected image URL = 4 total requests max
            QVERIFY2(server.receivedPaths.size() <= 4,
                     qPrintable(QStringLiteral("Unexpected loop request count: %1").arg(server.receivedPaths.size())));
        }

        // 4. Direct image URL (zero regression)
        {
            server.receivedPaths.clear();
            QSignalSpy readySpy(&utils, &ImageUtils::backgroundReady);
            QSignalSpy errorSpy(&utils, &ImageUtils::backgroundError);
            QVERIFY(utils.fetchAndSaveRandomBackground(base + QStringLiteral("/direct.jpg")));
            QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
            QCOMPARE(errorSpy.count(), 0);
            QCOMPARE(server.receivedPaths, QStringList({ QStringLiteral("/direct.jpg") }));
            QVERIFY(QFileInfo::exists(readySpy.at(0).at(0).toString()));
        }

        // 5. Server 500 error emits backgroundError cleanly
        {
            QSignalSpy errorSpy(&utils, &ImageUtils::backgroundError);
            QVERIFY(utils.fetchAndSaveRandomBackground(base + QStringLiteral("/fail-500")));
            QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 8000);
        }
    }

    void backgroundLoaderCacheRefreshAndFallback()
    {
        LocalHttpServer server;
        QVERIFY(server.start());

        int imageVersion = 1;
        const QByteArray imgV1 = makeEncodedTestImage(QColor(0x10, 0x55, 0x99), QColor(0xEE, 0xCC, 0x22), "JPEG");
        const QByteArray imgV2 = makeEncodedTestImage(QColor(0x99, 0x22, 0x44), QColor(0x22, 0xDD, 0xAA), "JPEG");
        const QString base = server.baseUrl();

        server.handler = [&](const QString& path) -> LocalHttpServer::Response {
            if (path == QStringLiteral("/bing")) {
                return { 200, "application/json",
                         QByteArray("{\"images\":[{\"url\":\"/img?v=") + QByteArray::number(imageVersion) + QByteArray("\"}]}") };
            }
            if (path.startsWith(QStringLiteral("/img?v=1"))) {
                return { 200, "image/jpeg", imgV1 };
            }
            if (path.startsWith(QStringLiteral("/img?v=2"))) {
                return { 200, "image/jpeg", imgV2 };
            }
            return { 500, "text/plain", "fail" };
        };

        const QString testCat = QStringLiteral("TestBgLoader_%1").arg(QDateTime::currentMSecsSinceEpoch());
        s_mockPrefs->setBackgroundSource(MockStreamingPreferences::BGS_API);
        s_mockPrefs->setBackgroundImageApi(base + QStringLiteral("/bing"));

        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));
        QQmlComponent comp(&engine, QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuBackgroundLoader.qml")));
        QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

        auto createLoader = [&]() -> std::unique_ptr<QObject> {
            QVariantMap props;
            props.insert(QStringLiteral("autoLoadOnCompleted"), false);
            props.insert(QStringLiteral("settingsCategory"), testCat);
            props.insert(QStringLiteral("deferredRefreshDelayMs"), 50);
            std::unique_ptr<QObject> obj(comp.createWithInitialProperties(props));
            return obj;
        };

        // 1. Initial fetch via Bing JSON 2-hop populates currentImageUrl & persistent cache
        auto loader1 = createLoader();
        QVERIFY(loader1 != nullptr);
        QCOMPARE(loader1->property("isNetworkSource").toBool(), true);
        QMetaObject::invokeMethod(loader1.get(), "reloadFromPreferences", Q_ARG(QVariant, false));

        QTRY_VERIFY_WITH_TIMEOUT(!loader1->property("currentImageUrl").toString().isEmpty(), 5000);
        const QString firstUrl = loader1->property("currentImageUrl").toString();
        const QString firstCachePath = loader1->property("cachedImagePath").toString();
        QVERIFY(firstUrl.startsWith(QStringLiteral("file:///")));
        QVERIFY(!firstUrl.contains(QStringLiteral("gura.png")));
        QVERIFY(QFileInfo::exists(firstCachePath));
        QVERIFY(loader1->property("hasImage").toBool());

        // 2. Second loader instance hits persisted cache immediately without network request
        server.receivedPaths.clear();
        auto loader2 = createLoader();
        QVERIFY(loader2 != nullptr);
        QMetaObject::invokeMethod(loader2.get(), "reloadFromPreferences", Q_ARG(QVariant, false));
        QTRY_COMPARE(loader2->property("currentImageUrl").toString(), firstUrl);
        QTest::qWait(120);
        QCOMPARE(server.receivedPaths.size(), 0);

        // 3. Manual refreshNow() fetches new wallpaper version and updates cache path
        imageVersion = 2;
        server.receivedPaths.clear();
        QMetaObject::invokeMethod(loader2.get(), "refreshNow");
        QTRY_VERIFY_WITH_TIMEOUT(loader2->property("currentImageUrl").toString() != firstUrl &&
                                 !loader2->property("currentImageUrl").toString().isEmpty(), 5000);
        QVERIFY(server.receivedPaths.contains(QStringLiteral("/bing")));
        QVERIFY(server.receivedPaths.contains(QStringLiteral("/img?v=2")));

        // 4. Save current wallpaper export works end-to-end
        QTemporaryDir exportDir;
        QVERIFY(exportDir.isValid());
        const QString exportedFile = exportDir.filePath(QStringLiteral("saved_wall.jpg"));
        QSignalSpy saveSpy(loader2.get(), SIGNAL(saveCompleted(bool,QString)));
        QVariant startedExport;
        QVERIFY(QMetaObject::invokeMethod(loader2.get(), "saveCurrentWallpaper",
                                          Q_RETURN_ARG(QVariant, startedExport),
                                          Q_ARG(QVariant, QUrl::fromLocalFile(exportedFile))));
        QVERIFY(startedExport.toBool());
        QTRY_COMPARE_WITH_TIMEOUT(saveSpy.count(), 1, 5000);
        QCOMPARE(saveSpy.at(0).at(0).toBool(), true);
        QVERIFY(QFileInfo::exists(exportedFile));

        // 5. Network failure with no matching cache clears currentImageUrl (graceful gradient fallback, NEVER gura.png)
        QSignalSpy errSpy(loader2.get(), SIGNAL(backgroundError(QString,QString,QString,int,QString,bool)));
        s_mockPrefs->setBackgroundImageApi(base + QStringLiteral("/broken-endpoint"));
        QTRY_COMPARE_WITH_TIMEOUT(errSpy.count(), 1, 8000);
        QCOMPARE(loader2->property("currentImageUrl").toString(), QString());
        QCOMPARE(loader2->property("hasImage").toBool(), false);

        // 6. BGS_NONE clears background and sets isNetworkSource=false
        s_mockPrefs->setBackgroundSource(MockStreamingPreferences::BGS_NONE);
        QCOMPARE(loader2->property("isNetworkSource").toBool(), false);
        QCOMPARE(loader2->property("currentImageUrl").toString(), QString());

        // 7. BGS_LOCAL valid file & invalid file fallback
        const QString localOkPath = exportDir.filePath(QStringLiteral("local_ok.png"));
        QVERIFY(makeRichCoverWallpaper().save(localOkPath));
        s_mockPrefs->setBackgroundImageLocalPath(QUrl::fromLocalFile(localOkPath).toString());
        QCOMPARE(loader2->property("isNetworkSource").toBool(), false);
        QTRY_COMPARE(loader2->property("currentImageUrl").toString(), QUrl::fromLocalFile(localOkPath).toString());

        QSignalSpy invalidLocalSpy(loader2.get(), SIGNAL(localBackgroundInvalid(QString)));
        s_mockPrefs->setBackgroundImageLocalPath(QUrl::fromLocalFile(exportDir.filePath(QStringLiteral("missing.png"))).toString());
        QTRY_COMPARE(invalidLocalSpy.count(), 1);
        QCOMPARE(loader2->property("currentImageUrl").toString(), QString());
    }

    void localFileUrlsRoundTrip()
    {
        ImageUtils utils(nullptr, s_wallpaperNetwork);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("封面 空格 #100%.png"));
        QVERIFY(makeRichCoverWallpaper().save(path));
        const QString encoded = utils.localFileUrl(QDir::toNativeSeparators(path));
        QCOMPARE(QUrl(encoded).toLocalFile(), path);
        QVERIFY(encoded.contains("%23") && encoded.contains("%20") && encoded.contains("%25"));
        QCOMPARE(utils.localFileUrl(encoded), encoded);
        QVERIFY(utils.isDecodableBackground(path));

        // Windows disallows '?' in filenames; verify its URL encoding syntactically.
        const QString unc = QStringLiteral("//server/share/封面 #?.png");
        const QUrl uncUrl(utils.localFileUrl(QDir::toNativeSeparators(unc)));
        QCOMPARE(uncUrl.host(), QStringLiteral("server"));
        QCOMPARE(uncUrl.toLocalFile(), unc);
        QVERIFY(uncUrl.toEncoded().contains("%3F"));
        QVERIFY(!uncUrl.hasQuery() && !uncUrl.hasFragment());
    }

    void legacyRootCacheRendersOnFirstFrameAndSurvivesReload()
    {
        s_mockPrefs->setBackgroundSource(MockStreamingPreferences::BGS_PHOTOGRAPHY);
        int networkCalls = 0;
        s_wallpaperNetwork.send = [&](const QNetworkRequest &request) {
            ++networkCalls;
            return new FakeWallpaperReply(request, {0, {}, {}}, QNetworkReply::ConnectionRefusedError);
        };
        QTemporaryDir images;
        QVERIFY(images.isValid());
        const QString first = images.filePath(QStringLiteral("旧封面 #.png"));
        const QString second = images.filePath(QStringLiteral("later.png"));
        const QColor color(211, 42, 159);
        QImage image(640, 320, QImage::Format_RGB32);
        image.fill(color);
        QVERIFY(image.save(first));
        image.fill(Qt::green);
        QVERIFY(image.save(second));
        const auto timestamp = QDateTime::currentMSecsSinceEpoch();

        // Write via the same uncategorized QtCore.Settings API PcView used.
        {
            QQmlEngine engine;
            QQmlComponent comp(&engine);
            comp.setData(R"(
                import QtCore
                Settings {
                    function seed(path, key, stamp) {
                        setValue("cachedImagePath", path)
                        setValue("cachedSourceKey", key)
                        setValue("lastRefreshTime", stamp)
                        sync()
                    }
                }
            )", QUrl());
            QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
            std::unique_ptr<QObject> settings(comp.create());
            QVERIFY(settings);
            QVERIFY(QMetaObject::invokeMethod(settings.get(), "seed", Q_ARG(QVariant, first),
                                             Q_ARG(QVariant, QStringLiteral("photography:picsum")),
                                             Q_ARG(QVariant, timestamp)));
        }

        const QByteArray host = R"(
            import QtQuick
            import "uu"
            Item {
                UuBackgroundLoader { id: loader; objectName: "loader" }
                UuDeviceDetailPane {
                    anchors.fill: parent
                    online: true
                    coverSource: loader.currentImageUrl
                    isNetworkBackground: loader.isNetworkSource
                }
            }
        )";
        const QUrl hostUrl = QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/rc4_host.qml"));
        const qreal dpr = qGuiApp->devicePixelRatio();
        auto checkFirstFrame = [&] {
            OffscreenQmlScene scene(hostUrl, 760, 560, dpr, host);
            QVERIFY(scene.isReady());
            auto *loader = scene.rootItem()->findChild<QObject *>("loader");
            auto *cover = scene.rootItem()->findChild<QQuickItem *>("coverArea");
            auto *wallpaper = scene.rootItem()->findChild<QQuickItem *>("coverWallpaperImage");
            QVERIFY(loader && cover && wallpaper);
            QCOMPARE(wallpaper->property("status").toInt(), 1); // Image.Ready
            QCOMPARE(QUrl(loader->property("currentImageUrl").toString()).toLocalFile(), first);
            const QImage frame = scene.renderFrame();
            QVERIFY(!frame.isNull());
            const QPointF origin = cover->mapToScene({});
            QVERIFY(colorClose(sampleLogical(frame, dpr, origin.x() + 120, origin.y() + 35), color));
            QVERIFY(colorClose(sampleLogical(frame, dpr, origin.x() + 0.5, origin.y() + 0.5),
                               QColor("#F7FBFE")));
            QCOMPARE(networkCalls, 0);
        };

        checkFirstFrame();
        QSettings settings;
        const QString group = QStringLiteral("UuBackgroundLoader/");
        QCOMPARE(settings.value(group + "cachedImagePath").toString(), first);
        QCOMPARE(settings.value(group + "cachedSourceKey").toString(), QStringLiteral("photography:picsum"));
        QCOMPARE(settings.value(group + "lastRefreshTime").toLongLong(), timestamp);
        QVERIFY(settings.value(group + "legacyCacheMigrated").toBool());
        QCOMPARE(settings.value("cachedImagePath").toString(), first);

        // Simulate a different legacy record and clear the marker. A new engine
        // must use the valid new group without executing migration again.
        settings.setValue("cachedImagePath", second);
        settings.remove(group + "legacyCacheMigrated");
        settings.sync();
        checkFirstFrame();
        settings.sync();
        QCOMPARE(settings.value(group + "cachedImagePath").toString(), first);
        QCOMPARE(settings.value("cachedImagePath").toString(), second);
        QVERIFY(!settings.contains(group + "legacyCacheMigrated"));
        QVERIFY(QFileInfo::exists(first));
        QCOMPARE(networkCalls, 0);
    }

    void legacyCacheRejection_data()
    {
        QTest::addColumn<QString>("cause");
        QTest::newRow("wrong-source") << QStringLiteral("wrong-source");
        QTest::newRow("bad-image") << QStringLiteral("bad-image");
        QTest::newRow("pipw-without-reviewed-original") << QStringLiteral("unreviewed");
    }

    void legacyCacheRejection()
    {
        QFETCH(QString, cause);
        const bool anime = cause == "unreviewed";
        s_mockPrefs->setBackgroundSource(anime ? MockStreamingPreferences::BGS_ANIME
                                             : MockStreamingPreferences::BGS_PHOTOGRAPHY);
        const QString key = anime ? "anime:pipw-reviewed-v1:pc" : "photography:picsum";
        const QString path = QDir(m_cache.path()).filePath(anime
            ? "pipw-preview-pc-b54c85d0b927389b54820d6f9971245a.jpg" : "legacy.png");
        if (cause == "bad-image") {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("not an image") > 0);
        } else {
            QVERIFY(makeRichCoverWallpaper().save(path));
        }
        QSettings settings;
        settings.setValue("cachedImagePath", path);
        settings.setValue("cachedSourceKey", cause == "wrong-source"
                                           ? QStringLiteral("anime:pipw-reviewed-v1:pc") : key);
        settings.setValue("lastRefreshTime", QDateTime::currentMSecsSinceEpoch());
        settings.sync();

        int requests = 0;
        s_wallpaperNetwork.send = [&](const QNetworkRequest &request) {
            ++requests;
            return new FakeWallpaperReply(request, {404, "text/plain", {}});
        };
        QQmlEngine engine;
        auto loader = createLoader(engine);
        QVERIFY(loader);
        QVERIFY(loader->property("currentImageUrl").toString().isEmpty());
        QSignalSpy errors(loader.get(), errorSignal());
        QTRY_COMPARE(errors.count(), 1);
        QCOMPARE(errors.at(0).at(2).toString(), QStringLiteral("http"));
        QCOMPARE(errors.at(0).at(4).toString(), key);
        QCOMPARE(errors.at(0).at(5).toBool(), false);
        QCOMPARE(requests, 1);
        QVERIFY(loader->property("currentImageUrl").toString().isEmpty());
        settings.sync();
        QVERIFY(!settings.contains("UuBackgroundLoader/cachedImagePath"));
        QVERIFY(!settings.contains("UuBackgroundLoader/legacyCacheMigrated"));
        QCOMPARE(settings.value("cachedImagePath").toString(), path);
    }

    void reviewedPipwHopsFallbackAndLegacyMigration()
    {
        const QByteArray bytes = makeEncodedTestImage(QColor("#a72ae0"), Qt::white, "PNG");
        const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Md5).toHex();
        const QByteArray record = "[{\"id\":\"image-pc-2.png\",\"md5\":\"" + digest + "\"}]";
        const QByteArray phone = "[{\"id\":\"image-phone-2.png\",\"md5\":\"" + digest + "\"}]";
        s_wallpaperNetwork.review = std::make_shared<PipwReviewIndex>(
            "{\"pc\":" + record + ",\"phone\":" + phone + "}");
        QVERIFY(s_wallpaperNetwork.review->isValid());
        const QUrl api("https://img-api.pipw.top");
        const QUrl candidate("https://globe.cdn.media-library.fun/root/image-pc-1.png");
        const QUrl fallback("https://globe.cdn.media-library.fun/root/image-pc-2.png");
        QList<QUrl> requests;
        bool allowFallback = true;
        s_wallpaperNetwork.send = [&](const QNetworkRequest &request) {
            requests.append(request.url());
            if (request.url() == api)
                return new FakeWallpaperReply(request, {302, {}, {}}, QNetworkReply::NoError,
                                              0, candidate);
            return new FakeWallpaperReply(request, {200, "image/png",
                request.url() == fallback && allowFallback ? bytes : QByteArray("unreviewed image bytes")});
        };

        ImageUtils utils(nullptr, s_wallpaperNetwork);
        const QString key = QStringLiteral("anime:pipw-reviewed-v1:pc");
        QSignalSpy ready(&utils, &ImageUtils::backgroundReadyForSource);
        QSignalSpy errors(&utils, &ImageUtils::backgroundFailedForSource);
        QVERIFY(utils.fetchBackgroundForSource(api.toString(), 7, key));
        QTRY_COMPARE(ready.count(), 1);
        QCOMPARE(ready.at(0).at(1).toInt(), 7);
        QCOMPARE(ready.at(0).at(2).toString(), key);
        QCOMPARE(requests, QList<QUrl>({api, candidate, fallback}));
        QCOMPARE(errors.count(), 0);
        const QString path = ready.at(0).at(0).toString();
        QVERIFY(utils.isReviewedBackground(path, api.toString()));
        QVERIFY(utils.isDecodableBackground(path));
        QVERIFY(utils.prepareBackgroundExport(utils.localFileUrl(path)));

        requests.clear();
        allowFallback = false;
        QVERIFY(utils.fetchBackgroundForSource(api.toString(), 8, key));
        QTRY_COMPARE(errors.count(), 1);
        QCOMPARE(errors.at(0).at(0).toString(), QStringLiteral("review"));
        QCOMPARE(errors.at(0).at(2).toInt(), 8);
        QCOMPARE(ready.count(), 1);
        QCOMPARE(requests, QList<QUrl>({api, candidate, fallback}));

        requests.clear();
        QSettings settings;
        settings.setValue("cachedImagePath", path);
        settings.setValue("cachedSourceKey", key);
        settings.setValue("lastRefreshTime", QDateTime::currentMSecsSinceEpoch());
        settings.sync();
        s_mockPrefs->setBackgroundSource(MockStreamingPreferences::BGS_ANIME);
        QQmlEngine engine;
        auto loader = createLoader(engine);
        QVERIFY(loader);
        QCOMPARE(QUrl(loader->property("currentImageUrl").toString()).toLocalFile(), path);
        QCOMPARE(requests.size(), 0);
        settings.sync();
        QCOMPARE(settings.value("UuBackgroundLoader/cachedImagePath").toString(), path);
        QVERIFY(settings.value("UuBackgroundLoader/legacyCacheMigrated").toBool());
    }

    void proxyQueriesEachDestinationAndBypassesLoopback()
    {
        LocalHttpServer proxy;
        LocalHttpServer direct;
        QVERIFY(proxy.start() && direct.start());

        const QByteArray image = makeEncodedTestImage(Qt::blue, Qt::yellow, "PNG");
        const QUrl picsum("http://picsum.photos/1920/1080?random=1");
        const QUrl cdn("http://images.test/wall.png");
        const QUrl bing("http://www.bing.com/HPImageArchive.aspx?format=js");
        const QUrl bingImage("http://bing-image.test/daily.png");
        const QUrl local(direct.baseUrl() + "/local.png");
        proxy.handler = [&](const QString &path) -> LocalHttpServer::Response {
            const QUrl url(path);
            if (url == picsum)
                return {302, {}, {}, "Location: " + cdn.toEncoded() + "\r\n"};
            if (url == bing)
                return {200, "application/json", "{\"images\":[{\"url\":\"" + bingImage.toEncoded() + "\"}]}"};
            if (url == cdn || url == bingImage)
                return {200, "image/png", image};
            if (path == "img-api.pipw.top:443")
                return {502, "text/plain", "CONNECT fixture"};
            return {404, {}, {}};
        };
        direct.handler = [&](const QString &) -> LocalHttpServer::Response {
            return {200, "image/png", image};
        };
        QList<QUrl> queries;
        s_wallpaperNetwork.systemProxies = [&](const QNetworkProxyQuery &query) {
            queries.append(query.url());
            return QList<QNetworkProxy>{ QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", proxy.port()) };
        };
        ImageUtils utils(nullptr, s_wallpaperNetwork);
        QSignalSpy ready(&utils, &ImageUtils::backgroundReadyForSource);
        QSignalSpy errors(&utils, &ImageUtils::backgroundFailedForSource);
        QVERIFY(utils.fetchBackgroundForSource(picsum.toString(), 1, "photography:picsum"));
        QTRY_COMPARE(ready.count(), 1);
        QCOMPARE(queries, QList<QUrl>({picsum, cdn}));
        QVERIFY(utils.fetchBackgroundForSource(bing.toString(), 2, "bing-fixture"));
        QTRY_COMPARE(ready.count(), 2);
        QCOMPARE(queries, QList<QUrl>({picsum, cdn, bing, bingImage}));
        QVERIFY(utils.fetchBackgroundForSource(local.toString(), 3, "local-fixture"));
        QTRY_COMPARE(ready.count(), 3);
        QCOMPARE(queries.size(), 4);
        QCOMPARE(direct.receivedPaths, QStringList({"/local.png"}));
        QCOMPARE(proxy.receivedPaths.size(), 4);
        QCOMPARE(errors.count(), 0);
        QCOMPARE(QNetworkProxy::applicationProxy().type(), QNetworkProxy::NoProxy);

        const QUrl pipw("https://img-api.pipw.top");
        QVERIFY(utils.fetchBackgroundForSource(pipw.toString(), 4, "anime:pipw-reviewed-v1:pc"));
        QTRY_COMPARE(errors.count(), 1);
        QCOMPARE(queries.last(), pipw);
        QCOMPARE(proxy.receivedPaths.last(), QStringLiteral("img-api.pipw.top:443"));
        QCOMPARE(ready.count(), 3);
    }

    void untrustedTlsCertificateIsRejected()
    {
        QVERIFY(QSslSocket::supportsSsl());
        UntrustedTlsServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ImageUtils utils(nullptr, s_wallpaperNetwork);
        QSignalSpy ready(&utils, &ImageUtils::backgroundReadyForSource);
        QSignalSpy errors(&utils, &ImageUtils::backgroundFailedForSource);
        const QString url = QString("https://127.0.0.1:%1/image?token=secret").arg(server.serverPort());
        QVERIFY(utils.fetchBackgroundForSource(url, 5, "tls-fixture"));
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 5000);
        QCOMPARE(ready.count(), 0);
        QCOMPARE(server.connections, 1);
        QCOMPARE(server.applicationBytes, 0);
        QCOMPARE(errors.at(0).at(0).toString(), QStringLiteral("network"));
        QCOMPARE(errors.at(0).at(1).toString(),
                 QStringLiteral("Unable to establish a secure connection to the background server"));
        QCOMPARE(errors.at(0).at(2).toInt(), 5);
        QCOMPARE(errors.at(0).at(3).toString(), QStringLiteral("tls-fixture"));
    }

    void wallpaperFailures_data()
    {
        QTest::addColumn<QString>("stage");
        QTest::addColumn<QString>("path");
        QTest::addColumn<int>("attempts");
        QTest::newRow("timeout") << QString("network") << QString("/timeout") << 3;
        QTest::newRow("http") << QString("http") << QString("/unavailable") << 3;
        QTest::newRow("bad-bing-json") << QString("bing-json") << QString("/HPImageArchive.aspx") << 1;
        QTest::newRow("decode") << QString("decode") << QString("/bad.png") << 3;
        QTest::newRow("unwritable-cache") << QString("cache-write") << QString("/good.png") << 1;
    }

    void wallpaperFailures()
    {
        QFETCH(QString, stage);
        QFETCH(QString, path);
        QFETCH(int, attempts);
        LocalHttpServer server;
        QVERIFY(server.start());
        const QByteArray image = makeEncodedTestImage(Qt::blue, Qt::yellow, "PNG");
        server.handler = [&](const QString &target) -> LocalHttpServer::Response {
            if (target.startsWith("/timeout"))
                return {0, {}, {}};
            if (target.startsWith("/unavailable"))
                return {503, "text/plain", "masked"};
            if (target.startsWith("/HPImageArchive.aspx"))
                return {200, "application/json", "{broken"};
            if (target.startsWith("/bad.png"))
                return {200, "image/png", "undecodable"};
            return {200, "image/png", image};
        };
        s_wallpaperNetwork.transferTimeoutMs = 200;
        if (stage == "cache-write") {
            const QString blocked = QDir(m_cache.path()).filePath("not-a-directory");
            QFile file(blocked);
            QVERIFY(file.open(QIODevice::WriteOnly));
            s_wallpaperNetwork.cacheDirectory = blocked + "/vplus-backgrounds";
        }
        ImageUtils utils(nullptr, s_wallpaperNetwork);
        QSignalSpy ready(&utils, &ImageUtils::backgroundReadyForSource);
        QSignalSpy errors(&utils, &ImageUtils::backgroundFailedForSource);
        QVERIFY(utils.fetchBackgroundForSource(server.baseUrl() + path + "?secret=fixture",
                                              42, "fixture-source"));
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 6000);
        QCOMPARE(ready.count(), 0);
        QCOMPARE(errors.at(0).at(0).toString(), stage);
        const QString message = errors.at(0).at(1).toString();
        QVERIFY(!message.contains("fixture") && !message.contains("127.0.0.1"));
        if (path == "/timeout")
            QVERIFY(message.contains("timed out"));
        if (path == "/unavailable")
            QVERIFY(message.contains("503"));
        QCOMPARE(errors.at(0).at(2).toInt(), 42);
        QCOMPARE(errors.at(0).at(3).toString(), QStringLiteral("fixture-source"));
        QCOMPARE(server.receivedPaths.size(), attempts);
    }

    void offlineAutomaticRefreshKeepsOldImageAndReportsOnce()
    {
        constexpr auto api = "https://www.bing.com/HPImageArchive.aspx?token=secret";
        s_mockPrefs->setBackgroundImageApi(api);
        const QString key = QString("api:") + api;
        const QString image = QDir(m_cache.path()).filePath("offline.png");
        QVERIFY(makeRichCoverWallpaper().save(image));
        QSettings settings;
        settings.setValue("cachedImagePath", image);
        settings.setValue("cachedSourceKey", key);
        settings.setValue("lastRefreshTime", 1);
        settings.sync();
        int requests = 0;
        s_wallpaperNetwork.send = [&](const QNetworkRequest &request) {
            ++requests;
            return new FakeWallpaperReply(request, {0, {}, {}}, QNetworkReply::ConnectionRefusedError);
        };

        QQmlEngine engine;
        auto loader = createLoader(engine);
        QVERIFY(loader);
        const QString url = loader->property("currentImageUrl").toString();
        QCOMPARE(QUrl(url).toLocalFile(), image);
        QCOMPARE(requests, 0);

        QSignalSpy errors(loader.get(), errorSignal());
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 5000);
        QCOMPARE(requests, 3);
        QCOMPARE(errors.at(0).at(1).toString(), QStringLiteral("bing"));
        QCOMPARE(errors.at(0).at(2).toString(), QStringLiteral("network"));
        QVERIFY(errors.at(0).at(3).toInt() > 0);
        QVERIFY(errors.at(0).at(4).toString().startsWith("api:"));
        for (const QVariant &field : errors.at(0))
            QVERIFY(!field.toString().contains("secret"));
        QCOMPARE(errors.at(0).at(5).toBool(), false);
        QCOMPARE(loader->property("currentImageUrl").toString(), url);

        // A second automatic failure in this selection does not repeat the notice.
        QVERIFY(QMetaObject::invokeMethod(loader.get(), "getBackgroundImage", Q_ARG(QVariant, false)));
        QTRY_VERIFY_WITH_TIMEOUT(!loader->property("fetchPending").toBool(), 5000);
        QCOMPARE(requests, 6);
        QCOMPARE(errors.count(), 1);
        QCOMPARE(loader->property("currentImageUrl").toString(), url);

        // Rapid explicit refreshes merge, while a manual failure remains visible.
        for (int i = 0; i < 4; ++i)
            QVERIFY(QMetaObject::invokeMethod(loader.get(), "refreshNow"));
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 2, 5000);
        QCOMPARE(requests, 9);
        QCOMPARE(errors.at(1).at(5).toBool(), true);
        QCOMPARE(loader->property("currentImageUrl").toString(), url);
        settings.sync();
        QCOMPARE(settings.value("UuBackgroundLoader/lastRefreshTime").toInt(), 1);
    }

    void rapidSourceChangesDiscardStaleResults()
    {
        const QString a = "http://source-a.test/image?token=secretA";
        const QString b = "http://source-b.test/image?token=secretB";
        const QByteArray image = makeEncodedTestImage(Qt::blue, Qt::yellow, "PNG");
        QList<QUrl> requests;
        s_wallpaperNetwork.send = [&](const QNetworkRequest &request) {
            requests.append(request.url());
            return new FakeWallpaperReply(request, {200, "image/png", image},
                                          QNetworkReply::NoError, 350);
        };
        s_mockPrefs->setBackgroundImageApi(a);
        QQmlEngine engine;
        auto loader = createLoader(engine);
        QVERIFY(loader);
        QCOMPARE(requests, QList<QUrl>({QUrl(a)}));
        const int oldGeneration = loader->property("generation").toInt();
        QSignalSpy errors(loader.get(), errorSignal());

        // Changing away and back in the same turn invalidates the first A.
        s_mockPrefs->setBackgroundImageApi(b);
        s_mockPrefs->setBackgroundImageApi(a);
        for (int i = 0; i < 4; ++i)
            QVERIFY(QMetaObject::invokeMethod(loader.get(), "reloadFromPreferences", Q_ARG(QVariant, false)));
        QTRY_COMPARE(requests, QList<QUrl>({QUrl(a), QUrl(a)}));
        const int currentGeneration = loader->property("generation").toInt();
        QVERIFY(currentGeneration > oldGeneration);
        const QString sourceKey = "api:" + a;
        auto deliver = [&](int generation, const QString &key) {
            QVERIFY(QMetaObject::invokeMethod(loader.get(), "handleImageError",
                                             Q_ARG(QVariant, QString("network")),
                                             Q_ARG(QVariant, QString("obsolete")),
                                             Q_ARG(QVariant, generation), Q_ARG(QVariant, key)));
            QVERIFY(QMetaObject::invokeMethod(loader.get(), "handleImageResponse",
                                             Q_ARG(QVariant, QString("obsolete.jpg")),
                                             Q_ARG(QVariant, generation), Q_ARG(QVariant, key)));
        };
        deliver(oldGeneration, sourceKey);
        deliver(currentGeneration, "api:" + b);
        QVERIFY(loader->property("fetchPending").toBool());
        QVERIFY(loader->property("currentImageUrl").toString().isEmpty());
        QCOMPARE(errors.count(), 0);
        QTRY_VERIFY(!loader->property("currentImageUrl").toString().isEmpty());
        QCOMPARE(loader->property("cachedSourceKey").toString(), sourceKey);
        QVERIFY(QFileInfo::exists(loader->property("cachedImagePath").toString()));

        const QString currentUrl = loader->property("currentImageUrl").toString();
        QVERIFY(QMetaObject::invokeMethod(loader.get(), "reportPresentationError",
                                         Q_ARG(QVariant, currentUrl), Q_ARG(QVariant, oldGeneration)));
        QCOMPARE(errors.count(), 0);
        QVERIFY(QMetaObject::invokeMethod(loader.get(), "reportPresentationError",
                                         Q_ARG(QVariant, currentUrl), Q_ARG(QVariant, currentGeneration)));
        QCOMPARE(errors.count(), 1);
        QCOMPARE(errors.at(0).at(2).toString(), QStringLiteral("presentation"));
        QCOMPARE(errors.at(0).at(5).toBool(), true);
        QVERIFY(loader->property("currentImageUrl").toString().isEmpty());
    }

    void coverVisualsHoverBlurNoPillAndDynamicToolbar()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString coverPath = tempDir.filePath(QStringLiteral("rich_cover.png"));
        QVERIFY(makeRichCoverWallpaper().save(coverPath));

        const qreal dpr = qGuiApp->devicePixelRatio();
        OffscreenQmlScene scene(
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuDeviceDetailPane.qml")),
            760, 560, dpr);
        QVERIFY(scene.isReady());

        QQuickItem* root = scene.rootItem();
        QVERIFY(root != nullptr);
        root->setProperty("deviceName", QStringLiteral("RemoteHost"));
        root->setProperty("online", true);
        root->setProperty("paired", true);
        root->setProperty("connectionState", QStringLiteral("disconnected"));
        root->setProperty("isNetworkBackground", true);
        root->setProperty("coverSource", QUrl::fromLocalFile(coverPath));

        QVariantList customTools;
        auto addTool = [&](const QString& id, const QString& label, const QString& icon, bool enabled) {
            QVariantMap m;
            m["id"] = id;
            m["label"] = label;
            m["icon"] = icon;
            m["enabled"] = enabled;
            customTools.append(m);
        };
        addTool(QStringLiteral("diagnostics"), QStringLiteral("连接诊断"), QStringLiteral("diagnostics"), true);
        addTool(QStringLiteral("select_address"), QStringLiteral("地址选择"), QStringLiteral("network-signal"), true);
        addTool(QStringLiteral("display_target"), QStringLiteral("显示目标"), QStringLiteral("display"), true);
        addTool(QStringLiteral("wake_on_lan"), QStringLiteral("远程开机"), QStringLiteral("wake-power"), false);
        addTool(QStringLiteral("stream_settings"), QStringLiteral("串流参数"), QStringLiteral("settings"), true);
        root->setProperty("toolbarTools", customTools);

        // Move mouse outside cover for clean default state
        scene.sendMouseMove(QPointF(8, 8));
        scene.settleAndRender(240);

        QQuickItem* coverArea = root->findChild<QQuickItem*>(QStringLiteral("coverArea"));
        QQuickItem* coverEffect = root->findChild<QQuickItem*>(QStringLiteral("coverEffect"));
        QQuickItem* coverHoverScrim = root->findChild<QQuickItem*>(QStringLiteral("coverHoverScrim"));
        QQuickItem* coverEnterPrompt = root->findChild<QQuickItem*>(QStringLiteral("coverEnterPrompt"));
        QQuickItem* coverEnterLabel = root->findChild<QQuickItem*>(QStringLiteral("coverEnterLabel"));
        QQuickItem* coverEnterArrow = root->findChild<QQuickItem*>(QStringLiteral("coverEnterArrow"));
        QQuickItem* actionBar = root->findChild<QQuickItem*>(QStringLiteral("actionBar"));
        QQuickItem* moreToolsBtn = root->findChild<QQuickItem*>(QStringLiteral("moreToolsButton"));

        QVERIFY(coverArea != nullptr);
        QVERIFY(coverEffect != nullptr);
        QVERIFY(coverHoverScrim != nullptr);
        QVERIFY(coverEnterPrompt != nullptr);
        QVERIFY(coverEnterLabel != nullptr);
        QVERIFY(coverEnterArrow != nullptr);
        QVERIFY(actionBar != nullptr);
        QVERIFY(moreToolsBtn != nullptr);

        // ActionBar geometry invariant (protects RC2-05)
        QCOMPARE(actionBar->height(), 54.0);
        QCOMPARE(moreToolsBtn->width(), 52.0);
        QCOMPARE(moreToolsBtn->height(), 54.0);

        // Only first 4 tools are mounted in the toolbar
        QVERIFY(findVisualChild(root, QStringLiteral("toolbarSlot_diagnostics")) != nullptr);
        QVERIFY(findVisualChild(root, QStringLiteral("toolbarSlot_select_address")) != nullptr);
        QVERIFY(findVisualChild(root, QStringLiteral("toolbarSlot_display_target")) != nullptr);
        QVERIFY(findVisualChild(root, QStringLiteral("toolbarSlot_wake_on_lan")) != nullptr);
        QVERIFY(findVisualChild(root, QStringLiteral("toolbarSlot_stream_settings")) == nullptr);

        // Default state assertions
        QCOMPARE(coverArea->property("coverHovered").toBool(), false);
        QVERIFY(coverArea->property("hoverBlurAmount").toReal() < 0.001);
        QCOMPARE(coverEffect->property("blurEnabled").toBool(), false);
        QVERIFY(coverHoverScrim->opacity() < 0.001);

        const QImage defaultFrame = scene.renderFrame();
        QVERIFY(!defaultFrame.isNull());

        const QPointF coverOrigin = coverArea->mapToScene(QPointF(0, 0));
        const qreal cw = coverArea->width();
        const qreal ch = coverArea->height();
        const QColor contentBg(0xF7, 0xFB, 0xFE);
        const QColor oldBluePill(0x3B, 0x7E, 0xEF);

        // 1. Top 8 dp corners clean in default state
        QVERIFY(colorClose(sampleLogical(defaultFrame, dpr, coverOrigin.x() + 0.5, coverOrigin.y() + 0.5), contentBg, 10));
        QVERIFY(colorClose(sampleLogical(defaultFrame, dpr, coverOrigin.x() + cw - 1.5, coverOrigin.y() + 0.5), contentBg, 10));

        // 2. No solid blue capsule in center of cover
        const QRectF oldPillRect(coverOrigin.x() + cw * 0.5 - 80.0, coverOrigin.y() + ch * 0.5 - 20.0, 160.0, 40.0);
        QVERIFY2(!hasPixelMatching(defaultFrame, dpr, oldPillRect, oldBluePill, 14),
                 "Old blue pill button (#3B7EEF) should not exist in center of cover");

        // 3. Bottom-centered white text + right arrow present
        const QPointF promptPosDefault = coverEnterPrompt->mapToScene(QPointF(0, 0));
        const QPointF labelPos = coverEnterLabel->mapToScene(QPointF(0, 0));
        const QPointF arrowPos = coverEnterArrow->mapToScene(QPointF(0, 0));
        QVERIFY2(promptPosDefault.y() - coverOrigin.y() > 170.0, "Enter desktop prompt must sit near bottom of cover");
        QVERIFY(qAbs((promptPosDefault.x() + coverEnterPrompt->width() * 0.5) - (coverOrigin.x() + cw * 0.5)) < 2.0);
        QVERIFY(arrowPos.x() > labelPos.x() + coverEnterLabel->width() * 0.8);

        const QRectF labelRect(labelPos.x() - 2, labelPos.y() - 2, coverEnterLabel->width() + 4, coverEnterLabel->height() + 4);
        const QRectF arrowRect(arrowPos.x() - 2, arrowPos.y() - 2, coverEnterArrow->width() + 4, coverEnterArrow->height() + 4);
        const int defaultLabelWhite = countBrightWhitePixels(defaultFrame, dpr, labelRect, 220);
        const int defaultArrowWhite = countBrightWhitePixels(defaultFrame, dpr, arrowRect, 220);
        QVERIFY2(defaultLabelWhite >= 20, qPrintable(QStringLiteral("Expected white text pixels, got %1").arg(defaultLabelWhite)));
        QVERIFY2(defaultArrowWhite >= 10, qPrintable(QStringLiteral("Expected white arrow pixels, got %1").arg(defaultArrowWhite)));

        // Save default 4K/200% screenshot
        const QString evidenceDir = QStringLiteral(MOONLIGHT_EVIDENCE_DIR);
        QDir().mkpath(evidenceDir);
        const QString defaultShotPath = evidenceDir + QStringLiteral("/rc3_06_cover_default.png");
        QVERIFY(defaultFrame.save(defaultShotPath));

        // Measure default sharpness & brightness on upper-middle textured region (avoiding bottom scrim)
        const QRectF sampleRegion(coverOrigin.x() + 80.0, coverOrigin.y() + 44.0, cw - 160.0, 96.0);
        const double defaultSharpness = regionGradientEnergy(defaultFrame, dpr, sampleRegion);
        const double defaultLuma = regionMeanLuma(defaultFrame, dpr, sampleRegion);
        qInfo() << "Default cover sharpness:" << defaultSharpness << "luma:" << defaultLuma;
        QVERIFY(defaultSharpness > 30.0);

        // Hover onto cover center and let 200ms OutCubic blur + scrim animations settle
        scene.sendMouseMove(QPointF(coverOrigin.x() + cw * 0.5, coverOrigin.y() + ch * 0.45));
        scene.settleAndRender(340);

        QCOMPARE(coverArea->property("coverHovered").toBool(), true);
        QVERIFY(coverArea->property("hoverBlurAmount").toReal() > 0.40);
        QCOMPARE(coverEffect->property("blurEnabled").toBool(), true);
        QVERIFY(coverHoverScrim->opacity() > 0.22);

        const QImage hoverFrame = scene.renderFrame();
        QVERIFY(!hoverFrame.isNull());

        const double hoverSharpness = regionGradientEnergy(hoverFrame, dpr, sampleRegion);
        const double hoverLuma = regionMeanLuma(hoverFrame, dpr, sampleRegion);
        qInfo() << "Hover cover sharpness:" << hoverSharpness << "luma:" << hoverLuma;
        QVERIFY2(hoverSharpness < defaultSharpness * 0.55,
                 qPrintable(QStringLiteral("Expected blur to reduce gradient energy: default=%1 hover=%2")
                            .arg(defaultSharpness).arg(hoverSharpness)));
        QVERIFY2(hoverLuma < defaultLuma * 0.85,
                 qPrintable(QStringLiteral("Expected hover scrim to darken cover: default=%1 hover=%2")
                            .arg(defaultLuma).arg(hoverLuma)));

        // Top 8 dp corners MUST stay clean without blur bleed!
        QVERIFY(colorClose(sampleLogical(hoverFrame, dpr, coverOrigin.x() + 0.5, coverOrigin.y() + 0.5), contentBg, 10));
        QVERIFY(colorClose(sampleLogical(hoverFrame, dpr, coverOrigin.x() + cw - 1.5, coverOrigin.y() + 0.5), contentBg, 10));

        // Bottom prompt remains stable and crisp white
        const QPointF promptPosHover = coverEnterPrompt->mapToScene(QPointF(0, 0));
        QCOMPARE(promptPosHover, promptPosDefault);
        QVERIFY(countBrightWhitePixels(hoverFrame, dpr, labelRect, 220) >= 20);
        QVERIFY(countBrightWhitePixels(hoverFrame, dpr, arrowRect, 220) >= 10);

        // Save hover 4K/200% screenshot
        const QString hoverShotPath = evidenceDir + QStringLiteral("/rc3_06_cover_hover.png");
        QVERIFY(hoverFrame.save(hoverShotPath));

        // Move mouse away -> blur & dark scrim recover cleanly
        scene.sendMouseMove(QPointF(8, 8));
        scene.settleAndRender(340);
        QCOMPARE(coverArea->property("coverHovered").toBool(), false);
        QVERIFY(coverArea->property("hoverBlurAmount").toReal() < 0.001);
        QCOMPARE(coverEffect->property("blurEnabled").toBool(), false);
        QVERIFY(coverHoverScrim->opacity() < 0.001);
        const QImage restoredFrame = scene.renderFrame();
        const double restoredSharpness = regionGradientEnergy(restoredFrame, dpr, sampleRegion);
        QVERIFY2(qAbs(restoredSharpness - defaultSharpness) < defaultSharpness * 0.05,
                 qPrintable(QStringLiteral("Sharpness did not recover: default=%1 restored=%2")
                            .arg(defaultSharpness).arg(restoredSharpness)));

        // Dynamic toolbar clicks & disabled item guard & moreTools button
        QSignalSpy toolSpy(root, SIGNAL(toolActionClicked(QString)));
        QSignalSpy moreSpy(root, SIGNAL(moreToolsClicked()));

        QQuickItem* diagSlot = findVisualChild(root, QStringLiteral("toolbarSlot_diagnostics"));
        QQuickItem* wolSlot = findVisualChild(root, QStringLiteral("toolbarSlot_wake_on_lan"));
        const QPointF diagCenter = diagSlot->mapToScene(QPointF(diagSlot->width() * 0.5, diagSlot->height() * 0.5));
        const QPointF wolCenter = wolSlot->mapToScene(QPointF(wolSlot->width() * 0.5, wolSlot->height() * 0.5));
        const QPointF moreCenter = moreToolsBtn->mapToScene(QPointF(moreToolsBtn->width() * 0.5, moreToolsBtn->height() * 0.5));

        scene.sendMouseClick(diagCenter);
        QTRY_COMPARE(toolSpy.count(), 1);
        QCOMPARE(toolSpy.at(0).at(0).toString(), QStringLiteral("diagnostics"));

        // Disabled WOL slot must ignore click
        scene.sendMouseClick(wolCenter);
        QTest::qWait(50);
        QCOMPARE(toolSpy.count(), 1);

        scene.sendMouseClick(moreCenter);
        QTRY_COMPARE(moreSpy.count(), 1);

        // Cover right-click menu signals
        QSignalSpy changeBgSpy(root, SIGNAL(changeBackgroundClicked()));
        QSignalSpy refreshBgSpy(root, SIGNAL(refreshBackgroundClicked()));
        QSignalSpy saveBgSpy(root, SIGNAL(saveBackgroundClicked()));

        auto clickCoverMenuItem = [&](const QString& key) {
            scene.sendMouseClick(QPointF(coverOrigin.x() + 140, coverOrigin.y() + 100), Qt::RightButton);
            scene.settleAndRender(80);
            QQuickItem* menuRow = findVisualChild(root->window()->contentItem(), QStringLiteral("coverMenu_") + key);
            if (!menuRow) {
                menuRow = root->findChild<QQuickItem*>(QStringLiteral("coverMenu_") + key);
            }
            QVERIFY2(menuRow != nullptr, qPrintable(QStringLiteral("Missing coverMenu_") + key));
            QVERIFY(menuRow->isVisible());
            const QPointF pt = menuRow->mapToScene(QPointF(menuRow->width() * 0.5, menuRow->height() * 0.5));
            scene.sendMouseClick(pt, Qt::LeftButton);
            scene.settleAndRender(60);
        };

        clickCoverMenuItem(QStringLiteral("changeBg"));
        QCOMPARE(changeBgSpy.count(), 1);
        clickCoverMenuItem(QStringLiteral("refreshBg"));
        QCOMPARE(refreshBgSpy.count(), 1);
        clickCoverMenuItem(QStringLiteral("saveBg"));
        QCOMPARE(saveBgSpy.count(), 1);
    }

    void deviceActionMenuBackgroundActions()
    {
        const qreal dpr = qGuiApp->devicePixelRatio();
        // Wrap Popup inside a lightweight Item host
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickRenderControl rc;
        QQuickWindow win(&rc);
        win.setGeometry(0, 0, 400, 400);

        QQmlComponent comp(&engine);
        comp.setData(
            "import QtQuick\n"
            "import \"uu\"\n"
            "Item {\n"
            "    width: 400; height: 400\n"
            "    UuDeviceActionMenu { id: menu; objectName: \"actionMenu\" }\n"
            "}\n",
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/rc3_06_menu_host.qml")));
        QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
        std::unique_ptr<QQuickItem> host(qobject_cast<QQuickItem*>(comp.create()));
        QVERIFY(host != nullptr);
        host->setParentItem(win.contentItem());

        QObject* menu = host->findChild<QObject*>(QStringLiteral("actionMenu"));
        QVERIFY(menu != nullptr);
        QCOMPARE(menu->property("showRefreshWallpaper").toBool(), false);
        QCOMPARE(menu->property("canChangeBackground").toBool(), true);

        QSignalSpy changeSpy(menu, SIGNAL(changeBackgroundTriggered()));
        QSignalSpy refreshSpy(menu, SIGNAL(refreshBackgroundTriggered()));

        menu->setProperty("showRefreshWallpaper", true);
        QCOMPARE(menu->property("showRefreshWallpaper").toBool(), true);
        QMetaObject::invokeMethod(menu, "open");
        QCoreApplication::processEvents();

        // Trigger via menu rows in contentItem
        QQuickItem* contentItem = menu->property("contentItem").value<QQuickItem*>();
        QVERIFY(contentItem != nullptr);
        QVariantList entries = contentItem->property("menuEntries").toList();
        bool foundChange = false;
        bool foundRefresh = false;
        for (const QVariant& v : entries) {
            const QVariantMap m = v.toMap();
            if (m.value("key").toString() == QStringLiteral("changeBg")) {
                foundChange = m.value("visible").toBool();
            } else if (m.value("key").toString() == QStringLiteral("refreshBg")) {
                foundRefresh = m.value("visible").toBool();
            }
        }
        QVERIFY(foundChange);
        QVERIFY(foundRefresh);

        // Hide refresh when not network source
        menu->setProperty("showRefreshWallpaper", false);
        entries = contentItem->property("menuEntries").toList();
        for (const QVariant& v : entries) {
            const QVariantMap m = v.toMap();
            if (m.value("key").toString() == QStringLiteral("refreshBg")) {
                QCOMPARE(m.value("visible").toBool(), false);
            }
        }

        // Verify signals are invokable / well-formed
        QMetaObject::invokeMethod(menu, "changeBackgroundTriggered");
        QMetaObject::invokeMethod(menu, "refreshBackgroundTriggered");
        QCOMPARE(changeSpy.count(), 1);
        QCOMPARE(refreshSpy.count(), 1);
        Q_UNUSED(dpr);
    }
private:
    static const char *errorSignal()
    {
        return SIGNAL(backgroundError(QString,QString,QString,int,QString,bool));
    }

    static std::unique_ptr<QObject> createLoader(QQmlEngine &engine)
    {
        engine.addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));
        QQmlComponent component(&engine,
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuBackgroundLoader.qml")));
        if (!component.isReady()) {
            qWarning() << component.errors();
            return {};
        }
        return std::unique_ptr<QObject>(component.createWithInitialProperties({
            {"deferredRefreshDelayMs", 50}
        }));
    }

    QTemporaryDir m_cache;
};

int main(int argc, char* argv[])
{
    // Strictly offscreen D3D11 RHI — never spawn a foreground desktop window.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "rhi");
    qputenv("QSG_RHI_BACKEND", "d3d11");
    if (qEnvironmentVariableIsEmpty("QT_SCALE_FACTOR")) {
        qputenv("QT_SCALE_FACTOR", "2");
    }

    QStandardPaths::setTestModeEnabled(true);
    QNetworkProxyFactory::setUseSystemConfiguration(false);
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QGuiApplication app(argc, argv);
    // Prefer OpenSSL for the local HTTPS server. This must precede TLS use
    // so both the server and the production network manager use that backend.
#ifdef Q_OS_WIN
    const QDir opensslDir(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/../libs/windows/lib/x64"));
    QLibrary crypto(opensslDir.filePath(QStringLiteral("libcrypto-3-x64.dll")));
    QLibrary ssl(opensslDir.filePath(QStringLiteral("libssl-3-x64.dll")));
    if (crypto.load())
        ssl.load();
#endif
    if (QSslSocket::availableBackends().contains(QStringLiteral("openssl")))
        QSslSocket::setActiveBackend(QStringLiteral("openssl"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyhbd.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/consola.ttf"));
    app.setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));

    QCoreApplication::setOrganizationName(QStringLiteral("MoonlightTestRC306"));
    QCoreApplication::setApplicationName(QStringLiteral("rc3_cover_and_bg"));

    QTemporaryDir isolatedSettingsDir;
    if (!isolatedSettingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, isolatedSettingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, isolatedSettingsDir.path());

    CoverAndBgTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "main.moc"
