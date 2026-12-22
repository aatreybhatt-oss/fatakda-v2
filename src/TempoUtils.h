#pragma once

#include <cmath>

constexpr float kMaxSyncedBpm = 135.0f;
constexpr float kDefaultFallbackBpm = 120.0f;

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
    if (std::isfinite(syncedBpm) && syncedBpm >= 30.0f && syncedBpm <= 600.0f) {
        return syncedBpm;
    }
    return doubleTimeFallback ? (kDefaultFallbackBpm * 2.0f) : kDefaultFallbackBpm;
}
