#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>

struct MidiClockSnapshot {
    bool active = false;             // True while 0xF8 ticks are actively arriving
    bool transportPlaying = false;   // True after 0xFA/0xFB (or ticks) until 0xFC or timeout
    double bpm = 0.0;                // Smoothed quarter-note BPM (retained across stops)
    uint64_t totalTicks = 0;         // 24 PPQN ticks since Start / SPP
    uint64_t lastTickSteadyNs = 0;   // Timestamp of latest 0xF8 tick
    double smoothedTickIntervalSec = 0.0;
    uint64_t startEventSeq = 0;      // Incremented on 0xFA Start or 0xF2 SPP jump
    std::string connectedSourceName;
};

// Shared pure-C++ 24-PPQN MIDI Clock decoder and quarter-note window BPM smoother.
// Used identically by CoreMIDI (macOS) and WinMM (Windows).
class MidiClockDecoder {
public:
    static constexpr uint64_t kClockTimeoutNs = 650000000ULL; // 650 ms

    static uint64_t steadyNowNs() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    void reset(bool preserveLastBpm = true) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_windowHead = 0;
        m_windowCount = 0;
        m_lastTickNs = 0;
        m_totalTicks = 0;
        m_transportPlaying = false;
        m_expectDownbeatTick = false;
        m_sppBytesExpected = 0;
        m_sppByteIndex = 0;
        if (!preserveLastBpm) {
            m_smoothedBpm = 0.0;
            m_smoothedTickIntervalSec = 0.0;
        }
    }

    void setConnectedSourceName(std::string name) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_connectedSourceName = std::move(name);
    }

    void processBytes(const uint8_t* data, size_t length, uint64_t eventSteadyNs) {
        if (!data || length == 0) return;
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t i = 0; i < length; ++i) {
            processByteLocked(data[i], eventSteadyNs);
        }
    }

    // Convenience path for Windows WinMM MIM_DATA (packed 3-byte short message).
    void processShortMessage(uint32_t msg, uint64_t eventSteadyNs) {
        const uint8_t b0 = static_cast<uint8_t>(msg & 0xFFu);
        std::lock_guard<std::mutex> lock(m_mutex);
        if (b0 >= 0xF8u) {
            processByteLocked(b0, eventSteadyNs);
        } else if (b0 == 0xF2u) {
            const uint8_t lsb = static_cast<uint8_t>((msg >> 8) & 0x7Fu);
            const uint8_t msb = static_cast<uint8_t>((msg >> 16) & 0x7Fu);
            onSongPositionLocked(static_cast<uint16_t>(lsb) | (static_cast<uint16_t>(msb) << 7));
        }
    }

    MidiClockSnapshot snapshot(uint64_t nowSteadyNs) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        MidiClockSnapshot s;
        const bool ticksRecent = (m_lastTickNs > 0) &&
                                 (nowSteadyNs >= m_lastTickNs) &&
                                 ((nowSteadyNs - m_lastTickNs) <= kClockTimeoutNs);
        s.active = ticksRecent && (m_smoothedBpm > 0.0);
        s.transportPlaying = m_transportPlaying && ticksRecent;
        s.bpm = m_smoothedBpm;
        s.totalTicks = m_totalTicks;
        s.lastTickSteadyNs = m_lastTickNs;
        s.smoothedTickIntervalSec = m_smoothedTickIntervalSec;
        s.startEventSeq = m_startEventSeq;
        s.connectedSourceName = m_connectedSourceName;
        return s;
    }

private:
    static constexpr int kWindowSize = 25; // 24 inter-tick intervals = 1 quarter note

    void processByteLocked(uint8_t b, uint64_t nowNs) {
        // System Real-Time messages (0xF8..0xFF) can interleave anywhere without disturbing running data
        if (b >= 0xF8u) {
            switch (b) {
                case 0xF8u: // Timing Clock
                    onClockTickLocked(nowNs);
                    break;
                case 0xFAu: // Start
                    onStartLocked();
                    break;
                case 0xFBu: // Continue
                    m_transportPlaying = true;
                    break;
                case 0xFCu: // Stop
                    m_transportPlaying = false;
                    m_expectDownbeatTick = false;
                    break;
                default:
                    break;
            }
            return;
        }

        if (b >= 0x80u) {
            m_sppBytesExpected = (b == 0xF2u) ? 2 : 0;
            m_sppByteIndex = 0;
            return;
        }

        if (m_sppBytesExpected > 0) {
            m_sppData[m_sppByteIndex++] = b;
            if (m_sppByteIndex >= 2) {
                const uint16_t spp16ths = static_cast<uint16_t>(m_sppData[0]) |
                                          (static_cast<uint16_t>(m_sppData[1]) << 7);
                onSongPositionLocked(spp16ths);
                m_sppBytesExpected = 0;
                m_sppByteIndex = 0;
            }
        }
    }

    void onStartLocked() {
        m_totalTicks = 0;
        m_transportPlaying = true;
        m_expectDownbeatTick = true;
        m_windowHead = 0;
        m_windowCount = 0;
        ++m_startEventSeq;
    }

    void onSongPositionLocked(uint16_t spp16ths) {
        m_totalTicks = static_cast<uint64_t>(spp16ths) * 6ULL;
        m_expectDownbeatTick = true;
        m_windowHead = 0;
        m_windowCount = 0;
        ++m_startEventSeq;
    }

    void onClockTickLocked(uint64_t nowNs) {
        if (m_lastTickNs > 0 && nowNs > m_lastTickNs && (nowNs - m_lastTickNs) > kClockTimeoutNs) {
            m_windowHead = 0;
            m_windowCount = 0;
        }

        if (m_expectDownbeatTick) {
            m_expectDownbeatTick = false;
        } else {
            ++m_totalTicks;
        }

        m_lastTickNs = nowNs;
        m_transportPlaying = true;

        m_tickTimes[m_windowHead] = nowNs;
        m_windowHead = (m_windowHead + 1) % kWindowSize;
        if (m_windowCount < kWindowSize) {
            ++m_windowCount;
        }

        if (m_windowCount >= 4) {
            const int spanTicks = (m_windowCount >= kWindowSize) ? 24 : (m_windowCount - 1);
            const int newestIdx = (m_windowHead - 1 + kWindowSize) % kWindowSize;
            const int oldestIdx = (newestIdx - spanTicks + kWindowSize) % kWindowSize;
            const uint64_t newestNs = m_tickTimes[newestIdx];
            const uint64_t oldestNs = m_tickTimes[oldestIdx];
            if (newestNs > oldestNs) {
                const double spanSec = static_cast<double>(newestNs - oldestNs) * 1e-9;
                const double tickSec = spanSec / static_cast<double>(spanTicks);
                const double instBpm = 60.0 / (tickSec * 24.0);
                if (std::isfinite(instBpm) && instBpm >= 20.0 && instBpm <= 300.0) {
                    if (m_smoothedBpm <= 0.0 || std::fabs(instBpm - m_smoothedBpm) > 4.0) {
                        m_smoothedBpm = instBpm;
                    } else {
                        m_smoothedBpm += (instBpm - m_smoothedBpm) * 0.22;
                    }
                    m_smoothedTickIntervalSec = 60.0 / (m_smoothedBpm * 24.0);
                }
            }
        }
    }

    mutable std::mutex m_mutex;
    std::array<uint64_t, kWindowSize> m_tickTimes{};
    int m_windowHead = 0;
    int m_windowCount = 0;
    uint64_t m_lastTickNs = 0;
    uint64_t m_totalTicks = 0;
    uint64_t m_startEventSeq = 0;
    double m_smoothedBpm = 0.0;
    double m_smoothedTickIntervalSec = 0.0;
    bool m_transportPlaying = false;
    bool m_expectDownbeatTick = false;
    int m_sppBytesExpected = 0;
    int m_sppByteIndex = 0;
    std::array<uint8_t, 2> m_sppData{};
    std::string m_connectedSourceName;
};
