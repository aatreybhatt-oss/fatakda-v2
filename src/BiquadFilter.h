#pragma once

#include <cmath>
#include <algorithm>
#include <cstddef>

class BiquadFilter {
public:
    BiquadFilter() {
        setLowPass(180.0f, 48000.0f, 0.7071f, true);
    }

    void reset() {
        z1_1 = z2_1 = 0.0f;
        z1_2 = z2_2 = 0.0f;
    }

    void setLowPass(float cutoffHz, float sampleRate, float Q = 0.7071f, bool steepSlope = true) {
        m_cutoff = cutoffHz;
        m_sampleRate = sampleRate;
        m_Q = Q;
        m_fourthOrder = steepSlope;

        float nyquist = sampleRate * 0.48f;
        float safeCutoff = std::clamp(cutoffHz, 20.0f, nyquist);

        float w0 = 2.0f * 3.14159265358979323846f * safeCutoff / sampleRate;
        float cosw0 = std::cos(w0);
        float sinw0 = std::sin(w0);
        float alpha = sinw0 / (2.0f * Q);

        float a0 = 1.0f + alpha;
        b0 = ((1.0f - cosw0) * 0.5f) / a0;
        b1 = (1.0f - cosw0) / a0;
        b2 = ((1.0f - cosw0) * 0.5f) / a0;
        a1 = (-2.0f * cosw0) / a0;
        a2 = (1.0f - alpha) / a0;
    }

    float getCutoff() const { return m_cutoff; }
    float getQ() const { return m_Q; }
    bool isSteepSlope() const { return m_fourthOrder; }

    inline float processSample(float in) {
        // Stage 1 (12 dB/oct)
        float out1 = b0 * in + z1_1;
        z1_1 = b1 * in - a1 * out1 + z2_1;
        z2_1 = b2 * in - a2 * out1;

        if (!m_fourthOrder) {
            return out1;
        }

        // Stage 2 (Cascaded for 24 dB/oct slope)
        float out2 = b0 * out1 + z1_2;
        z1_2 = b1 * out1 - a1 * out2 + z2_2;
        z2_2 = b2 * out1 - a2 * out2;
        return out2;
    }

    void process(float* buffer, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            buffer[i] = processSample(buffer[i]);
        }
    }

private:
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;

    // Filter states (Direct Form II Transposed)
    float z1_1 = 0.0f, z2_1 = 0.0f;
    float z1_2 = 0.0f, z2_2 = 0.0f;

    float m_cutoff = 180.0f;
    float m_sampleRate = 48000.0f;
    float m_Q = 0.7071f;
    bool m_fourthOrder = true;
};
