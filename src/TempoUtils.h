#pragma once

#include <algorithm>
#include <cmath>

constexpr float kMaxSyncedBpm = 135.0f;
constexpr float kDefaultFallbackBpm = 120.0f;
constexpr float kMinManualBpm = 20.0f;
constexpr float kMaxManualBpm = 300.0f;

enum class TempoSourceMode : int {
    AutoBtt = 0,
    Manual = 1,
    Link = 2,
    MidiClock = 3
};

enum class TempoRateChoice : int {
    Half = 0,
    Normal = 1,
    Double = 2
};

inline float TempoRateMultiplier(int rateChoice) {
    switch (rateChoice) {
        case 0: return 0.5f;
        case 2: return 2.0f;
        case 1:
        default: return 1.0f;
    }
}

struct TimeSignature {
    int numerator = 4;   // Beats per bar [1..16]
    int denominator = 4; // Beat note value: 2, 4, 8, 16

    static int clampDenominator(int den) {
        if (den <= 2) return 2;
        if (den <= 4) return 4;
        if (den <= 8) return 8;
        return 16;
    }

    static TimeSignature clamped(int num, int den) {
        TimeSignature ts;
        ts.numerator = std::clamp(num, 1, 16);
        ts.denominator = clampDenominator(den);
        return ts;
    }

    double quarterNotesPerBeat() const {
        return 4.0 / static_cast<double>(clampDenominator(denominator));
    }

    double beatsPerQuarterNote() const {
        return static_cast<double>(clampDenominator(denominator)) / 4.0;
    }

    double barQuarterBeats() const {
        return static_cast<double>(std::clamp(numerator, 1, 16)) * quarterNotesPerBeat();
    }

    int midiTicksPerBeat() const {
        // 24 PPQN * (4 / denominator) = 96 / denominator (exact integer for 2, 4, 8, 16)
        return std::max(1, 96 / clampDenominator(denominator));
    }
};

// Automatically halves detected tempos above 135 BPM (e.g., 140 BPM -> 70 BPM).
inline float NormalizeSyncedBpm(float bpm) {
    if (!std::isfinite(bpm) || bpm <= 0.0f) {
        return 0.0f;
    }
    while (bpm > kMaxSyncedBpm) {
        bpm *= 0.5f;
    }
    return bpm;
}

// Applies the > 135 BPM halving constraint and optional manual 2x double-time multiplier.
inline float ApplySyncedBpmConstraints(float rawBpm, bool doubleTime) {
    float baseBpm = NormalizeSyncedBpm(rawBpm);
    if (baseBpm <= 0.0f) {
        return 0.0f;
    }
    return doubleTime ? (baseBpm * 2.0f) : baseBpm;
}

// Resolves a pre-constrained synced BPM (falling back to 120 BPM before tracker lock,
// or 240 BPM if manual 2x double-time is engaged before lock).
inline float ResolveModulationBpm(float syncedBpm, bool doubleTimeFallback = false) {
    if (std::isfinite(syncedBpm) && syncedBpm >= 20.0f && syncedBpm <= 1200.0f) {
        return syncedBpm;
    }
    return doubleTimeFallback ? (kDefaultFallbackBpm * 2.0f) : kDefaultFallbackBpm;
}
