#include "streamnetworkmetrics.h"

#include <QMutexLocker>
#include <QtMath>
#include <cmath>

namespace StreamNetworkMetrics {

namespace {

QString missingText()
{
    return QString::fromUtf8(kMissingFallback);
}

bool isValidNonNegativeFinite(double v)
{
    return std::isfinite(v) && v >= 0.0;
}

} // namespace

QString formatDurationMs(uint64_t elapsedMs)
{
    const uint64_t totalSec = elapsedMs / 1000ULL;
    const uint64_t hours = totalSec / 3600ULL;
    const uint64_t mins = (totalSec % 3600ULL) / 60ULL;
    const uint64_t secs = totalSec % 60ULL;
    return QStringLiteral("%1:%2:%3")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

QString formatResolution(int width, int height)
{
    if (width <= 0 || height <= 0) {
        return missingText();
    }
    if (width == 1280 && height == 720) {
        return QStringLiteral("720P");
    }
    if (width == 1920 && height == 1080) {
        return QStringLiteral("1080P");
    }
    if (width == 2560 && height == 1440) {
        return QStringLiteral("1440P");
    }
    if (width == 3840 && height == 2160) {
        return QStringLiteral("2160P");
    }
    return QStringLiteral("%1x%2").arg(width).arg(height);
}

FormattedDisplay formatSnapshot(const RawSnapshot& s)
{
    FormattedDisplay out;
    const QString dash = missingText();

    out.durationText = s.hasDuration ? formatDurationMs(s.elapsedMs) : dash;

    if (s.hasFps && isValidNonNegativeFinite(s.renderedFps)) {
        out.fpsText = QStringLiteral("%1 fps").arg(qRound(s.renderedFps));
    } else {
        out.fpsText = dash;
    }

    if (s.hasRxBitrate && isValidNonNegativeFinite(s.rxBitrateMbps)) {
        if (s.rxBitrateMbps < 1.0) {
            const double kbps = s.rxBitrateMbps * 1000.0;
            out.rxBitrateText = QStringLiteral("%1 Kbps").arg(kbps, 0, 'f', 1);
        } else {
            out.rxBitrateText = QStringLiteral("%1 Mbps").arg(s.rxBitrateMbps, 0, 'f', 1);
        }
    } else {
        out.rxBitrateText = dash;
    }

    if (s.hasRtt && s.rttMs > 0) {
        out.rttText = QStringLiteral("%1 ms").arg(s.rttMs);
    } else {
        out.rttText = dash;
    }

    if (s.hasDecodeTime && isValidNonNegativeFinite(s.decodeTimeMs)) {
        out.decodeTimeText = QStringLiteral("%1 ms frm.").arg(s.decodeTimeMs, 0, 'f', 1);
    } else {
        out.decodeTimeText = dash;
    }

    if (s.hasFrameLoss && isValidNonNegativeFinite(s.frameLossPercent)) {
        const double clampedLoss = qBound(0.0, s.frameLossPercent, 100.0);
        out.frameLossText = QStringLiteral("%1% loss").arg(clampedLoss, 0, 'f', 1);
    } else {
        out.frameLossText = dash;
    }

    out.resolutionText = formatResolution(s.streamWidth, s.streamHeight);
    return out;
}

Tracker::Tracker(uint64_t minBitrateWindowUs, uint64_t maxBitrateWindowUs)
    : m_BandwidthMeter(minBitrateWindowUs, maxBitrateWindowUs)
{
}

void Tracker::resetForConnection(uint64_t generation,
                                 uint64_t connectStartUs,
                                 int negotiatedWidth,
                                 int negotiatedHeight)
{
    QMutexLocker locker(&m_Mutex);
    m_Generation = generation;
    m_HasConnectionStart = true;
    m_ConnectStartUs = connectStartUs;
    m_NegotiatedWidth = negotiatedWidth;
    m_NegotiatedHeight = negotiatedHeight;
    m_LatestDecoderSample = {};
    m_BandwidthMeter.reset();
    m_LastVideoBytes = 0;
    m_HasVideoBytesBaseline = false;
}

void Tracker::publishDecoderMetrics(uint64_t generation, const DecoderMetricsSample& sample)
{
    QMutexLocker locker(&m_Mutex);
    if (generation != m_Generation) {
        return;
    }

    DecoderMetricsSample sanitized = sample;
    if (!isValidNonNegativeFinite(sanitized.renderedFps)) {
        sanitized.hasFps = false;
        sanitized.renderedFps = 0.0;
    }
    if (!isValidNonNegativeFinite(sanitized.decodeTimeMs)) {
        sanitized.hasDecodeTime = false;
        sanitized.decodeTimeMs = 0.0;
    }
    if (!isValidNonNegativeFinite(sanitized.frameLossPercent)) {
        sanitized.hasFrameLoss = false;
        sanitized.frameLossPercent = 0.0;
    } else {
        sanitized.frameLossPercent = qBound(0.0, sanitized.frameLossPercent, 100.0);
    }
    m_LatestDecoderSample = sanitized;
}

RawSnapshot Tracker::sample(uint64_t nowUs,
                            uint64_t rtpVideoBytesReceived,
                            bool hasRtt,
                            uint32_t rttMs,
                            uint32_t rttVarianceMs)
{
    QMutexLocker locker(&m_Mutex);
    RawSnapshot snap;
    snap.sessionGeneration = m_Generation;

    if (m_HasConnectionStart) {
        snap.hasDuration = true;
        snap.elapsedMs = (nowUs >= m_ConnectStartUs) ? ((nowUs - m_ConnectStartUs) / 1000ULL) : 0ULL;
    }

    // Detect counter reset/underflow across reconnect or decoder reset.
    if (m_HasVideoBytesBaseline && rtpVideoBytesReceived < m_LastVideoBytes) {
        m_BandwidthMeter.reset();
    }
    m_LastVideoBytes = rtpVideoBytesReceived;
    m_HasVideoBytesBaseline = true;

    const double mbps = m_BandwidthMeter.update(rtpVideoBytesReceived, nowUs);
    if (isValidNonNegativeFinite(mbps)) {
        snap.hasRxBitrate = true;
        snap.rxBitrateMbps = mbps;
    }

    if (hasRtt && rttMs > 0) {
        snap.hasRtt = true;
        snap.rttMs = rttMs;
        snap.rttVarianceMs = rttVarianceMs;
    }

    // Expire stale decoder metrics if no frames arrived for > 5 seconds.
    constexpr uint64_t kStaleDecoderSampleUs = 5000000ULL;
    const bool sampleFresh = m_LatestDecoderSample.publishedAtUs == 0 ||
                             (nowUs >= m_LatestDecoderSample.publishedAtUs &&
                              (nowUs - m_LatestDecoderSample.publishedAtUs) <= kStaleDecoderSampleUs);
    if (sampleFresh) {
        snap.hasFps = m_LatestDecoderSample.hasFps;
        snap.renderedFps = m_LatestDecoderSample.renderedFps;
        snap.hasDecodeTime = m_LatestDecoderSample.hasDecodeTime;
        snap.decodeTimeMs = m_LatestDecoderSample.decodeTimeMs;
        snap.hasFrameLoss = m_LatestDecoderSample.hasFrameLoss;
        snap.frameLossPercent = m_LatestDecoderSample.frameLossPercent;
    }

    snap.streamWidth = m_LatestDecoderSample.width > 0 ? m_LatestDecoderSample.width : m_NegotiatedWidth;
    snap.streamHeight = m_LatestDecoderSample.height > 0 ? m_LatestDecoderSample.height : m_NegotiatedHeight;
    return snap;
}

FormattedDisplay Tracker::sampleFormatted(uint64_t nowUs,
                                          uint64_t rtpVideoBytesReceived,
                                          bool hasRtt,
                                          uint32_t rttMs,
                                          uint32_t rttVarianceMs)
{
    return formatSnapshot(sample(nowUs, rtpVideoBytesReceived, hasRtt, rttMs, rttVarianceMs));
}

uint64_t Tracker::currentElapsedMs(uint64_t nowUs) const
{
    QMutexLocker locker(&m_Mutex);
    if (!m_HasConnectionStart || nowUs < m_ConnectStartUs) {
        return 0ULL;
    }
    return (nowUs - m_ConnectStartUs) / 1000ULL;
}

} // namespace StreamNetworkMetrics
