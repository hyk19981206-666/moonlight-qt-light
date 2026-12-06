#pragma once

#include "streaming/bandwidth.h"

#include <QMutex>
#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <cstdint>

namespace StreamNetworkMetrics {

inline constexpr const char* kMissingFallback = "\xe2\x80\x94"; // UTF-8 em-dash "—"

// Raw metrics published from decoder/session threads without any string formatting.
struct DecoderMetricsSample {
    bool hasFps = false;
    double renderedFps = 0.0;
    bool hasDecodeTime = false;
    double decodeTimeMs = 0.0;
    bool hasFrameLoss = false;
    double frameLossPercent = 0.0;
    int width = 0;
    int height = 0;
    uint64_t publishedAtUs = 0;
};

struct RawSnapshot {
    uint64_t sessionGeneration = 0;

    bool hasDuration = false;
    uint64_t elapsedMs = 0;

    bool hasFps = false;
    double renderedFps = 0.0;

    bool hasRxBitrate = false;
    double rxBitrateMbps = 0.0;

    bool hasRtt = false;
    uint32_t rttMs = 0;
    uint32_t rttVarianceMs = 0;

    bool hasDecodeTime = false;
    double decodeTimeMs = 0.0;

    bool hasFrameLoss = false;
    double frameLossPercent = 0.0;

    int streamWidth = 0;
    int streamHeight = 0;
};

// Formatted 7-line display for the compact network overlay (no fabricated UDP P2P field).
struct FormattedDisplay {
    QString durationText;   // HH:MM:SS or "—"
    QString fpsText;        // e.g. "60 fps" or "—"
    QString rxBitrateText;  // e.g. "18.4 Mbps" / "650.2 Kbps" or "—"
    QString rttText;        // e.g. "8 ms" or "—"
    QString decodeTimeText; // e.g. "1.8 ms frm." or "—"
    QString frameLossText;  // e.g. "0.0% loss" or "—"
    QString resolutionText; // e.g. "1080P" / "1440P" / "2160P" / "1920x1200" or "—"

    QStringList lines() const
    {
        return {
            durationText,
            fpsText,
            rxBitrateText,
            rttText,
            decodeTimeText,
            frameLossText,
            resolutionText,
        };
    }

    bool operator==(const FormattedDisplay& other) const
    {
        return durationText == other.durationText &&
               fpsText == other.fpsText &&
               rxBitrateText == other.rxBitrateText &&
               rttText == other.rttText &&
               decodeTimeText == other.decodeTimeText &&
               frameLossText == other.frameLossText &&
               resolutionText == other.resolutionText;
    }

    bool operator!=(const FormattedDisplay& other) const { return !(*this == other); }
};

QString formatDurationMs(uint64_t elapsedMs);
QString formatResolution(int width, int height);
FormattedDisplay formatSnapshot(const RawSnapshot& snapshot);

// Thread-safe tracker combining:
// - monotonic connection duration reset on reconnect,
// - true RTP video receive byte-delta bitrate via BandwidthMeter (never target bitrate),
// - low-overhead decoder stats snapshot (FPS, decode ms, frame loss %, resolution),
// - safe handling of counter wrap/zero/reconnect with zero negative or NaN values.
class Tracker
{
public:
    explicit Tracker(uint64_t minBitrateWindowUs = 250000,
                     uint64_t maxBitrateWindowUs = 5000000);

    // Resets baseline for a new connection or after reconnect.
    void resetForConnection(uint64_t generation,
                            uint64_t connectStartUs,
                            int negotiatedWidth,
                            int negotiatedHeight);

    // Called from decoder thread (FFmpeg / PyroWave) at ~1 Hz.
    void publishDecoderMetrics(uint64_t generation, const DecoderMetricsSample& sample);

    // Called from UI/SDL main thread at low frequency (e.g. 500 ms).
    RawSnapshot sample(uint64_t nowUs,
                       uint64_t rtpVideoBytesReceived,
                       bool hasRtt,
                       uint32_t rttMs,
                       uint32_t rttVarianceMs);

    FormattedDisplay sampleFormatted(uint64_t nowUs,
                                     uint64_t rtpVideoBytesReceived,
                                     bool hasRtt,
                                     uint32_t rttMs,
                                     uint32_t rttVarianceMs);

    uint64_t currentElapsedMs(uint64_t nowUs) const;

private:
    mutable QMutex m_Mutex;
    uint64_t m_Generation = 0;
    bool m_HasConnectionStart = false;
    uint64_t m_ConnectStartUs = 0;
    int m_NegotiatedWidth = 0;
    int m_NegotiatedHeight = 0;

    DecoderMetricsSample m_LatestDecoderSample;
    BandwidthMeter m_BandwidthMeter;
    uint64_t m_LastVideoBytes = 0;
    bool m_HasVideoBytesBaseline = false;
};

} // namespace StreamNetworkMetrics
