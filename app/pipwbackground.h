#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>

class QNetworkReply;

// Content allowlist shared with moonlight-vplus PR #696. Names only identify
// fallback candidates; actual response bytes must match a reviewed digest.
class PipwReviewIndex
{
public:
    explicit PipwReviewIndex(const QByteArray &json);
    bool isValid() const { return m_valid; }
    bool accepts(const QByteArray &digest, bool phone) const;
    QStringList fallbackFilenames(bool phone) const;
    static const PipwReviewIndex &bundled();

private:
    bool m_valid = false;
    QHash<QByteArray, QString> m_byDigest[2];
};

namespace PipwUrlPolicy {
bool handles(const QUrl &url);
bool isApi(const QUrl &url);
bool isCandidate(const QUrl &url, bool phone);
QUrl fallback(const QUrl &url, const QString &filename);
}

// Shared by the two wallpaper-only managers. Default construction uses the
// system proxy lookup, the real transport, and the bundled review index.
struct WallpaperNetwork
{
    std::function<QList<QNetworkProxy>(const QNetworkProxyQuery &)> systemProxies;
    std::function<QNetworkReply *(const QNetworkRequest &)> send;
    std::shared_ptr<const PipwReviewIndex> review;
    QString cacheDirectory;
    int transferTimeoutMs = 15000;

    const PipwReviewIndex &reviewIndex() const;
};

class WallpaperNetworkAccess : public QNetworkAccessManager
{
public:
    explicit WallpaperNetworkAccess(const WallpaperNetwork &network, QObject *parent);
    QNetworkReply *get(const QNetworkRequest &request);

private:
    WallpaperNetwork m_network;
};

class PipwBackgroundDownloader : public QObject
{
    Q_OBJECT
public:
    explicit PipwBackgroundDownloader(QObject *parent = nullptr,
                                      const WallpaperNetwork &network = {});
    void start(const QUrl &api);
    void cancel();
    void rejectDecodedImage();

signals:
    void ready(const QByteArray &bytes);
    void failed(const QString &stage, const QString &message);

private:
    void request(const QUrl &url, bool api);
    void finish(QNetworkReply *reply, const QUrl &url, bool api);
    void consume(QNetworkReply *reply);
    void reject(const QString &stage, const QString &message);
    void completeFailure(const QString &stage, const QString &message);

    WallpaperNetwork m_network;
    WallpaperNetworkAccess m_manager;
    QPointer<QNetworkReply> m_reply;
    QTimer m_timeout;
    QTimer m_idleTimeout;
    QElapsedTimer m_overall;
    QElapsedTimer m_candidate;
    QByteArray m_bytes;
    QCryptographicHash m_digest{ QCryptographicHash::Md5 };
    QUrl m_template;
    QStringList m_visited;
    bool m_phone = false;
    bool m_fallbackTried = false;
    QString m_readError;
    QString m_readStage;
    quint64 m_generation = 0;
};
