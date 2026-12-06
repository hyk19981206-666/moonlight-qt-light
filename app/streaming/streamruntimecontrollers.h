#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <cstdint>
#include <optional>

namespace StreamRuntime {

inline constexpr int kMinRuntimeBitrateKbps = 500;
inline constexpr int kMaxRuntimeBitrateKbps = 800000;

enum class BitrateApplyStatus {
    Idle,
    PendingHostConfirm,
    Applied,
    RejectedFallback,
};

struct BitrateDispatchPlan {
    bool shouldDispatch = false;
    int bitrateKbps = 0;
    uint64_t generation = 0;
    uint64_t requestId = 0;
    bool isPyrowave = false;
    BitrateApplyStatus status = BitrateApplyStatus::Idle;
};

struct BitrateCompletionPlan {
    bool ignoredStale = false;
    bool accepted = false;
    int effectiveBitrateKbps = 0;
    int fallbackBitrateKbps = 0;
    bool shouldPersistPreference = false;
    bool isPyrowave = false;
    bool shouldSyncSunshineAbr = false;
    BitrateApplyStatus status = BitrateApplyStatus::Idle;
    QString statusMessage;
    // If newer clicks arrived while this worker was in-flight, dispatch only the newest value.
    std::optional<BitrateDispatchPlan> nextDispatch;
};

// Coordinates runtime /bitrate changes with:
// - rapid-click coalescing (only the latest value is dispatched),
// - clear PendingHostConfirm / Applied / RejectedFallback state transitions,
// - host rejection rollback to last confirmed bitrate,
// - Sunshine ABR coordination,
// - conventional vs PyroWave codec bitrate profile isolation,
// - sessionGeneration gating so late callbacks from prior sessions are ignored.
class RuntimeBitrateCoordinator
{
public:
    RuntimeBitrateCoordinator() = default;

    void resetForSession(uint64_t generation,
                         int initialConfirmedBitrateKbps,
                         bool isPyrowave,
                         bool sunshineAbrActive);

    void setSunshineAbrActive(bool active) { m_SunshineAbrActive = active; }
    void syncHostObservedBitrate(uint64_t generation, int bitrateKbps);
    void invalidateSession(uint64_t newGeneration);

    // Enqueues or immediately dispatches a user bitrate request.
    BitrateDispatchPlan requestBitrate(int requestedKbps);

    // Called when the background HTTPS /bitrate worker finishes.
    BitrateCompletionPlan onWorkerFinished(uint64_t generation,
                                           uint64_t requestId,
                                           bool hostAccepted,
                                           const QString& errorDetail = {});

    // Inspectable state for UI rendering & unit tests.
    uint64_t sessionGeneration() const { return m_SessionGeneration; }
    bool isPyrowave() const { return m_IsPyrowave; }
    bool isSunshineAbrActive() const { return m_SunshineAbrActive; }
    bool isInFlight() const { return m_InFlight; }
    int confirmedBitrateKbps() const { return m_ConfirmedBitrateKbps; }
    int displayedBitrateKbps() const { return m_DisplayedBitrateKbps; }
    int pendingBitrateKbps() const { return m_PendingBitrateKbps; }
    BitrateApplyStatus status() const { return m_Status; }
    QString statusText() const;

    // Parses an HTTPS /bitrate XML/text response and determines whether the host accepted it.
    static bool parseHostBitrateResponse(const QString& responseBody, QString* outError = nullptr);

private:
    static int clampBitrate(int kbps);

    uint64_t m_SessionGeneration = 0;
    uint64_t m_NextRequestId = 0;
    uint64_t m_InFlightRequestId = 0;
    int m_InFlightBitrateKbps = 0;
    bool m_InFlight = false;
    int m_PendingBitrateKbps = 0;

    int m_ConfirmedBitrateKbps = 20000;
    int m_DisplayedBitrateKbps = 20000;
    bool m_IsPyrowave = false;
    bool m_SunshineAbrActive = false;
    BitrateApplyStatus m_Status = BitrateApplyStatus::Idle;
    QString m_LastError;
};

struct ReconnectDecision {
    bool ignoredStale = false;
    bool shouldTriggerReconnect = false;
    bool promptVisible = false;
    QStringList changedLabels;
};

// Tracks non-hot-swappable preference changes (resolution, FPS, codec, HDR, YUV 4:4:4,
// audio config, display target, etc.) and arbitrates user confirmation for reconnect.
class ReconnectPreferenceCoordinator
{
public:
    ReconnectPreferenceCoordinator() = default;

    void resetForSession(uint64_t generation);
    void invalidateSession(uint64_t newGeneration);

    ReconnectDecision recordPreferenceChange(uint64_t generation,
                                             const QString& preferenceKey,
                                             const QString& displayLabel);
    ReconnectDecision requestReconnectConfirmation(uint64_t generation);
    ReconnectDecision confirmReconnect(uint64_t generation);
    ReconnectDecision cancelReconnect(uint64_t generation);

    uint64_t sessionGeneration() const { return m_SessionGeneration; }
    bool hasPendingChanges() const { return !m_ChangedKeys.isEmpty(); }
    bool isPromptVisible() const { return m_PromptVisible; }
    bool isReconnectTriggered() const { return m_ReconnectTriggered; }
    QStringList changedLabels() const { return m_ChangedLabels; }
    QString summaryText() const;

private:
    uint64_t m_SessionGeneration = 0;
    QStringList m_ChangedKeys;
    QStringList m_ChangedLabels;
    bool m_PromptVisible = false;
    bool m_ReconnectTriggered = false;
};

} // namespace StreamRuntime
