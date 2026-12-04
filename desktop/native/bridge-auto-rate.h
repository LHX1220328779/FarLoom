#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <limits>
#include <string_view>

class BridgeAutoRate {
public:
    struct Decision {
        int percent = 0;
        const char* reason = nullptr;
    };

    static int configuredFloorKbps(int ceilingKbps, std::string_view configured)
    {
        if (ceilingKbps <= 0) return 0;
        int floorKbps = std::min(4000, ceilingKbps);
        if (!configured.empty() && configured.front() >= '1' && configured.front() <= '9') {
            int parsed = 0;
            const auto end = configured.data() + configured.size();
            const auto result = std::from_chars(configured.data(), end, parsed);
            if (result.ec == std::errc{} && result.ptr == end && parsed <= ceilingKbps)
                floorKbps = parsed;
        }
        return floorKbps;
    }

    static int floorPercent(int floorKbps, int encoderKbps, int confirmedPercent)
    {
        if (floorKbps <= 0 || encoderKbps <= 0 || confirmedPercent < 1 || confirmedPercent > 100)
            return 0;
        // The host rounds the encoder target down to whole kbps. Use the
        // confirmed value as a lower bound and round the requested percent up.
        return std::min(100LL, (1LL * floorKbps * confirmedPercent + encoderKbps - 1) / encoderKbps);
    }

    void reset(std::int64_t now)
    {
        *this = {};
        breakContinuity(now);
    }

    void breakContinuity(std::int64_t now)
    {
        m_stableSince = 0;
        m_delayedSamples = 0;
        m_renderSamplingSince = now;
        m_lastRenderSample = 0;
        clearRenderWindows();
    }

    void settled(std::int64_t now, bool confirmed, int confirmedPercent)
    {
        m_nextChange = now + (confirmed ? 1500 : 5000);
        breakContinuity(now);
        m_reconcile = !confirmed;
        if (confirmed && m_frameTrial.previousPercent) {
            if (confirmedPercent != m_frameTrial.trialPercent) {
                m_frameTrial = {};
                m_nextFrameTrial = now + 30000;
            } else if (!m_frameTrial.deadline) {
                m_frameTrial.deadline = now + 8000;
            }
        }
    }

    bool needsReconciliation() const { return m_reconcile; }
    bool reconcile(std::int64_t now) const { return m_reconcile && now >= m_nextChange; }

    void observeRenderWindow(std::int64_t now, std::uint32_t rendered,
                             int requestedFps, std::int64_t durationUs)
    {
        if (now <= m_lastRenderSample || requestedFps <= 0) return;
        const auto start = now - (durationUs + 999) / 1000;
        if (durationUs < 1000000 || durationUs > 2000000 || start < m_renderSamplingSince || rendered == 0) {
            clearRenderWindows();
            return;
        }
        if (m_lastRenderSample && start - m_lastRenderSample > 250) clearRenderWindows();
        m_lastRenderSample = now;
        const auto target = std::uint64_t(requestedFps) * durationUs;
        const auto renderedPer100 = std::uint64_t(rendered) * 100000000;
        m_lowFpsSamples = renderedPer100 < target * 95 ? std::min(RenderWindows, m_lowFpsSamples + 1) : 0;
        m_renderNearTarget = renderedPer100 >= target * 98;
        std::rotate(m_renderRates.begin(), m_renderRates.begin() + 1, m_renderRates.end());
        m_renderRates.back() = std::uint64_t(rendered) * 1000000000 / durationUs;
        m_renderCount = std::min(RenderWindows, m_renderCount + 1);
    }

    Decision next(std::int64_t now, int ceilingKbps, int confirmedPercent, int floorPercent,
                  std::uint32_t received, std::uint32_t missing, std::uint32_t rttMs)
    {
        if (ceilingKbps <= 0 || floorPercent < 1 || floorPercent > 100 ||
            confirmedPercent < 1 || confirmedPercent > 100 || m_reconcile)
            return {};
        if (confirmedPercent < floorPercent)
            return now >= m_nextChange ? Decision{floorPercent, "floor"} : Decision{};

        const auto frames = std::uint64_t(received) + missing;
        if (!frames) {
            breakContinuity(now);
            return {};
        }
        if (rttMs > 0) m_baselineRtt = std::min(m_baselineRtt, rttMs);
        const bool delayed = rttMs > 0 && rttMs - m_baselineRtt > 60;
        m_delayedSamples = delayed ? std::min(2, m_delayedSamples + 1) : 0;
        const bool congested = std::uint64_t(missing) * 100 > frames * 2 || m_delayedSamples >= 2;
        const bool healthyLink = !delayed && received > 0 && std::uint64_t(missing) * 1000 < frames * 3;
        if (!healthyLink) clearRenderWindows();
        if (congested) {
            m_stableSince = 0;
            if (m_frameTrial.previousPercent) {
                m_frameTrial = {};
                m_nextFrameTrial = now + 30000;
            }
            if (now < m_nextChange) return {};
            const bool severe = std::uint64_t(missing) * 100 > frames * 15;
            const int reduced = std::max(floorPercent, confirmedPercent * (severe ? 60 : 80) / 100);
            return reduced < confirmedPercent ? Decision{reduced, "network"} : Decision{};
        }

        const bool freshRender = m_lastRenderSample && now - m_lastRenderSample <= 2000;
        if (m_frameTrial.previousPercent) {
            m_stableSince = 0;
            if (delayed || now < m_nextChange || !m_frameTrial.deadline) return {};
            if (healthyLink && freshRender && m_renderCount == RenderWindows) {
                const auto gain = std::max<std::uint64_t>(2000, (m_frameTrial.baseline * 3 + 99) / 100);
                if (medianRenderRate() >= m_frameTrial.baseline + gain) {
                    m_frameRecoveryCeiling = confirmedPercent;
                    m_frameTrial = {};
                    m_nextFrameTrial = now + 10000;
                    return {};
                }
            } else if (now < m_frameTrial.deadline) {
                return {};
            }
            return {m_frameTrial.previousPercent, "frame_rate_restore"};
        }

        if (healthyLink && freshRender && m_lowFpsSamples == RenderWindows && now >= m_nextChange &&
            now >= m_nextFrameTrial) {
            const int reduced = std::max(floorPercent, confirmedPercent * 80 / 100);
            if (reduced < confirmedPercent) {
                m_frameTrial = {confirmedPercent, reduced, medianRenderRate(), 0};
                m_stableSince = 0;
                return {reduced, "frame_rate"};
            }
        }
        if (!healthyLink || !freshRender || !m_renderNearTarget) {
            m_stableSince = 0;
            return {};
        }
        if (!m_stableSince) m_stableSince = now;
        const int recoveryCeiling = std::max(floorPercent, m_frameRecoveryCeiling);
        if (now < m_nextChange || now - m_stableSince < 6000 || confirmedPercent >= recoveryCeiling)
            return {};
        const int step = std::max<int>((200000LL + ceilingKbps - 1) / ceilingKbps, (confirmedPercent + 9) / 10);
        return {std::min(recoveryCeiling, confirmedPercent + step), "recovery"};
    }

private:
    static constexpr int RenderWindows = 3;
    struct FrameTrial {
        int previousPercent = 0;
        int trialPercent = 0;
        std::uint64_t baseline = 0; // Median FPS in thousandths, as stored in m_renderRates.
        std::int64_t deadline = 0;
    };

    void clearRenderWindows()
    {
        m_lowFpsSamples = 0;
        m_renderNearTarget = false;
        m_renderCount = 0;
    }

    std::uint64_t medianRenderRate() const
    {
        auto sorted = m_renderRates;
        std::sort(sorted.begin(), sorted.end());
        return sorted[RenderWindows / 2];
    }

    std::int64_t m_stableSince = 0;
    std::int64_t m_nextChange = 0;
    std::int64_t m_nextFrameTrial = 0;
    std::int64_t m_renderSamplingSince = 0;
    std::int64_t m_lastRenderSample = 0;
    std::uint32_t m_baselineRtt = std::numeric_limits<std::uint32_t>::max();
    std::array<std::uint64_t, RenderWindows> m_renderRates {};
    FrameTrial m_frameTrial;
    int m_renderCount = 0;
    int m_frameRecoveryCeiling = 100;
    int m_delayedSamples = 0;
    int m_lowFpsSamples = 0;
    bool m_renderNearTarget = false;
    bool m_reconcile = false;
};
