#pragma once

#include <portaudio.h>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <array>
#include <cstdint>
#include "BiquadFilter.h"
#include "TempoUtils.h"

// Forward declare BTT struct from C library
struct Opaque_BTT_Struct;
typedef struct Opaque_BTT_Struct BTT;

struct AudioDeviceInfo {
    int id;
    std::string name;
    int maxInputChannels;
    double defaultSampleRate;
    bool isDefault;
};

class AudioEngine {
public:
    static constexpr size_t WAVEFORM_SIZE = 256;
    static constexpr size_t PCM_RING_FRAMES = 16384;

    AudioEngine();
    ~AudioEngine();

    bool init();
    void cleanup();

    // Device Management
    std::vector<AudioDeviceInfo> refreshInputDevices();
    bool startStream(int deviceIndex = -1, double sampleRate = -1.0, unsigned long bufferSize = 0);
    void stopStream();
    bool isRunning() const;
    int getCurrentDeviceId() const { return m_currentDeviceId; }
    std::string getCurrentDeviceName() const { return m_currentDeviceName; }

    // Sample Rate & Buffer Size
    bool setSampleRate(double sampleRate);
    double getSampleRate() const { return m_sampleRate; }

    bool setBufferSize(unsigned long bufferSize);
    unsigned long getBufferSize() const { return m_bufferSize; }

    bool isSampleRateSupported(int deviceIndex, double rate) const;

    // Live Metrics for UI (Thread-safe)
    float getPeakLevel() const { return m_peakLevel.load(std::memory_order_relaxed); }
    float getRmsLevel() const { return m_rmsLevel.load(std::memory_order_relaxed); }
    bool consumeOnsetEvent() { return m_onsetTriggered.exchange(false, std::memory_order_relaxed); }
    bool consumeBeatEvent() { return m_beatTriggered.exchange(false, std::memory_order_relaxed); }
    uint64_t getOnsetCount() const { return m_onsetCount.load(std::memory_order_relaxed); }
    uint64_t getBeatCount() const { return m_beatCount.load(std::memory_order_relaxed); }
    float getCurrentBpm() const { return m_currentBpm.load(std::memory_order_relaxed); }
    float getRawBpm() const { return m_rawBpm.load(std::memory_order_relaxed); }
    bool isBpmHalved() const {
        return !m_doubleTime.load(std::memory_order_relaxed) &&
               m_rawBpm.load(std::memory_order_relaxed) > kMaxSyncedBpm;
    }
    void setDoubleTimeEnabled(bool enabled) {
        m_doubleTime.store(enabled, std::memory_order_relaxed);
        float raw = m_rawBpm.load(std::memory_order_relaxed);
        m_currentBpm.store(ApplySyncedBpmConstraints(raw, enabled), std::memory_order_relaxed);
    }
    bool isDoubleTimeEnabled() const { return m_doubleTime.load(std::memory_order_relaxed); }
    float getTempoCertainty() const { return m_tempoCertainty.load(std::memory_order_relaxed); }
    void copyWaveform(float* outBuffer, size_t count);
    // Consumes full-spectrum interleaved stereo float PCM (pre-LPF) for ProjectM's own FFT
    size_t consumeRawStereoPcm(float* outInterleavedStereo, size_t maxFrames);

    // Pre-Filter (Low-Pass Filter) Controls
    void setFilterEnabled(bool enabled) {
        bool wasEnabled = m_filterEnabled.exchange(enabled, std::memory_order_relaxed);
        if (enabled && !wasEnabled) {
            m_filterResetPending.store(true, std::memory_order_relaxed);
        }
    }
    bool isFilterEnabled() const { return m_filterEnabled.load(std::memory_order_relaxed); }

    void setFilterCutoff(float cutoffHz) {
        m_filterCutoff.store(cutoffHz, std::memory_order_relaxed);
        m_filterDirty.store(true, std::memory_order_relaxed);
    }
    float getFilterCutoff() const { return m_filterCutoff.load(std::memory_order_relaxed); }

    void setFilterResonance(float q) {
        m_filterQ.store(q, std::memory_order_relaxed);
        m_filterDirty.store(true, std::memory_order_relaxed);
    }
    float getFilterResonance() const { return m_filterQ.load(std::memory_order_relaxed); }

    void setFilterSteepSlope(bool steep) {
        m_filterSteep.store(steep, std::memory_order_relaxed);
        m_filterDirty.store(true, std::memory_order_relaxed);
    }
    bool isFilterSteepSlope() const { return m_filterSteep.load(std::memory_order_relaxed); }

    // BTT Parameter Tuning
    void setOnsetThreshold(double numStdDevs);
    double getOnsetThreshold() const;

    void setOnsetThresholdMin(double minVal);
    double getOnsetThresholdMin() const;

    void setNoiseCancellationThreshold(double dB);
    double getNoiseCancellationThreshold() const;

    void setTempoRange(double minBpm, double maxBpm);
    void getTempoRange(double& minBpm, double& maxBpm) const;

    void resetBeatTracker();

private:
    static int paAudioCallback(const void* inputBuffer, void* outputBuffer,
                               unsigned long framesPerBuffer,
                               const PaStreamCallbackTimeInfo* timeInfo,
                               PaStreamCallbackFlags statusFlags,
                               void* userData);

    static void onOnsetDetected(void* self, unsigned long long sample_time);
    static void onBeatDetected(void* self, unsigned long long sample_time);

    void processAudioBlock(const float* input, unsigned long frames, int channels);
    void reinitBTT(double sampleRate);

    PaStream* m_stream = nullptr;
    BTT* m_btt = nullptr;
    bool m_paInitialized = false;

    int m_currentDeviceId = -1;
    std::string m_currentDeviceName = "None";
    int m_currentChannels = 1;
    double m_sampleRate = 48000.0;
    unsigned long m_bufferSize = 512;

    double m_savedOnsetThreshold = 0.1;
    double m_savedOnsetThresholdMin = 5.0;
    double m_savedNoiseCancellation = -74.0;
    double m_savedMinTempo = 50.0;
    double m_savedMaxTempo = 200.0;

    // Pre-processing filter
    BiquadFilter m_filter;
    std::atomic<bool> m_filterEnabled{false};
    std::atomic<float> m_filterCutoff{180.0f};
    std::atomic<float> m_filterQ{0.7071f};
    std::atomic<bool> m_filterSteep{true};
    std::atomic<bool> m_filterDirty{true};
    std::atomic<bool> m_filterResetPending{false};

    // Real-time atomic metrics
    std::atomic<float> m_peakLevel{0.0f};
    std::atomic<float> m_rmsLevel{0.0f};
    std::atomic<bool>  m_onsetTriggered{false};
    std::atomic<bool>  m_beatTriggered{false};
    std::atomic<bool>  m_doubleTime{false};
    std::atomic<bool>  m_bttResetPending{false};
    std::atomic<bool>  m_beatStateResetPending{false};
    std::atomic<uint64_t> m_onsetCount{0};
    std::atomic<uint64_t> m_beatCount{0};
    std::atomic<float> m_rawBpm{0.0f};
    std::atomic<float> m_currentBpm{0.0f};
    std::atomic<float> m_tempoCertainty{0.0f};

    // Audio-thread sub-beat timing state
    int m_beatSubCycle = 0;
    unsigned long long m_samplesSinceBeat = 0;
    bool m_midBeatPending = false;

    // Waveform snapshot
    std::mutex m_waveformMutex;
    std::array<float, WAVEFORM_SIZE> m_waveformBuffer{};

    // Lock-free SPSC full-spectrum stereo PCM ring buffer (for ProjectM FFT)
    std::array<float, PCM_RING_FRAMES * 2> m_pcmRingBuffer{};
    std::atomic<size_t> m_pcmWritePos{0};
    std::atomic<size_t> m_pcmReadPos{0};

    // Cache of devices
    std::vector<AudioDeviceInfo> m_devices;
};
