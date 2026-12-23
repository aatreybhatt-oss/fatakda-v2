#pragma once

#include <cmath>
#include <cstdint>
#include <algorithm>
#include <random>
#include "TempoUtils.h"

struct HSLColor {
    float h = 0.0f; // Cumulative unwrapped hue (1.0 turn = 360 deg)
    float s = 0.8f; // Saturation [0.0, 1.0]
    float l = 0.3f; // Lightness [0.0, 1.0]
};

// Uniform Catmull-Rom cubic interpolation for C1-continuous color morphing
inline float CatmullRom(float p0, float p1, float p2, float p3, float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    return 0.5f * ((2.0f * p1) +
                   (-p0 + p2) * t +
                   (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
}

inline HSLColor RgbToHsl(const float rgb[3]) {
    float r = std::clamp(rgb[0], 0.0f, 1.0f);
    float g = std::clamp(rgb[1], 0.0f, 1.0f);
    float b = std::clamp(rgb[2], 0.0f, 1.0f);

    float maxC = std::max({r, g, b});
    float minC = std::min({r, g, b});
    float l = 0.5f * (maxC + minC);
    float d = maxC - minC;
    float s = 0.0f;
    float h = 0.0f;

    if (d > 1e-6f) {
        s = (l > 0.5f) ? (d / std::max(1e-6f, 2.0f - maxC - minC))
                       : (d / std::max(1e-6f, maxC + minC));
        if (maxC == r) {
            h = (g - b) / d + (g < b ? 6.0f : 0.0f);
        } else if (maxC == g) {
            h = (b - r) / d + 2.0f;
        } else {
            h = (r - g) / d + 4.0f;
        }
        h /= 6.0f;
    }

    return {h, s, l};
}

inline void HslToRgb(float h, float s, float l, float outRgb[3]) {
    h = h - std::floor(h);
    s = std::clamp(s, 0.0f, 1.0f);
    l = std::clamp(l, 0.0f, 1.0f);

    if (s <= 1e-6f) {
        outRgb[0] = outRgb[1] = outRgb[2] = l;
        return;
    }

    auto hue2rgb = [](float p, float q, float t) {
        if (t < 0.0f) t += 1.0f;
        if (t > 1.0f) t -= 1.0f;
        if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
        if (t < 1.0f / 2.0f) return q;
        if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
        return p;
    };

    float q = (l < 0.5f) ? (l * (1.0f + s)) : (l + s - l * s);
    float p = 2.0f * l - q;
    outRgb[0] = std::clamp(hue2rgb(p, q, h + 1.0f / 3.0f), 0.0f, 1.0f);
    outRgb[1] = std::clamp(hue2rgb(p, q, h), 0.0f, 1.0f);
    outRgb[2] = std::clamp(hue2rgb(p, q, h - 1.0f / 3.0f), 0.0f, 1.0f);
}

inline void ComputeComplementaryRgb(const float rgb[3], float outComp[3]) {
    outComp[0] = std::clamp(1.0f - rgb[0], 0.0f, 1.0f);
    outComp[1] = std::clamp(1.0f - rgb[1], 0.0f, 1.0f);
    outComp[2] = std::clamp(1.0f - rgb[2], 0.0f, 1.0f);
}

inline float ComputeComplementContrast(const float rgb[3]) {
    // Euclidean distance between C and (1 - C) in [0, 1]^3 RGB space
    float dr = 1.0f - 2.0f * rgb[0];
    float dg = 1.0f - 2.0f * rgb[1];
    float db = 1.0f - 2.0f * rgb[2];
    return std::sqrt(dr * dr + dg * dg + db * db);
}

// Per-layer 2-bar basis shape randomizer for vz.bfgener8r synchronized to shared bar/beat clock
class NoiseLayerRandomizer {
public:
    bool enabled = false;
    int beatInterval = 8;

    explicit NoiseLayerRandomizer(uint32_t seed)
        : m_rng(seed) {}

    void setEnabled(bool enable) {
        enabled = enable;
    }

    static int twoBarBeatCount(int beatsPerBar) {
        return std::max(1, 2 * std::max(1, beatsPerBar));
    }

    // Advances on the shared master beat counter; every 2 bars (2 * beatsPerBar) picks an
    // independent random basis shape different from the layer's current basis.
    bool onBeat(uint64_t masterBeatCount, int& basis, int numBases, int beatsPerBar = 4) {
        beatInterval = twoBarBeatCount(beatsPerBar);
        if (!enabled || numBases <= 1 || masterBeatCount == 0) {
            return false;
        }
        if ((masterBeatCount % static_cast<uint64_t>(beatInterval)) == 0) {
            std::uniform_int_distribution<int> dist(0, numBases - 2);
            int pick = dist(m_rng);
            if (pick >= basis) {
                ++pick;
            }
            basis = pick;
            return true;
        }
        return false;
    }

    static int displayStep(uint64_t masterBeatCount, int interval = 8, bool musicalClockActive = false) {
        if (interval <= 0) return 0;
        if (musicalClockActive) {
            return static_cast<int>((masterBeatCount % static_cast<uint64_t>(interval)) + 1);
        }
        if (masterBeatCount == 0) return 0;
        return static_cast<int>(((masterBeatCount - 1) % static_cast<uint64_t>(interval)) + 1);
    }

private:
    std::mt19937 m_rng;
};

// Tempo-synced continuous random color morpher with high-contrast complementary pairing
class MoodMachine {
public:
    bool enabled = false;
    int morphBeatsChoice = 2; // 0: 1 Beat, 1: 2 Beats, 2: 1 Bar, 3: 2 Bars
    float currentEffectiveBpm = kDefaultFallbackBpm;

    explicit MoodMachine(uint32_t seed = 0x51A7F00Du)
        : m_rng(seed) {}

    // Smooth saturation floor that rises across the middle lightness band so C and (1 - C)
    // never approach low-contrast muddy grays anywhere along the morph trajectory.
    static float MinSaturationForLightness(float l) {
        float distFromMid = l - 0.5f;
        float bump = std::exp(-(distFromMid * distFromMid) / (2.0f * 0.22f * 0.22f));
        return std::clamp(0.55f + 0.33f * bump, 0.55f, 0.88f);
    }

    static bool IsHighContrast(float h, float s, float l) {
        if (s < MinSaturationForLightness(l)) return false;
        if (l < 0.14f || l > 0.86f) return false;
        float rgb[3];
        HslToRgb(h, s, l, rgb);
        return ComputeComplementContrast(rgb) >= 0.95f;
    }

    float getBeatsPerTransition(int beatsPerBar = 4) const {
        const float bpb = static_cast<float>(std::max(1, beatsPerBar));
        switch (morphBeatsChoice) {
            case 0: return 1.0f;
            case 1: return 2.0f;
            case 2: return bpb;        // 1 Bar
            case 3: return 2.0f * bpb; // 2 Bars
            default: return bpb;
        }
    }

    void setEnabled(bool enable, const float currentPrimaryRgb[3]) {
        if (enable == enabled) return;
        enabled = enable;
        if (enabled) {
            initFromCurrentColor(currentPrimaryRgb);
        }
    }

    void update(float dt,
                float detectedBpm,
                float outColor1[3],
                float outColor2[3],
                bool doubleTimeFallback = false,
                int beatsPerBar = 4) {
        if (!enabled) return;

        currentEffectiveBpm = ResolveModulationBpm(detectedBpm, doubleTimeFallback);
        float transitionDuration = (60.0f / currentEffectiveBpm) * getBeatsPerTransition(beatsPerBar);
        if (transitionDuration < 0.05f) transitionDuration = 0.05f;

        m_progress += dt / transitionDuration;
        while (m_progress >= 1.0f) {
            m_progress -= 1.0f;
            m_p0 = m_p1;
            m_p1 = m_p2;
            m_p2 = m_p3;
            m_p3 = generateNextWaypoint(m_p2);
        }

        float h = CatmullRom(m_p0.h, m_p1.h, m_p2.h, m_p3.h, m_progress);
        float l = std::clamp(CatmullRom(m_p0.l, m_p1.l, m_p2.l, m_p3.l, m_progress), 0.14f, 0.86f);
        float s = std::clamp(CatmullRom(m_p0.s, m_p1.s, m_p2.s, m_p3.s, m_progress),
                             MinSaturationForLightness(l), 1.0f);

        HslToRgb(h, s, l, outColor1);
        ComputeComplementaryRgb(outColor1, outColor2);
    }

private:
    HSLColor m_p0{};
    HSLColor m_p1{};
    HSLColor m_p2{};
    HSLColor m_p3{};
    float m_progress = 0.0f;
    float m_hueDir = 1.0f;
    std::mt19937 m_rng;

    void initFromCurrentColor(const float rgb[3]) {
        HSLColor start = RgbToHsl(rgb);
        start.l = std::clamp(start.l, 0.14f, 0.86f);
        start.s = std::clamp(start.s, MinSaturationForLightness(start.l), 1.0f);

        m_p1 = start;
        m_p2 = generateNextWaypoint(m_p1);
        m_p3 = generateNextWaypoint(m_p2);
        m_p0 = {m_p1.h - (m_p2.h - m_p1.h), m_p1.s, m_p1.l};
        m_progress = 0.0f;
    }

    HSLColor generateNextWaypoint(const HSLColor& prev) {
        std::uniform_real_distribution<float> stepHueDist(0.16f, 0.44f);
        std::uniform_real_distribution<float> unitDist(0.0f, 1.0f);
        std::uniform_real_distribution<float> lightDist(0.14f, 0.86f);

        if (unitDist(m_rng) < 0.25f) {
            m_hueDir = -m_hueDir;
        }

        for (int attempt = 0; attempt < 32; ++attempt) {
            float candidateH = prev.h + m_hueDir * stepHueDist(m_rng);
            float candidateL = lightDist(m_rng);
            float minSat = MinSaturationForLightness(candidateL);
            float candidateS = minSat + unitDist(m_rng) * (1.0f - minSat);

            if (IsHighContrast(candidateH, candidateS, candidateL)) {
                return {candidateH, candidateS, candidateL};
            }
        }

        return {prev.h + m_hueDir * 0.28f, 0.90f, 0.30f};
    }
};
