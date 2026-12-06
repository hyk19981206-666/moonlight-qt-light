#include "imageutils.h"
#include "pipwbackground.h"

#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrlQuery>
#include <QThread>
#include <QTimer>

#include <limits>
#include <memory>

namespace {

bool isNetworkUrl(const QUrl &url)
{
    return url.isValid() && !url.host().isEmpty() &&
           (url.scheme() == "http" || url.scheme() == "https");
}

bool allowsBackgroundHop(const QUrl &from, const QUrl &to)
{
    return isNetworkUrl(to) && (from.scheme() != "https" || to.scheme() == "https");
}

QString localPathFromUrlOrPath(const QString &value)
{
    const QUrl url(value);
    if (url.isLocalFile()) {
        return url.toLocalFile();
    }

    const QFileInfo fileInfo(value);
    return fileInfo.isAbsolute() ? fileInfo.absoluteFilePath() : QString();
}

bool hasSupportedBackgroundExtension(const QString &filePath)
{
    static const QStringList allowedExtensions = {"jpg", "jpeg", "png", "webp", "bmp"};
    return allowedExtensions.contains(QFileInfo(filePath).suffix().toLower());
}

QString reviewedImageExtension(const QByteArray &data)
{
    if (data.startsWith(QByteArray::fromHex("ffd8ff")))
        return "jpg";
    if (data.startsWith(QByteArray::fromHex("89504e470d0a1a0a")))
        return "png";
    if (data.startsWith("RIFF") && data.mid(8, 4) == "WEBP")
        return "webp";
    if (data.startsWith("GIF87a") || data.startsWith("GIF89a"))
        return "gif";
    if (data.startsWith("BM"))
        return "bmp";
    if (data.mid(4, 4) == "ftyp" &&
        (data.mid(8, 32).contains("avif") || data.mid(8, 32).contains("avis")))
        return "avif";
    return {};
}

bool writeNewImage(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return false;
    const bool written = file.write(bytes) == bytes.size() && file.flush();
    file.close();
    if (!written || file.error() != QFileDevice::NoError) {
        file.remove();
        return false;
    }
    return true;
}

bool publishCachedImage(const QString &sourcePath, const QString &destinationPath)
{
    if (QFileInfo(destinationPath).isSymLink())
        return false;
    QFile source(sourcePath);
    QSaveFile destination(destinationPath);
    if (!source.open(QIODevice::ReadOnly) || !destination.open(QIODevice::WriteOnly))
        return false;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(64 * 1024);
        if (chunk.isEmpty() || destination.write(chunk) != chunk.size())
            return false;
    }
    return source.error() == QFileDevice::NoError && destination.commit();
}

QString originalFormatDestination(const QUrl &requestedUrl, const QString &extension)
{
    QString path = requestedUrl.toLocalFile();
    if (!path.isEmpty() && QFileInfo(path).suffix().compare(extension, Qt::CaseInsensitive) != 0) {
        const QFileInfo requested(path);
        path = requested.dir().filePath(requested.completeBaseName() + "." + extension);
    }
    return path;
}

QUrl extractBingWallpaperImageUrl(const QByteArray &payload, const QUrl &baseUrl)
{
    const QByteArray trimmed = payload.trimmed();
    if (!trimmed.startsWith('{')) {
        return {};
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return {};
    }

    const QJsonValue imagesVal = doc.object().value(QStringLiteral("images"));
    if (!imagesVal.isArray()) {
        return {};
    }
    const QJsonArray images = imagesVal.toArray();
    if (images.isEmpty() || !images.first().isObject()) {
        return {};
    }

    const QString rawUrl = images.first().toObject().value(QStringLiteral("url")).toString().trimmed();
    if (rawUrl.isEmpty()) {
        return {};
    }

    const QUrl parsed(rawUrl);
    if (!parsed.isValid()) {
        return {};
    }

    QUrl resolved = parsed.isRelative() ? baseUrl.resolved(parsed) : parsed;
    return allowsBackgroundHop(baseUrl, resolved) ? resolved : QUrl();
}
}

#ifdef Q_OS_WIN
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#endif

ImageUtils::ImageUtils(QObject *parent)
    : ImageUtils(parent, WallpaperNetwork{})
{
}

ImageUtils::ImageUtils(QObject *parent, const WallpaperNetwork &wallpaperNetwork)
    : QObject(parent), m_wallpaperNetwork(wallpaperNetwork),
      m_backgroundNetworkManager(wallpaperNetwork, this)
{
}

ImageUtils::~ImageUtils()
{
    cancelBackgroundFetch();
}

void ImageUtils::saveImageToFile(const QString &imageUrl, const QUrl &localPath)
{
    if (!m_pendingExport.bytes.isEmpty() && m_pendingExport.source == imageUrl) {
        const QString destination = originalFormatDestination(localPath, m_pendingExport.extension);
        const bool verified =
            QCryptographicHash::hash(m_pendingExport.bytes, QCryptographicHash::Md5) ==
            m_pendingExport.digest;
        const bool written =
            verified && !destination.isEmpty() && writeNewImage(destination, m_pendingExport.bytes);
        cancelBackgroundExport();
        emit saveCompleted(written, written ? destination : tr("Unable to write file"));
        return;
    }
    cancelBackgroundExport();
    const QString exportedUrl = backgroundExportUrl(imageUrl);
    if (exportedUrl.isEmpty()) {
        emit saveCompleted(
            false,
            tr("The background image is no longer available. Please refresh it and try again."));
        return;
    }
    if (exportedUrl != imageUrl &&
        !isReviewedBackground(localPathFromUrlOrPath(imageUrl), m_backgroundApiUrl.toString())) {
        emit saveCompleted(
            false,
            tr("The background image is no longer available. Please refresh it and try again."));
        return;
    }
    QNetworkAccessManager *manager = new QNetworkAccessManager(this);
    QNetworkReply *reply = manager->get(QNetworkRequest(QUrl(exportedUrl)));
    const auto reviewed = m_reviewedBackgrounds.constFind(localPathFromUrlOrPath(imageUrl));
    const QByteArray expectedDigest =
        reviewed == m_reviewedBackgrounds.cend() ? QByteArray() : reviewed->originalDigest;
    QString destination = localPath.toLocalFile();
    if (!expectedDigest.isEmpty()) {
        const QString extension = QFileInfo(reviewed->originalPath).suffix();
        if (QFileInfo(destination).suffix().compare(extension, Qt::CaseInsensitive) != 0) {
            const QFileInfo requested(destination);
            destination = requested.dir().filePath(requested.completeBaseName() + "." + extension);
        }
    }

    connect(reply, &QNetworkReply::finished, this,
            [this, manager, reply, destination, expectedDigest]() {
                if (reply->error() == QNetworkReply::NoError) {
                    const QByteArray payload = reply->readAll();
                    if (!expectedDigest.isEmpty() &&
                        QCryptographicHash::hash(payload, QCryptographicHash::Md5) !=
                            expectedDigest) {
                        emit saveCompleted(false, tr("The background image is no longer available. "
                                                     "Please refresh it and try again."));
                        reply->deleteLater();
                        manager->deleteLater();
                        return;
                    }
                    const QString filePath = destination;
                    const bool written = !filePath.isEmpty() && writeNewImage(filePath, payload);
                    emit saveCompleted(written, written ? filePath : tr("Unable to write file"));
                } else {
                    emit saveCompleted(false, reply->errorString());
                }

                reply->deleteLater();
                manager->deleteLater();
            });
}

QString ImageUtils::backgroundExportUrl(const QString &imageUrl) const
{
    if (!m_pendingExport.bytes.isEmpty() && m_pendingExport.source == imageUrl) {
        return m_pendingExport.originalUrl;
    }
    const auto found = m_reviewedBackgrounds.constFind(localPathFromUrlOrPath(imageUrl));
    return found == m_reviewedBackgrounds.cend()
               ? imageUrl
               : QUrl::fromLocalFile(found->originalPath).toString();
}

bool ImageUtils::prepareBackgroundExport(const QString &imageUrl)
{
    cancelBackgroundExport();
    const QString path = localPathFromUrlOrPath(imageUrl);
    if (!m_reviewedBackgrounds.contains(path) &&
        QFileInfo(path).fileName().startsWith("pipw-preview-")) {
        restoreReviewedBackground(path,
                                  QFileInfo(path).fileName().startsWith("pipw-preview-phone-"));
    }
    const auto found = m_reviewedBackgrounds.constFind(path);
    if (found == m_reviewedBackgrounds.cend()) {
        // A retired Pipw preview must not silently become an ordinary export.
        if (QFileInfo(path).fileName().startsWith("pipw-preview-")) {
            emit saveCompleted(false, tr("The background image is no longer available. Please "
                                         "refresh it and try again."));
            return false;
        }
        return !imageUrl.isEmpty();
    }
    QFile original(found->originalPath);
    if (!original.open(QIODevice::ReadOnly) || original.size() > 20 * 1024 * 1024) {
        emit saveCompleted(
            false,
            tr("The background image is no longer available. Please refresh it and try again."));
        return false;
    }
    const QByteArray bytes = original.read(20 * 1024 * 1024 + 1);
    const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Md5);
    if (original.error() != QFileDevice::NoError || bytes.isEmpty() ||
        bytes.size() > 20 * 1024 * 1024 || digest != found->originalDigest ||
        !m_wallpaperNetwork.reviewIndex().accepts(digest, found->phone)) {
        emit saveCompleted(
            false,
            tr("The background image is no longer available. Please refresh it and try again."));
        return false;
    }
    m_pendingExport.source = imageUrl;
    m_pendingExport.originalUrl = QUrl::fromLocalFile(found->originalPath).toString();
    m_pendingExport.extension = QFileInfo(found->originalPath).suffix();
    m_pendingExport.bytes = bytes;
    m_pendingExport.digest = digest;
    return true;
}

void ImageUtils::cancelBackgroundExport()
{
    m_pendingExport = {};
}

QUrl ImageUtils::backgroundExportDirectory()
{
    const QString directory =
        QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/vplus";
    if (!QDir().mkpath(directory)) {
        emit saveCompleted(false, tr("Unable to create the background export directory"));
        return {};
    }
    return QUrl::fromLocalFile(directory);
}

bool ImageUtils::isPipwSource(const QString &url) const
{
    return PipwUrlPolicy::handles(QUrl(url));
}

QString ImageUtils::localFileUrl(const QString &path) const
{
    const QString localPath = localPathFromUrlOrPath(path);
    return localPath.isEmpty() ? QString() : QUrl::fromLocalFile(localPath).toString(QUrl::FullyEncoded);
}

bool ImageUtils::isDecodableBackground(const QString &path) const
{
    const QString localPath = localPathFromUrlOrPath(path);
    const QFileInfo info(localPath);
    return !localPath.isEmpty() && info.isFile() && !QImageReader(localPath).read().isNull();
}

QVariantMap ImageUtils::readBackgroundCache(const QString &category) const
{
    QSettings settings;
    if (!category.isEmpty())
        settings.beginGroup(category);
    return {
        { "path", settings.value("cachedImagePath").toString() },
        { "sourceKey", settings.value("cachedSourceKey").toString() },
        { "refreshedAt", settings.value("lastRefreshTime", 0).toDouble() }
    };
}

bool ImageUtils::writeBackgroundCache(const QString &category, const QString &path,
                                     const QString &sourceKey, double refreshedAt,
                                     bool migrated) const
{
    QSettings settings;
    if (category.isEmpty() || !settings.isWritable())
        return false;
    settings.beginGroup(category);
    settings.setValue("cachedImagePath", path);
    settings.setValue("cachedSourceKey", sourceKey);
    settings.setValue("lastRefreshTime", refreshedAt);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return false;
    if (migrated) {
        settings.setValue("legacyCacheMigrated", true);
        settings.sync();
    }
    return settings.status() == QSettings::NoError;
}

QString ImageUtils::backgroundSourceToken(const QString &sourceKey) const
{
    const int separator = sourceKey.indexOf(':');
    const QString prefix = sourceKey.left(separator);
    if (prefix != "api" && prefix != "pipw-reviewed-v1")
        return sourceKey;
    const auto hash = QCryptographicHash::hash(sourceKey.toUtf8(), QCryptographicHash::Sha256);
    return prefix + ":" + QString::fromLatin1(hash.toHex());
}

QString ImageUtils::backgroundProvider(const QString &url) const
{
    const QUrl target(url);
    if (PipwUrlPolicy::handles(target))
        return "pipw";
    if (target.host() == "picsum.photos")
        return "picsum";
    if ((target.host() == "bing.com" || target.host().endsWith(".bing.com")) &&
        target.path().endsWith("/HPImageArchive.aspx", Qt::CaseInsensitive))
        return "bing";
    return "custom";
}

bool ImageUtils::isReviewedBackground(const QString &path, const QString &apiUrl)
{
    const bool phone = QUrlQuery(QUrl(apiUrl)).queryItemValue("phone") == "true";
    const auto found = m_reviewedBackgrounds.constFind(path);
    if (found == m_reviewedBackgrounds.cend())
        return restoreReviewedBackground(path, phone);
    if (found->phone != phone)
        return false;
    QFile original(found->originalPath);
    QFile preview(path);
    QCryptographicHash digest(QCryptographicHash::Md5);
    if (!original.open(QIODevice::ReadOnly) || original.size() > 20 * 1024 * 1024 ||
        !digest.addData(&original) || digest.result() != found->originalDigest ||
        !m_wallpaperNetwork.reviewIndex().accepts(digest.result(), found->phone))
        return false;
    digest.reset();
    if (preview.open(QIODevice::ReadOnly) && digest.addData(&preview) &&
        digest.result() == found->previewDigest)
        return true;
    preview.close();
    return restoreReviewedBackground(path, phone);
}

QString ImageUtils::wallpaperCacheDirectory() const
{
    return m_wallpaperNetwork.cacheDirectory.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/vplus-backgrounds"
        : m_wallpaperNetwork.cacheDirectory;
}

bool ImageUtils::restoreReviewedBackground(const QString &path, bool phone)
{
    // A disk filename is only a lookup key, never evidence of approval. Check
    // the original against the current index and derive the preview again.
    const QFileInfo previewInfo(path);
    const QDir cache(wallpaperCacheDirectory());
    const QRegularExpression namePattern("^pipw-preview-(pc|phone)-([0-9a-f]{32})\\.jpg$");
    const auto match = namePattern.match(previewInfo.fileName());
    if (!previewInfo.isAbsolute() || previewInfo.isSymLink() || cache.canonicalPath().isEmpty() ||
        previewInfo.dir().canonicalPath() != cache.canonicalPath() || !match.hasMatch() ||
        (match.captured(1) == "phone") != phone)
        return false;
    const QByteArray expectedDigest = QByteArray::fromHex(match.captured(2).toLatin1());
    if (!m_wallpaperNetwork.reviewIndex().accepts(expectedDigest, phone))
        return false;
    const QString originalBase = "pipw-original-" + match.captured(1) + "-" + match.captured(2);
    const QStringList extensions = { "jpg", "jpeg", "png", "webp", "avif", "gif", "bmp" };
    for (const QString &extension : extensions) {
        const QString originalPath = cache.filePath(originalBase + "." + extension);
        const QFileInfo originalInfo(originalPath);
        QFile original(originalPath);
        if (!originalInfo.isFile() || originalInfo.isSymLink() ||
            !original.open(QIODevice::ReadOnly) || original.size() > 20 * 1024 * 1024)
            continue;
        const QByteArray bytes = original.read(20 * 1024 * 1024 + 1);
        const bool readSuccessfully = original.error() == QFileDevice::NoError;
        original.close();
        if (!readSuccessfully || bytes.isEmpty() || bytes.size() > 20 * 1024 * 1024 ||
            QCryptographicHash::hash(bytes, QCryptographicHash::Md5) != expectedDigest ||
            reviewedImageExtension(bytes) != extension)
            continue;
        QString failureStage;
        const QString rebuiltPath = decodeAndSaveBackground(bytes, true, cache.absolutePath(), failureStage);
        if (rebuiltPath.isEmpty())
            return false;
        QFile rebuilt(rebuiltPath);
        QCryptographicHash hash(QCryptographicHash::Md5);
        const bool restored = rebuilt.open(QIODevice::ReadOnly) && hash.addData(&rebuilt) &&
                              publishCachedImage(rebuiltPath, path);
        rebuilt.close();
        QFile::remove(rebuiltPath);
        if (!restored)
            return false;
        m_reviewedBackgrounds.insert(path, { originalPath, expectedDigest, hash.result(), phone });
        return true;
    }
    return false;
}

void ImageUtils::cancelBackgroundFetch()
{
    ++m_backgroundGeneration;
    if (m_pipwDownloader) {
        m_pipwDownloader->disconnect(this);
        m_pipwDownloader->cancel();
        m_pipwDownloader->deleteLater();
        m_pipwDownloader.clear();
    }
    if (m_backgroundReply) {
        m_backgroundReply->disconnect(this);
        m_backgroundReply->abort();
        m_backgroundReply->deleteLater();
        m_backgroundReply.clear();
    }
    m_backgroundFetchInProgress = false;
    m_backgroundJsonRedirected = false;
    m_backgroundRequestUrl = QUrl();
}

bool ImageUtils::fetchAndSaveRandomBackground(const QString &apiUrl)
{
    return fetchBackgroundForSource(apiUrl, 0, {});
}

bool ImageUtils::fetchBackgroundForSource(const QString &apiUrl, int generation,
                                         const QString &sourceKey)
{
    if (m_backgroundFetchInProgress) {
        emit backgroundBusy();
        return false;
    }

    cancelBackgroundFetch();
    m_requestGeneration = generation;
    m_requestSourceKey = sourceKey;
    m_backgroundApiUrl = QUrl(apiUrl);
    m_backgroundRequestUrl = m_backgroundApiUrl;
    m_backgroundRedirects = 0;
    m_backgroundFetchInProgress = true;
    if (!isNetworkUrl(m_backgroundApiUrl)) {
        const quint64 generation = m_backgroundGeneration;
        QTimer::singleShot(0, this, [this, generation]() {
            if (generation == m_backgroundGeneration)
                failBackground("network", tr("Invalid background image URL"));
        });
        return false;
    }

    m_backgroundAttempt = 0;
    if (PipwUrlPolicy::handles(m_backgroundApiUrl)) {
        auto *downloader = new PipwBackgroundDownloader(this, m_wallpaperNetwork);
        const quint64 generation = m_backgroundGeneration;
        m_pipwDownloader = downloader;
        connect(downloader, &PipwBackgroundDownloader::ready, this,
                [this, generation](const QByteArray &bytes) {
                    if (generation == m_backgroundGeneration)
                        decodeBackground(bytes, true);
                });
        connect(downloader, &PipwBackgroundDownloader::failed, this,
                [this, generation](const QString &stage, const QString &message) {
                    if (generation == m_backgroundGeneration)
                        failBackground(stage, message);
                });
        downloader->start(m_backgroundApiUrl);
        return true;
    }
    startBackgroundRequest();
    return true;
}

void ImageUtils::startBackgroundRequest()
{
    ++m_backgroundAttempt;
    const quint64 generation = m_backgroundGeneration;
    const QUrl targetUrl = m_backgroundRequestUrl.isValid() ? m_backgroundRequestUrl : m_backgroundApiUrl;

    QNetworkRequest request(targetUrl);
    request.setRawHeader("User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                                       "AppleWebKit/537.36 (KHTML, like Gecko) "
                                       "Chrome/125.0.0.0 Safari/537.36");
    request.setRawHeader("Accept", "application/json,image/avif,image/webp,image/apng,image/svg+xml,image/*,*/*;q=0.8");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9,en;q=0.8");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(m_wallpaperNetwork.transferTimeoutMs);
#endif

    QNetworkReply *reply = m_backgroundNetworkManager.get(request);
    m_backgroundReply = reply;
#if QT_VERSION < QT_VERSION_CHECK(5, 15, 0)
    QTimer::singleShot(m_wallpaperNetwork.transferTimeoutMs, reply, [reply]() {
        if (reply->isRunning()) {
            reply->abort();
        }
    });
#endif
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, targetUrl]() {
        reply->deleteLater();
        if (generation != m_backgroundGeneration) {
            return;
        }
        m_backgroundReply.clear();

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400) {
            retryOrFailBackground("http", tr("Background server returned HTTP %1").arg(status),
                                  status >= 500 || status == 408 || status == 429);
            return;
        }
        const auto error = reply->error();
        if (error != QNetworkReply::NoError) {
            const bool timedOut = error == QNetworkReply::TimeoutError ||
                                  error == QNetworkReply::OperationCanceledError;
            const bool tlsFailed = error == QNetworkReply::SslHandshakeFailedError;
            retryOrFailBackground("network",
                                  timedOut ? tr("Background download timed out") :
                                  tlsFailed ? tr("Unable to establish a secure connection to the background server") :
                                              tr("Unable to connect to the background server"),
                                  !tlsFailed);
            return;
        }

        if (status >= 300 && status < 400) {
            const QUrl location = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            const QUrl target = targetUrl.resolved(location);
            if (location.isEmpty() || !allowsBackgroundHop(targetUrl, target) ||
                ++m_backgroundRedirects > 5) {
                failBackground("http", tr("Invalid background server redirect"));
                return;
            }
            // Use a separate GET so the wallpaper proxy factory sees this target URL.
            m_backgroundRequestUrl = target;
            m_backgroundAttempt = 0;
            startBackgroundRequest();
            return;
        }
        if (status < 200 || status >= 300) {
            failBackground("http", tr("Invalid background server response"));
            return;
        }

        const QByteArray responseData = reply->readAll();
        const bool expectsBingJson = targetUrl.path().endsWith("/HPImageArchive.aspx", Qt::CaseInsensitive);
        const bool looksLikeJson = reply->rawHeader("Content-Type").contains("json") ||
                                   responseData.trimmed().startsWith('{');
        if (looksLikeJson || (!m_backgroundJsonRedirected && expectsBingJson)) {
            const QUrl imageUrl = extractBingWallpaperImageUrl(responseData, targetUrl);
            if (m_backgroundJsonRedirected || imageUrl.isEmpty()) {
                failBackground("bing-json", tr("Unable to read Bing wallpaper metadata"));
                return;
            }
            m_backgroundJsonRedirected = true;
            m_backgroundRequestUrl = imageUrl;
            m_backgroundAttempt = 0;
            startBackgroundRequest();
            return;
        }
        decodeBackground(responseData, false);
    });
}

void ImageUtils::retryOrFailBackground(const QString &stage, const QString &message, bool retry)
{
    if (retry && m_backgroundAttempt < 3) {
        const quint64 generation = m_backgroundGeneration;
        QTimer::singleShot(500 * m_backgroundAttempt, this, [this, generation]() {
            if (generation == m_backgroundGeneration)
                startBackgroundRequest();
        });
        return;
    }

    failBackground(stage, message);
}

void ImageUtils::failBackground(const QString &stage, const QString &message)
{
    const int generation = m_requestGeneration;
    const QString sourceKey = m_requestSourceKey;
    cancelBackgroundFetch();
    if (sourceKey.isEmpty())
        emit backgroundError(message);
    else
        emit backgroundFailedForSource(stage, message, generation, sourceKey);
}

void ImageUtils::decodeBackground(const QByteArray &imageData, bool reviewed)
{
    const quint64 generation = m_backgroundGeneration;
    const bool phone = QUrlQuery(m_backgroundApiUrl).queryItemValue("phone") == "true";
    struct Result
    {
        QString preview;
        QString original;
        QString failureStage;
        QByteArray previewDigest;
        bool retained = false;
        ~Result()
        {
            if (!retained && !preview.isEmpty())
                QFile::remove(preview);
            if (!retained && !original.isEmpty())
                QFile::remove(original);
        }
    };
    const auto result = std::make_shared<Result>();
    const QString cacheDir = wallpaperCacheDirectory();
    QThread *worker = QThread::create([result, imageData, reviewed, cacheDir] {
        result->preview = decodeAndSaveBackground(imageData, reviewed, cacheDir, result->failureStage);
        if (reviewed && !result->preview.isEmpty()) {
            const QString extension = reviewedImageExtension(imageData);
            if (extension.isEmpty()) {
                result->failureStage = "decode";
                return;
            }
            const QString directory = QFileInfo(result->preview).absolutePath();
            QTemporaryFile original(directory + "/pipw-original-XXXXXX." + extension);
            if (original.open() && original.write(imageData) == imageData.size() &&
                original.flush()) {
                original.setAutoRemove(false);
                result->original = original.fileName();
                QFile preview(result->preview);
                QCryptographicHash hash(QCryptographicHash::Md5);
                if (preview.open(QIODevice::ReadOnly) && hash.addData(&preview)) {
                    result->previewDigest = hash.result();
                }
            }
            if (result->original.isEmpty() || result->previewDigest.isEmpty())
                result->failureStage = "cache-write";
        }
    });
    connect(
        worker, &QThread::finished, this, [this, generation, result, imageData, reviewed, phone] {
            if (generation != m_backgroundGeneration)
                return;
            if (!result->failureStage.isEmpty()) {
                if (result->failureStage == "cache-write")
                    failBackground("cache-write", tr("Unable to write the background image cache"));
                else if (reviewed && m_pipwDownloader)
                    m_pipwDownloader->rejectDecodedImage();
                else
                    retryOrFailBackground("decode", tr("Unable to decode background image"), true);
                return;
            }
            QString previewPath = result->preview;
            QString originalPath = result->original;
            if (reviewed) {
                const QByteArray originalDigest =
                    QCryptographicHash::hash(imageData, QCryptographicHash::Md5);
                const QString cacheKey =
                    QString(phone ? "phone-" : "pc-") + QString::fromLatin1(originalDigest.toHex());
                const QDir cache(QFileInfo(result->preview).absolutePath());
                previewPath = cache.filePath("pipw-preview-" + cacheKey + ".jpg");
                originalPath = cache.filePath("pipw-original-" + cacheKey + "." +
                                              QFileInfo(result->original).suffix());
                if (!m_wallpaperNetwork.reviewIndex().accepts(originalDigest, phone)) {
                    failBackground("review", tr("This background image is unavailable"));
                    return;
                }
                if (!publishCachedImage(result->original, originalPath) ||
                    !publishCachedImage(result->preview, previewPath)) {
                    failBackground("cache-write", tr("Unable to write the background image cache"));
                    return;
                }
                // Shared content-addressed files survive refresh, page destruction,
                // and process exit. Repeated downloads of an image reuse the same pair.
                m_reviewedBackgrounds.clear();
                m_reviewedBackgrounds.insert(
                    previewPath, { originalPath, originalDigest, result->previewDigest, phone });
            } else {
                m_reviewedBackgrounds.clear();
            }
            result->retained = !reviewed;
            // Both the legacy root and other loader instances may still reference older files.
            const int requestGeneration = m_requestGeneration;
            const QString sourceKey = m_requestSourceKey;
            cancelBackgroundFetch();
            if (sourceKey.isEmpty())
                emit backgroundReady(previewPath);
            else
                emit backgroundReadyForSource(previewPath, requestGeneration, sourceKey);
        });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

QString ImageUtils::decodeAndSaveBackground(const QByteArray &imageData, bool reviewed,
                                            const QString &cacheDir, QString &failureStage)
{
    QByteArray decodableData = imageData;
    QImage image;
    if (!image.loadFromData(decodableData)) {
        decodableData = convertToJpeg(decodableData);
        if (decodableData.isEmpty() || !image.loadFromData(decodableData)) {
            failureStage = "decode";
            return QString();
        }
    }

    QDir().mkpath(cacheDir);
    QTemporaryFile output(cacheDir +
                          (reviewed ? "/pipw-preview-XXXXXX.jpg" : "/background_XXXXXX.jpg"));
    if (!output.open() || !image.save(&output, "JPEG", 90) || !output.flush()) {
        failureStage = "cache-write";
        return QString();
    }
    output.setAutoRemove(false);
    return output.fileName();
}

QByteArray ImageUtils::convertToJpeg(const QByteArray &imageData)
{
    QImage image;
    if (image.loadFromData(imageData)) {
        QByteArray result;
        QBuffer buffer(&result);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "JPEG", 90);
        return result;
    }

#ifdef Q_OS_WIN
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool shouldUninitialize = SUCCEEDED(comResult);

    QByteArray result;
    IWICImagingFactory *factory = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (FAILED(hr)) goto cleanup;

    hr = factory->CreateStream(&stream);
    if (FAILED(hr)) goto cleanup;

    hr = stream->InitializeFromMemory(reinterpret_cast<BYTE *>(const_cast<char *>(imageData.data())),
                                      imageData.size());
    if (FAILED(hr)) goto cleanup;

    hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) goto cleanup;

    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr)) goto cleanup;

    {
        UINT width = 0;
        UINT height = 0;
        frame->GetSize(&width, &height);

        const qint64 stride = static_cast<qint64>(width) * 4;
        const qint64 bufferSize = stride * static_cast<qint64>(height);
        static constexpr qint64 kMaximumDecodedBytes = 512LL * 1024 * 1024;
        if (width == 0 || height == 0 ||
                width > static_cast<UINT>((std::numeric_limits<int>::max)()) ||
                height > static_cast<UINT>((std::numeric_limits<int>::max)()) ||
                stride > (std::numeric_limits<UINT>::max)() ||
                bufferSize <= 0 || bufferSize > kMaximumDecodedBytes ||
                bufferSize > (std::numeric_limits<UINT>::max)()) {
            goto cleanup;
        }

        IWICFormatConverter *converter = nullptr;
        hr = factory->CreateFormatConverter(&converter);
        if (FAILED(hr)) goto cleanup;

        hr = converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) {
            converter->Release();
            goto cleanup;
        }

        QByteArray pixels(static_cast<qsizetype>(bufferSize), 0);
        hr = converter->CopyPixels(nullptr, static_cast<UINT>(stride),
                                   static_cast<UINT>(bufferSize),
                                   reinterpret_cast<BYTE *>(pixels.data()));
        converter->Release();
        if (FAILED(hr)) goto cleanup;

        QImage wicImage(reinterpret_cast<const uchar *>(pixels.constData()),
                        static_cast<int>(width), static_cast<int>(height),
                        static_cast<qsizetype>(stride), QImage::Format_ARGB32);
        QBuffer buffer(&result);
        buffer.open(QIODevice::WriteOnly);
        wicImage.save(&buffer, "JPEG", 90);
    }

cleanup:
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    if (shouldUninitialize) CoUninitialize();
    return result;
#else
    qWarning() << "convertToJpeg: unsupported image format. Install qtimageformats for WebP support.";
    return QByteArray();
#endif
}

bool ImageUtils::fileExists(const QString &path)
{
    const QString localPath = localPathFromUrlOrPath(path);
    return !localPath.isEmpty() && QFileInfo::exists(localPath);
}

bool ImageUtils::isValidCache(const QString &cachePath)
{
    if (!fileExists(cachePath)) {
        return false;
    }

    const QFileInfo fileInfo(cachePath);
    const qint64 twentyFourHours = 24 * 60 * 60;
    return fileInfo.lastModified().secsTo(QDateTime::currentDateTime()) < twentyFourHours &&
           fileInfo.size() > 1024 &&
           fileInfo.suffix().toLower() == "jpg";
}

bool ImageUtils::validateExtension(const QString &filePath)
{
    const QString localPath = localPathFromUrlOrPath(filePath);
    return !localPath.isEmpty() && hasSupportedBackgroundExtension(localPath);
}

QString ImageUtils::validateLocalBackgroundImage(const QString &fileUrl)
{
    const QString localPath = localPathFromUrlOrPath(fileUrl);
    if (localPath.isEmpty()) {
        return tr("Only local image files can be used as backgrounds");
    }

    const QFileInfo fileInfo(localPath);
    if (!fileInfo.exists() || !fileInfo.isFile() || !fileInfo.isReadable()) {
        return tr("The selected image file is unavailable");
    }

    if (!hasSupportedBackgroundExtension(localPath)) {
        return tr("Unsupported image format");
    }

    // Reading the header is enough to reject renamed or damaged non-images
    // without decoding a potentially large image on the UI thread.
    QImageReader reader(localPath);
    if (!reader.canRead()) {
        return tr("Unable to decode the selected image");
    }

    return QString();
}
