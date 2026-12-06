#ifndef IMAGEUTILS_H
#define IMAGEUTILS_H

#include <QObject>
#include <QUrl>
#include <QPointer>
#include <QHash>
#include <QVariantMap>

#include "pipwbackground.h"

class ImageUtils : public QObject
{
    Q_OBJECT
public:
    explicit ImageUtils(QObject *parent = nullptr);
    ImageUtils(QObject *parent, const WallpaperNetwork &wallpaperNetwork);
    ~ImageUtils() override;

    Q_INVOKABLE void saveImageToFile(const QString &imageUrl, const QUrl &localPath);
    Q_INVOKABLE QString backgroundExportUrl(const QString &imageUrl) const;
    Q_INVOKABLE bool prepareBackgroundExport(const QString &imageUrl);
    Q_INVOKABLE void cancelBackgroundExport();
    Q_INVOKABLE QUrl backgroundExportDirectory();
    Q_INVOKABLE bool isPipwSource(const QString &url) const;
    Q_INVOKABLE bool isReviewedBackground(const QString &path, const QString &apiUrl);
    Q_INVOKABLE QString localFileUrl(const QString &path) const;
    Q_INVOKABLE bool isDecodableBackground(const QString &path) const;
    Q_INVOKABLE QVariantMap readBackgroundCache(const QString &category) const;
    Q_INVOKABLE bool writeBackgroundCache(const QString &category, const QString &path,
                                         const QString &sourceKey, double refreshedAt,
                                         bool migrated = false) const;
    Q_INVOKABLE QString backgroundSourceToken(const QString &sourceKey) const;
    Q_INVOKABLE QString backgroundProvider(const QString &url) const;
    Q_INVOKABLE void cancelBackgroundFetch();
    // Returns false when another background request is already in flight. The
    // caller can then coalesce the refresh and retry after the active request.
    Q_INVOKABLE bool fetchAndSaveRandomBackground(const QString &apiUrl);
    Q_INVOKABLE bool fetchBackgroundForSource(const QString &apiUrl, int generation,
                                              const QString &sourceKey);
    Q_INVOKABLE bool fileExists(const QString &path);
    Q_INVOKABLE bool isValidCache(const QString &cachePath);
    Q_INVOKABLE bool validateExtension(const QString &filePath);
    // Returns an empty string when the file is suitable for a local background,
    // otherwise a translated explanation that can be shown directly by QML.
    Q_INVOKABLE QString validateLocalBackgroundImage(const QString &fileUrl);

private:
    void startBackgroundRequest();
    void retryOrFailBackground(const QString &stage, const QString &message, bool retry);
    void failBackground(const QString &stage, const QString &message);
    void decodeBackground(const QByteArray &imageData, bool reviewed);
    bool restoreReviewedBackground(const QString &path, bool phone);
    QString wallpaperCacheDirectory() const;
    static QString decodeAndSaveBackground(const QByteArray &imageData, bool reviewed,
                                           const QString &cacheDir, QString &failureStage);
    static QByteArray convertToJpeg(const QByteArray &imageData);

    WallpaperNetwork m_wallpaperNetwork;
    WallpaperNetworkAccess m_backgroundNetworkManager;
    QUrl m_backgroundApiUrl;
    QUrl m_backgroundRequestUrl;
    int m_backgroundAttempt = 0;
    bool m_backgroundFetchInProgress = false;
    bool m_backgroundJsonRedirected = false;
    int m_backgroundRedirects = 0;
    quint64 m_backgroundGeneration = 0;
    int m_requestGeneration = 0;
    QString m_requestSourceKey;
    QPointer<QNetworkReply> m_backgroundReply;
    QPointer<PipwBackgroundDownloader> m_pipwDownloader;
    struct ReviewedBackground
    {
        QString originalPath;
        QByteArray originalDigest;
        QByteArray previewDigest;
        bool phone;
    };
    QHash<QString, ReviewedBackground> m_reviewedBackgrounds;
    struct
    {
        QString source;
        QString originalUrl;
        QString extension;
        QByteArray bytes;
        QByteArray digest;
    } m_pendingExport;

signals:
    void saveCompleted(bool success, const QString &message);
    void backgroundReady(const QString &filePath);
    void backgroundError(const QString &errorMessage);
    void backgroundBusy();
    void backgroundReadyForSource(const QString &filePath, int generation, const QString &sourceKey);
    void backgroundFailedForSource(const QString &stage, const QString &message, int generation,
                                   const QString &sourceKey);
};

#endif // IMAGEUTILS_H
