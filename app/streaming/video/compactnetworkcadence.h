#pragma once

#include <algorithm>
#include <cstdint>

namespace StreamNetworkMetrics {

inline constexpr uint32_t kDefaultSharedSampleIntervalMs = 500;
inline constexpr uint32_t kDefaultCompactPublishIntervalMs = 1000;

struct CompactCadenceDecision {
    uint64_t generation = 0;
    bool shouldSampleShared = false;
    bool shouldPublishCompact = false;
    bool forcePublish = false;
};

/**
 * Pure deterministic monotonic cadence gate separating:
 * - shared low-overhead sampling / top control bar updates (default 500 ms), and
 * - compact bottom-right network overlay publication (default 1000 ms).
 *
 * Has no external clock dependency, handles 32-bit (SDL_GetTicks) and 64-bit
 * monotonic counter wrap-around, coalesces skipped ticks into a single latest
 * publication, and supports immediate first-frame delivery on initial connect,
 * reconnect generation resets, and hide -> show transitions.
 */
class CompactNetworkCadence
{
public:
    explicit CompactNetworkCadence(
        uint32_t sharedSampleIntervalMs = kDefaultSharedSampleIntervalMs,
        uint32_t compactPublishIntervalMs = kDefaultCompactPublishIntervalMs) noexcept
        : m_SharedSampleIntervalMs(std::max<uint32_t>(1U, sharedSampleIntervalMs)),
          m_CompactPublishIntervalMs(std::max<uint32_t>(1U, compactPublishIntervalMs))
    {
    }

    void reset(uint64_t generation, bool immediatePublish = true) noexcept
    {
        m_Generation = generation;
        m_HasSharedBaseline = false;
        m_LastSharedSampleMs = 0;
        m_HasCompactBaseline = false;
        m_LastCompactPublishMs = 0;
        m_ImmediatePublishPending = immediatePublish;
        m_HasEvaluatedVisibility = false;
        m_LastEvaluatedCompactVisible = false;
        m_HasTicks32Baseline = false;
        m_LastTicks32 = 0;
        m_UnwrappedTicks32Ms = 0;
    }

    void requestImmediatePublish() noexcept
    {
        m_ImmediatePublishPending = true;
    }

    CompactCadenceDecision evaluate(uint64_t nowMs,
                                    bool compactVisible,
                                    bool forceSharedSample = false) noexcept
    {
        CompactCadenceDecision decision;
        decision.generation = m_Generation;

        const bool becameVisible =
            compactVisible && m_HasEvaluatedVisibility && !m_LastEvaluatedCompactVisible;
        m_HasEvaluatedVisibility = true;
        m_LastEvaluatedCompactVisible = compactVisible;
        if (becameVisible) {
            m_ImmediatePublishPending = true;
        }

        const bool immediateCompact =
            compactVisible &&
            (m_ImmediatePublishPending || !m_HasCompactBaseline || forceSharedSample);
        const bool compactIntervalDue =
            compactVisible && m_HasCompactBaseline &&
            (static_cast<uint64_t>(nowMs - m_LastCompactPublishMs) >= m_CompactPublishIntervalMs);

        if (immediateCompact || compactIntervalDue) {
            decision.shouldPublishCompact = true;
            decision.forcePublish = immediateCompact;
        }

        const bool sharedIntervalDue =
            !m_HasSharedBaseline ||
            (static_cast<uint64_t>(nowMs - m_LastSharedSampleMs) >= m_SharedSampleIntervalMs);

        if (forceSharedSample || sharedIntervalDue || decision.shouldPublishCompact) {
            decision.shouldSampleShared = true;
        }

        if (decision.shouldSampleShared) {
            m_LastSharedSampleMs = nowMs;
            m_HasSharedBaseline = true;
        }
        if (decision.shouldPublishCompact) {
            m_LastCompactPublishMs = nowMs;
            m_HasCompactBaseline = true;
            m_ImmediatePublishPending = false;
        }

        return decision;
    }

    CompactCadenceDecision evaluateTicks32(uint32_t nowTicks,
                                           bool compactVisible,
                                           bool forceSharedSample = false) noexcept
    {
        return evaluate(advanceTicks32(nowTicks), compactVisible, forceSharedSample);
    }

    uint32_t nextWaitMs(uint64_t nowMs, bool compactVisible) const noexcept
    {
        const bool needsImmediateCompact =
            compactVisible &&
            (m_ImmediatePublishPending || !m_HasCompactBaseline ||
             (m_HasEvaluatedVisibility && !m_LastEvaluatedCompactVisible));
        if (!m_HasSharedBaseline || needsImmediateCompact) {
            return 0U;
        }

        const uint64_t sharedElapsed = static_cast<uint64_t>(nowMs - m_LastSharedSampleMs);
        uint32_t waitMs = (sharedElapsed >= m_SharedSampleIntervalMs)
                              ? 0U
                              : static_cast<uint32_t>(m_SharedSampleIntervalMs - sharedElapsed);

        if (compactVisible) {
            const uint64_t compactElapsed = static_cast<uint64_t>(nowMs - m_LastCompactPublishMs);
            const uint32_t compactWait =
                (compactElapsed >= m_CompactPublishIntervalMs)
                    ? 0U
                    : static_cast<uint32_t>(m_CompactPublishIntervalMs - compactElapsed);
            waitMs = std::min(waitMs, compactWait);
        }

        return waitMs;
    }

    uint32_t nextWaitMsTicks32(uint32_t nowTicks, bool compactVisible) const noexcept
    {
        return nextWaitMs(peekTicks32(nowTicks), compactVisible);
    }

    uint64_t generation() const noexcept { return m_Generation; }
    uint32_t sharedSampleIntervalMs() const noexcept { return m_SharedSampleIntervalMs; }
    uint32_t compactPublishIntervalMs() const noexcept { return m_CompactPublishIntervalMs; }
    bool hasSharedSampleBaseline() const noexcept { return m_HasSharedBaseline; }
    bool hasCompactPublishBaseline() const noexcept { return m_HasCompactBaseline; }
    uint64_t lastSharedSampleMs() const noexcept { return m_LastSharedSampleMs; }
    uint64_t lastCompactPublishMs() const noexcept { return m_LastCompactPublishMs; }
    bool isImmediatePublishPending() const noexcept { return m_ImmediatePublishPending; }

private:
    uint64_t advanceTicks32(uint32_t nowTicks) noexcept
    {
        if (!m_HasTicks32Baseline) {
            m_HasTicks32Baseline = true;
            m_LastTicks32 = nowTicks;
            m_UnwrappedTicks32Ms = static_cast<uint64_t>(nowTicks);
            return m_UnwrappedTicks32Ms;
        }
        const uint32_t delta = static_cast<uint32_t>(nowTicks - m_LastTicks32);
        m_LastTicks32 = nowTicks;
        m_UnwrappedTicks32Ms += static_cast<uint64_t>(delta);
        return m_UnwrappedTicks32Ms;
    }

    uint64_t peekTicks32(uint32_t nowTicks) const noexcept
    {
        if (!m_HasTicks32Baseline) {
            return static_cast<uint64_t>(nowTicks);
        }
        const uint32_t delta = static_cast<uint32_t>(nowTicks - m_LastTicks32);
        return m_UnwrappedTicks32Ms + static_cast<uint64_t>(delta);
    }

    uint32_t m_SharedSampleIntervalMs = kDefaultSharedSampleIntervalMs;
    uint32_t m_CompactPublishIntervalMs = kDefaultCompactPublishIntervalMs;
    uint64_t m_Generation = 0;

    bool m_HasSharedBaseline = false;
    uint64_t m_LastSharedSampleMs = 0;

    bool m_HasCompactBaseline = false;
    uint64_t m_LastCompactPublishMs = 0;

    bool m_ImmediatePublishPending = true;
    bool m_HasEvaluatedVisibility = false;
    bool m_LastEvaluatedCompactVisible = false;

    bool m_HasTicks32Baseline = false;
    uint32_t m_LastTicks32 = 0;
    uint64_t m_UnwrappedTicks32Ms = 0;
};

} // namespace StreamNetworkMetrics
