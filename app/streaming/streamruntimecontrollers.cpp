#include "streamruntimecontrollers.h"

#include <QRegularExpression>

namespace StreamRuntime {

int RuntimeBitrateCoordinator::clampBitrate(int kbps)
{
    return qBound(kMinRuntimeBitrateKbps, kbps, kMaxRuntimeBitrateKbps);
}

void RuntimeBitrateCoordinator::resetForSession(uint64_t generation,
                                                int initialConfirmedBitrateKbps,
                                                bool isPyrowave,
                                                bool sunshineAbrActive)
{
    m_SessionGeneration = generation;
    m_InFlight = false;
    m_InFlightRequestId = 0;
    m_InFlightBitrateKbps = 0;
    m_PendingBitrateKbps = 0;
    m_ConfirmedBitrateKbps = clampBitrate(initialConfirmedBitrateKbps > 0 ? initialConfirmedBitrateKbps : 20000);
    m_DisplayedBitrateKbps = m_ConfirmedBitrateKbps;
    m_IsPyrowave = isPyrowave;
    m_SunshineAbrActive = sunshineAbrActive;
    m_Status = BitrateApplyStatus::Idle;
    m_LastError.clear();
}

void RuntimeBitrateCoordinator::syncHostObservedBitrate(uint64_t generation, int bitrateKbps)
{
    if (generation != m_SessionGeneration || bitrateKbps <= 0) {
        return;
    }
    const int clamped = clampBitrate(bitrateKbps);
    if (!m_InFlight && m_PendingBitrateKbps == 0) {
        m_ConfirmedBitrateKbps = clamped;
        m_DisplayedBitrateKbps = clamped;
    }
}

void RuntimeBitrateCoordinator::invalidateSession(uint64_t newGeneration)
{
    m_SessionGeneration = newGeneration;
    m_InFlight = false;
    m_InFlightRequestId = 0;
    m_InFlightBitrateKbps = 0;
    m_PendingBitrateKbps = 0;
    m_Status = BitrateApplyStatus::Idle;
    m_LastError.clear();
}

BitrateDispatchPlan RuntimeBitrateCoordinator::requestBitrate(int requestedKbps)
{
    const int clamped = clampBitrate(requestedKbps);
    m_DisplayedBitrateKbps = clamped;
    m_Status = BitrateApplyStatus::PendingHostConfirm;
    m_LastError.clear();

    BitrateDispatchPlan plan;
    plan.generation = m_SessionGeneration;
    plan.isPyrowave = m_IsPyrowave;
    plan.status = m_Status;

    if (m_InFlight) {
        // Coalesce rapid clicks/scrubs: overwrite pending slot so only the latest
        // value is dispatched once the active worker completes.
        m_PendingBitrateKbps = clamped;
        plan.shouldDispatch = false;
        plan.bitrateKbps = clamped;
        plan.requestId = m_InFlightRequestId;
        return plan;
    }

    m_InFlight = true;
    m_InFlightRequestId = ++m_NextRequestId;
    m_InFlightBitrateKbps = clamped;
    m_PendingBitrateKbps = 0;

    plan.shouldDispatch = true;
    plan.bitrateKbps = clamped;
    plan.requestId = m_InFlightRequestId;
    return plan;
}

BitrateCompletionPlan RuntimeBitrateCoordinator::onWorkerFinished(uint64_t generation,
                                                                  uint64_t requestId,
                                                                  bool hostAccepted,
                                                                  const QString& errorDetail)
{
    BitrateCompletionPlan plan;
    plan.isPyrowave = m_IsPyrowave;

    if (generation != m_SessionGeneration || !m_InFlight || requestId != m_InFlightRequestId) {
        plan.ignoredStale = true;
        plan.effectiveBitrateKbps = m_ConfirmedBitrateKbps;
        plan.fallbackBitrateKbps = m_ConfirmedBitrateKbps;
        plan.status = m_Status;
        return plan;
    }

    const int completedBitrate = m_InFlightBitrateKbps;
    m_InFlight = false;
    m_InFlightRequestId = 0;
    m_InFlightBitrateKbps = 0;

    if (hostAccepted) {
        m_ConfirmedBitrateKbps = completedBitrate;
        plan.accepted = true;
        plan.effectiveBitrateKbps = completedBitrate;
        plan.fallbackBitrateKbps = completedBitrate;
        plan.shouldPersistPreference = true;
        plan.shouldSyncSunshineAbr = m_SunshineAbrActive;
    } else {
        plan.accepted = false;
        plan.effectiveBitrateKbps = m_ConfirmedBitrateKbps;
        plan.fallbackBitrateKbps = m_ConfirmedBitrateKbps;
        plan.shouldPersistPreference = false;
        plan.shouldSyncSunshineAbr = false;
    }

    // If newer clicks arrived while this request was in-flight, immediately dispatch
    // the newest coalesced target instead of settling on an outdated result.
    if (m_PendingBitrateKbps > 0) {
        const int nextKbps = m_PendingBitrateKbps;
        m_PendingBitrateKbps = 0;
        m_InFlight = true;
        m_InFlightRequestId = ++m_NextRequestId;
        m_InFlightBitrateKbps = nextKbps;
        m_DisplayedBitrateKbps = nextKbps;
        m_Status = BitrateApplyStatus::PendingHostConfirm;

        BitrateDispatchPlan next;
        next.shouldDispatch = true;
        next.bitrateKbps = nextKbps;
        next.generation = m_SessionGeneration;
        next.requestId = m_InFlightRequestId;
        next.isPyrowave = m_IsPyrowave;
        next.status = m_Status;
        plan.nextDispatch = next;
        plan.status = m_Status;
        plan.statusMessage = QStringLiteral("已请求·等待主机确认");
        return plan;
    }

    if (hostAccepted) {
        m_DisplayedBitrateKbps = m_ConfirmedBitrateKbps;
        m_Status = BitrateApplyStatus::Applied;
        m_LastError.clear();
        plan.status = m_Status;
        plan.statusMessage = m_SunshineAbrActive
                                 ? QStringLiteral("已生效（ABR 上限已同步）")
                                 : QStringLiteral("已生效");
    } else {
        m_DisplayedBitrateKbps = m_ConfirmedBitrateKbps;
        m_Status = BitrateApplyStatus::RejectedFallback;
        m_LastError = errorDetail;
        plan.status = m_Status;
        plan.statusMessage = errorDetail.isEmpty()
                                 ? QStringLiteral("主机拒绝调整，已回退")
                                 : QStringLiteral("主机拒绝（%1），已回退").arg(errorDetail);
    }

    return plan;
}

QString RuntimeBitrateCoordinator::statusText() const
{
    switch (m_Status) {
    case BitrateApplyStatus::PendingHostConfirm:
        return QStringLiteral("已请求·等待主机确认");
    case BitrateApplyStatus::Applied:
        return m_SunshineAbrActive ? QStringLiteral("已生效·ABR协同") : QStringLiteral("已生效");
    case BitrateApplyStatus::RejectedFallback:
        return m_LastError.isEmpty()
                   ? QStringLiteral("主机拒绝·已回退")
                   : QStringLiteral("主机拒绝·已回退");
    case BitrateApplyStatus::Idle:
    default:
        return m_SunshineAbrActive ? QStringLiteral("ABR协同·可手动调") : QStringLiteral("实时调节");
    }
}

bool RuntimeBitrateCoordinator::parseHostBitrateResponse(const QString& responseBody, QString* outError)
{
    const QString trimmed = responseBody.trimmed();
    if (trimmed.isEmpty()) {
        if (outError) {
            *outError = QStringLiteral("主机返回空响应");
        }
        return false;
    }

    // Standard Sunshine / GameStream XML response carries status_code="200".
    static const QRegularExpression statusCodeRe(QStringLiteral("status_code\\s*=\\s*\"([^\"]+)\""));
    const QRegularExpressionMatch codeMatch = statusCodeRe.match(trimmed);
    if (codeMatch.hasMatch()) {
        const QString codeStr = codeMatch.captured(1).trimmed();
        bool ok = false;
        const int code = codeStr.toInt(&ok);
        if (!ok || code != 200) {
            static const QRegularExpression msgRe(QStringLiteral("status_message\\s*=\\s*\"([^\"]+)\""));
            const QRegularExpressionMatch msgMatch = msgRe.match(trimmed);
            if (outError) {
                *outError = msgMatch.hasMatch()
                                ? msgMatch.captured(1).trimmed()
                                : QStringLiteral("状态码 %1").arg(codeStr);
            }
            return false;
        }
        return true;
    }

    // Also guard against JSON error responses such as {"status":false} / {"success":false}.
    const QString lower = trimmed.toLower();
    if (lower.contains(QStringLiteral("\"status\":false")) ||
        lower.contains(QStringLiteral("\"success\":false")) ||
        lower.contains(QStringLiteral("\"error\""))) {
        if (outError) {
            *outError = QStringLiteral("主机拒绝请求");
        }
        return false;
    }

    return true;
}

// ============================================================================
// ReconnectPreferenceCoordinator
// ============================================================================

void ReconnectPreferenceCoordinator::resetForSession(uint64_t generation)
{
    m_SessionGeneration = generation;
    m_ChangedKeys.clear();
    m_ChangedLabels.clear();
    m_PromptVisible = false;
    m_ReconnectTriggered = false;
}

void ReconnectPreferenceCoordinator::invalidateSession(uint64_t newGeneration)
{
    resetForSession(newGeneration);
}

ReconnectDecision ReconnectPreferenceCoordinator::recordPreferenceChange(uint64_t generation,
                                                                         const QString& preferenceKey,
                                                                         const QString& displayLabel)
{
    ReconnectDecision d;
    if (generation != m_SessionGeneration) {
        d.ignoredStale = true;
        return d;
    }

    if (!preferenceKey.isEmpty() && !m_ChangedKeys.contains(preferenceKey)) {
        m_ChangedKeys.append(preferenceKey);
    }
    if (!displayLabel.isEmpty() && !m_ChangedLabels.contains(displayLabel)) {
        m_ChangedLabels.append(displayLabel);
    }
    m_PromptVisible = true;
    d.promptVisible = true;
    d.changedLabels = m_ChangedLabels;
    return d;
}

ReconnectDecision ReconnectPreferenceCoordinator::requestReconnectConfirmation(uint64_t generation)
{
    ReconnectDecision d;
    if (generation != m_SessionGeneration) {
        d.ignoredStale = true;
        return d;
    }
    m_PromptVisible = true;
    d.promptVisible = true;
    d.changedLabels = m_ChangedLabels;
    return d;
}

ReconnectDecision ReconnectPreferenceCoordinator::confirmReconnect(uint64_t generation)
{
    ReconnectDecision d;
    if (generation != m_SessionGeneration) {
        d.ignoredStale = true;
        return d;
    }
    if (m_ReconnectTriggered) {
        d.shouldTriggerReconnect = false;
        d.promptVisible = false;
        d.changedLabels = m_ChangedLabels;
        return d;
    }
    m_ReconnectTriggered = true;
    m_PromptVisible = false;
    d.shouldTriggerReconnect = true;
    d.promptVisible = false;
    d.changedLabels = m_ChangedLabels;
    return d;
}

ReconnectDecision ReconnectPreferenceCoordinator::cancelReconnect(uint64_t generation)
{
    ReconnectDecision d;
    if (generation != m_SessionGeneration) {
        d.ignoredStale = true;
        return d;
    }
    // Keep m_ChangedKeys/m_ChangedLabels so UI can still remind user that changes
    // will take effect on next session, while keeping the live stream uninterrupted.
    m_PromptVisible = false;
    d.shouldTriggerReconnect = false;
    d.promptVisible = false;
    d.changedLabels = m_ChangedLabels;
    return d;
}

QString ReconnectPreferenceCoordinator::summaryText() const
{
    if (m_ChangedLabels.isEmpty()) {
        return QStringLiteral("设置已保存，下次连接生效");
    }
    if (m_ChangedLabels.size() == 1) {
        return QStringLiteral("「%1」已保存，下次连接生效").arg(m_ChangedLabels.first());
    }
    return QStringLiteral("已修改 %1 项设置，下次连接生效").arg(m_ChangedLabels.size());
}

} // namespace StreamRuntime
