#pragma once

#include <cmath>
#include <algorithm>
#include <string>
#include <vector>
#include "VisualRenderer.h"
#include "TempoUtils.h"

// 1. Transient-Triggered AD Envelope (with decay-length retrigger lockout)
class TransientADEnvelope {
public:
    float attackTime = 0.012f;   // 12ms attack (fast punchy attack)
    int decayBeatsChoice = 2;    // 0: 1/4 Beat, 1: 1/2 Beat, 2: 1 Beat (Default), 3: 2 Beats, 4: 1 Bar
    int decayCurveMode = 0;      // 0: Exponential (musical RC decay), 1: Linear

    float value = 0.0f;          // Current output [0.0, 1.0]
    bool inAttack = false;
    float currentDecayDuration = 0.5f; // In seconds, dynamically computed from BPM
    float currentEffectiveBpm = kDefaultFallbackBpm;

    float lockoutRemaining = 0.0f;     // Lockout timer countdown in seconds
    float decaySpan = 0.5f;            // Remaining lockout duration when decay phase starts
    bool lastTriggerAccepted = false;  // True only on the frame an onset successfully triggered

    float getDecayBeatsMultiplier(int beatsPerBar = 4) const {
        switch (decayBeatsChoice) {
            case 0: return 0.25f; // 1/4 Beat
            case 1: return 0.50f; // 1/2 Beat
            case 2: return 1.00f; // 1 Beat (Default per spec)
            case 3: return 2.00f; // 2 Beats
            case 4: return static_cast<float>(std::max(1, beatsPerBar)); // 1 Bar
            default: return 1.00f;
        }
    }

    // Transient can only trigger once lockout timer expires AND envelope has returned to zero
    bool canTrigger() const {
        return !inAttack && value <= 0.0f && lockoutRemaining <= 0.0f;
    }

    bool isLockedOut() const {
        return !canTrigger();
    }

    bool trigger() {
        if (!canTrigger()) {
            return false;
        }
        inAttack = true;
        lockoutRemaining = currentDecayDuration;
        decaySpan = currentDecayDuration;
        return true;
    }

    void update(float dt,
                float bpm,
                bool doubleTimeFallback = false,
                bool rawOnsetDetected = false,
                int beatsPerBar = 4) {
        currentEffectiveBpm = ResolveModulationBpm(bpm, doubleTimeFallback);
        currentDecayDuration = (60.0f / currentEffectiveBpm) * getDecayBeatsMultiplier(beatsPerBar);
        if (currentDecayDuration <= 0.01f) currentDecayDuration = 0.01f;

        lastTriggerAccepted = false;

        // First advance any active envelope/lockout by dt so triggers arriving on the exact
        // frame the envelope returns to zero can fire cleanly without a 1-frame delay.
        if (inAttack || value > 0.0f || lockoutRemaining > 0.0f) {
            stepEnvelope(dt);
        }

        if (rawOnsetDetected && canTrigger()) {
            lastTriggerAccepted = trigger();
            if (lastTriggerAccepted) {
                stepEnvelope(dt);
            }
        }
    }

    float getValue() const { return value; }

private:
    void stepEnvelope(float dt) {
        lockoutRemaining = std::max(0.0f, lockoutRemaining - dt);
        if (lockoutRemaining < 1e-5f) {
            lockoutRemaining = 0.0f;
        }

        if (inAttack) {
            float attackRate = 1.0f / std::max(0.001f, attackTime);
            value += dt * attackRate;
            if (value >= 1.0f) {
                value = 1.0f;
                inAttack = false;
                decaySpan = lockoutRemaining;
            }
            return;
        }

        if (decaySpan > 0.001f && lockoutRemaining > 0.0f) {
            float u = std::clamp(1.0f - (lockoutRemaining / decaySpan), 0.0f, 1.0f);
            if (decayCurveMode == 0) {
                // Normalized exponential RC curve hitting exact 0.0 at u == 1.0 (end of lockout)
                constexpr float kExpK = 4.2f;
                const float expTail = std::exp(-kExpK);
                value = std::max(0.0f, (std::exp(-kExpK * u) - expTail) / (1.0f - expTail));
            } else {
                value = std::max(0.0f, 1.0f - u);
            }
        } else {
            if (lockoutRemaining <= 0.0f && decaySpan > 0.001f) {
                value = 0.0f;
            } else if (value > 0.0f) {
                // Fallback if attack outlasted currentDecayDuration
                float decayRate = (decayCurveMode == 0 ? 3.6f : 1.0f) / currentDecayDuration;
                if (decayCurveMode == 0) {
                    value *= std::exp(-dt * decayRate);
                    if (value < 0.001f) value = 0.0f;
                } else {
                    value = std::max(0.0f, value - dt * decayRate);
                }
            }
        }
    }
};

// 2. Tempo-Synced Bi-Directional LFO
class TempoSyncedLFO {
public:
    int waveform = 0;           // 0: Sine (Bi-directional), 1: Triangle, 2: Saw Up, 3: Saw Down, 4: Square
    int rateDivision = 2;       // 0: 1/4 Beat, 1: 1/2 Beat, 2: 1 Beat (Default), 3: 2 Beats, 4: 1 Bar
    float phase = 0.0f;         // [0, 2*pi)
    float value = 0.0f;         // Bi-directional output [-1.0, +1.0]
    float currentFrequency = 2.0f; // Hz
    float currentPeriod = 0.5f;    // seconds
    float currentEffectiveBpm = kDefaultFallbackBpm;
    float displayQuarterBpm = kDefaultFallbackBpm;

    float getRateMultiplier(int beatsPerBar = 4) const {
        switch (rateDivision) {
            case 0: return 0.25f; // 1/4 Beat
            case 1: return 0.50f; // 1/2 Beat
            case 2: return 1.00f; // 1 Beat (Default)
            case 3: return 2.00f; // 2 Beats
            case 4: return static_cast<float>(std::max(1, beatsPerBar)); // 1 Bar
            default: return 1.00f;
        }
    }

    void update(float dt,
                float bpm,
                bool doubleTimeFallback = false,
                int beatsPerBar = 4,
                bool hasClockPhase = false,
                double continuousBeat = 0.0,
                float displayQuarterBpmOverride = 0.0f) {
        currentEffectiveBpm = ResolveModulationBpm(bpm, doubleTimeFallback);
        displayQuarterBpm = (std::isfinite(displayQuarterBpmOverride) && displayQuarterBpmOverride >= 20.0f)
            ? displayQuarterBpmOverride
            : currentEffectiveBpm;

        const float mult = getRateMultiplier(beatsPerBar);
        currentPeriod = (60.0f / currentEffectiveBpm) * mult;
        if (currentPeriod <= 0.005f) currentPeriod = 0.005f;
        currentFrequency = 1.0f / currentPeriod;

        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kTwoPi = 2.0f * kPi;
        if (hasClockPhase) {
            double cyc = std::fmod(continuousBeat / static_cast<double>(mult), 1.0);
            if (cyc < 0.0) cyc += 1.0;
            phase = static_cast<float>(cyc * static_cast<double>(kTwoPi));
        } else {
            phase = std::fmod(phase + kTwoPi * currentFrequency * dt, kTwoPi);
        }

        float normPhase = phase / kTwoPi; // [0.0, 1.0)

        // All waveforms are strictly bi-directional: [-1.0, +1.0]
        switch (waveform) {
            case 0: // Sine (Bi-directional)
                value = std::sin(phase);
                break;
            case 1: // Triangle (Bi-directional)
                value = 2.0f * std::fabs(2.0f * (normPhase - std::floor(normPhase + 0.5f))) - 1.0f;
                break;
            case 2: // Saw Up (Bi-directional)
                value = 2.0f * normPhase - 1.0f;
                break;
            case 3: // Saw Down (Bi-directional)
                value = 1.0f - 2.0f * normPhase;
                break;
            case 4: // Square (Bi-directional)
                value = (normPhase < 0.5f) ? 1.0f : -1.0f;
                break;
            default:
                value = std::sin(phase);
                break;
        }
    }

    float getValue() const { return value; }
};

// 3. Dual-Stage C1-Continuous RMS Smoother & Audio RMS Modulator
class TwoStageRmsSmoother {
public:
    float stage1 = 0.0f;
    float value = 0.0f;

    float update(float dt, float inputRms, float smoothing) {
        const float s = std::clamp(smoothing, 0.0f, 1.0f);
        const float tauRise = 0.020f + s * 0.240f; // 20ms .. 260ms
        const float tauFall = 0.045f + s * 0.480f; // 45ms .. 525ms

        const float tau1 = (inputRms > stage1) ? tauRise : tauFall;
        const float alpha1 = 1.0f - std::exp(-dt / std::max(0.005f, tau1));
        stage1 += (inputRms - stage1) * alpha1;

        const float tau2 = (stage1 > value) ? tauRise : tauFall;
        const float alpha2 = 1.0f - std::exp(-dt / std::max(0.005f, tau2));
        value += (stage1 - value) * alpha2;

        return value;
    }

    void reset() {
        stage1 = 0.0f;
        value = 0.0f;
    }
};

class AudioRMSModulator {
public:
    float value = 0.0f;          // Output [0.0, 1.0]
    float sensitivity = 1.8f;    // Input gain multiplier
    float smoothing = 0.55f;     // [0.0, 1.0] dual-stage envelope smoothing
    TwoStageRmsSmoother smoother;

    void update(float dt, float rawRms) {
        float target = std::clamp(rawRms * sensitivity, 0.0f, 1.0f);
        value = smoother.update(dt, target, smoothing);
    }

    float getValue() const { return value; }
};

// Modulation source assigned directly to any parameter
struct ParamModulation {
    int source = 0;              // 0: None (Default), 1: Transient AD Env, 2: Tempo LFO, 3: Audio RMS
    float depth = 0.5f;          // [-1.0f, +1.0f] bipolar depth
    float liveDelta = 0.0f;      // Current live deflection for UI display
};

// Central Modulation Engine
class ModulationSystem {
public:
    TransientADEnvelope adEnvelope;
    TempoSyncedLFO tempoLFO;
    AudioRMSModulator rmsMod;

    // Per-parameter modulation assignments (default: None for all parameters)
    ParamModulation modZoom1;
    ParamModulation modSpeed1;

    ParamModulation modZoom2;
    ParamModulation modSpeed2;

    ParamModulation modMixAmount;
    ParamModulation modMidpoint;
    ParamModulation modThreshold;
    ParamModulation modFlash;

    ModulationSystem() {
        // All parameters default to source = 0 (None), so nothing is stuck!
    }

    void update(float dt,
                float bpm,
                float rawRms,
                bool rawOnsetDetected,
                bool doubleTimeFallback = false,
                int beatsPerBar = 4,
                bool hasClockPhase = false,
                double continuousBeat = 0.0,
                float displayQuarterBpm = 0.0f) {
        adEnvelope.update(dt, bpm, doubleTimeFallback, rawOnsetDetected, beatsPerBar);
        tempoLFO.update(dt, bpm, doubleTimeFallback, beatsPerBar, hasClockPhase, continuousBeat, displayQuarterBpm);
        rmsMod.update(dt, rawRms);
    }

    float evaluateParam(ParamModulation& pm, float scale) {
        if (pm.source == 0) {
            pm.liveDelta = 0.0f;
            return 0.0f;
        }

        float srcVal = 0.0f;
        if (pm.source == 1) srcVal = adEnvelope.getValue();      // [0, 1]
        else if (pm.source == 2) srcVal = tempoLFO.getValue();   // [-1, 1] bi-directional
        else if (pm.source == 3) srcVal = rmsMod.getValue();      // [0, 1]

        float delta = srcVal * pm.depth * scale;
        pm.liveDelta = srcVal * pm.depth;
        return delta;
    }

    void apply(const VisualParams& baseParams, float baseFlash, VisualParams& outParams, float& outFlash) {
        outParams = baseParams;

        // BFG 1
        outParams.bfg1.zoom = std::clamp(baseParams.bfg1.zoom + evaluateParam(modZoom1, 8.0f), 0.5f, 25.0f);
        outParams.bfg1.speed = std::clamp(baseParams.bfg1.speed + evaluateParam(modSpeed1, 1.5f), 0.0f, 5.0f);

        // BFG 2
        outParams.bfg2.zoom = std::clamp(baseParams.bfg2.zoom + evaluateParam(modZoom2, 8.0f), 0.5f, 25.0f);
        outParams.bfg2.speed = std::clamp(baseParams.bfg2.speed + evaluateParam(modSpeed2, 1.5f), 0.0f, 5.0f);

        // ModeMixer
        outParams.modemixr.mixAmount = std::clamp(baseParams.modemixr.mixAmount + evaluateParam(modMixAmount, 0.6f), 0.0f, 1.0f);

        // 2Tonr
        outParams.twoTonr.midpoint = std::clamp(baseParams.twoTonr.midpoint + evaluateParam(modMidpoint, 0.45f), 0.0f, 1.0f);
        outParams.twoTonr.threshold = std::clamp(baseParams.twoTonr.threshold + evaluateParam(modThreshold, 0.5f), 0.0f, 1.0f);
        outFlash = std::clamp(baseFlash + evaluateParam(modFlash, 1.0f), 0.0f, 2.0f);
    }
};
