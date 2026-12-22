#include "AudioEngine.h"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <vector>

extern "C" {
    #include "BTT.h"
}

AudioEngine::AudioEngine() {
}

AudioEngine::~AudioEngine() {
    cleanup();
}

bool AudioEngine::init() {
    PaError err = Pa_Initialize();
    if (err != paNoError) {
        std::cerr << "[AudioEngine] Pa_Initialize error: " << Pa_GetErrorText(err) << std::endl;
        return false;
    }
    m_paInitialized = true;

    // Initialize BTT with configured sample rate
    reinitBTT(m_sampleRate);

    refreshInputDevices();
    return true;
}

void AudioEngine::reinitBTT(double sampleRate) {
    if (m_btt) {
        btt_destroy(m_btt);
        m_btt = nullptr;
    }

    m_btt = btt_new(
        BTT_SUGGESTED_SPECTRAL_FLUX_STFT_LEN,
        BTT_SUGGESTED_SPECTRAL_FLUX_STFT_OVERLAP,
        BTT_SUGGESTED_OSS_FILTER_ORDER,
        BTT_SUGGESTED_OSS_LENGTH,
        BTT_SUGGESTED_ONSET_THRESHOLD_N,
        BTT_SUGGESTED_CBSS_LENGTH,
        sampleRate,
        BTT_DEFAULT_ANALYSIS_LATENCY_ONSET_ADJUSTMENT,
        BTT_DEFAULT_ANALYSIS_LATENCY_BEAT_ADJUSTMENT
    );

    if (!m_btt) {
        std::cerr << "[AudioEngine] Failed to create BTT instance at " << sampleRate << " Hz" << std::endl;
        return;
    }

    btt_set_onset_tracking_callback(m_btt, onOnsetDetected, this);
    btt_set_beat_tracking_callback(m_btt, onBeatDetected, this);
    btt_set_tracking_mode(m_btt, BTT_ONSET_AND_TEMPO_AND_BEAT_TRACKING);

    // Re-apply saved tuning parameters
    btt_set_onset_threshold(m_btt, m_savedOnsetThreshold);
    btt_set_onset_threshold_min(m_btt, m_savedOnsetThresholdMin);
    btt_set_noise_cancellation_threshold(m_btt, m_savedNoiseCancellation);
    btt_set_min_tempo(m_btt, m_savedMinTempo);
    btt_set_max_tempo(m_btt, m_savedMaxTempo);
}

void AudioEngine::cleanup() {
    stopStream();

    if (m_btt) {
        btt_destroy(m_btt);
        m_btt = nullptr;
    }

    if (m_paInitialized) {
        Pa_Terminate();
        m_paInitialized = false;
    }
}

std::vector<AudioDeviceInfo> AudioEngine::refreshInputDevices() {
    m_devices.clear();
    if (!m_paInitialized) return m_devices;

    int numDevices = Pa_GetDeviceCount();
    if (numDevices < 0) {
        std::cerr << "[AudioEngine] Error getting device count: " << Pa_GetErrorText(numDevices) << std::endl;
        return m_devices;
    }

    PaDeviceIndex defaultInput = Pa_GetDefaultInputDevice();

    for (int i = 0; i < numDevices; ++i) {
        const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
        if (info && info->maxInputChannels > 0) {
            AudioDeviceInfo dev;
            dev.id = i;
            dev.name = info->name ? info->name : "Unknown Device";
            dev.maxInputChannels = info->maxInputChannels;
            dev.defaultSampleRate = info->defaultSampleRate;
            dev.isDefault = (i == defaultInput);
            m_devices.push_back(dev);
        }
    }

    return m_devices;
}

bool AudioEngine::isSampleRateSupported(int deviceIndex, double rate) const {
    if (!m_paInitialized || deviceIndex < 0) return false;
    const PaDeviceInfo* info = Pa_GetDeviceInfo(deviceIndex);
    if (!info) return false;

    PaStreamParameters inputParameters;
    inputParameters.device = deviceIndex;
    inputParameters.channelCount = std::min(2, info->maxInputChannels);
    inputParameters.sampleFormat = paFloat32;
    inputParameters.suggestedLatency = info->defaultLowInputLatency;
    inputParameters.hostApiSpecificStreamInfo = nullptr;

    return (Pa_IsFormatSupported(&inputParameters, nullptr, rate) == paFormatIsSupported);
}

bool AudioEngine::setSampleRate(double sampleRate) {
    if (m_sampleRate == sampleRate && isRunning()) return true;
    m_sampleRate = sampleRate;

    if (isRunning()) {
        return startStream(m_currentDeviceId, m_sampleRate, m_bufferSize);
    } else {
        reinitBTT(m_sampleRate);
        m_filter.reset();
        m_filter.setLowPass(
            m_filterCutoff.load(std::memory_order_relaxed),
            static_cast<float>(m_sampleRate),
            m_filterQ.load(std::memory_order_relaxed),
            m_filterSteep.load(std::memory_order_relaxed)
        );
        return true;
    }
}

bool AudioEngine::setBufferSize(unsigned long bufferSize) {
    if (m_bufferSize == bufferSize && isRunning()) return true;
    m_bufferSize = bufferSize;

    if (isRunning()) {
        return startStream(m_currentDeviceId, m_sampleRate, m_bufferSize);
    }
    return true;
}

bool AudioEngine::startStream(int deviceIndex, double sampleRate, unsigned long bufferSize) {
    if (!m_paInitialized) return false;

    stopStream();

    if (deviceIndex >= 0) {
        m_currentDeviceId = deviceIndex;
    } else if (m_currentDeviceId < 0) {
        m_currentDeviceId = Pa_GetDefaultInputDevice();
    }

    if (sampleRate > 0.0) {
        m_sampleRate = sampleRate;
    }
    if (bufferSize > 0) {
        m_bufferSize = bufferSize;
    }

    if (m_currentDeviceId == paNoDevice) {
        std::cerr << "[AudioEngine] No valid input device found." << std::endl;
        return false;
    }

    const PaDeviceInfo* info = Pa_GetDeviceInfo(m_currentDeviceId);
    if (!info) {
        std::cerr << "[AudioEngine] Invalid device index: " << m_currentDeviceId << std::endl;
        return false;
    }

    m_currentDeviceName = info->name ? info->name : "Unknown Device";
    m_currentChannels = std::min(2, info->maxInputChannels);

    PaStreamParameters inputParameters;
    inputParameters.device = m_currentDeviceId;
    inputParameters.channelCount = m_currentChannels;
    inputParameters.sampleFormat = paFloat32;
    inputParameters.suggestedLatency = info->defaultLowInputLatency;
    inputParameters.hostApiSpecificStreamInfo = nullptr;

    // Verify format support
    PaError checkErr = Pa_IsFormatSupported(&inputParameters, nullptr, m_sampleRate);
    if (checkErr != paFormatIsSupported) {
        std::cerr << "[AudioEngine] Sample rate " << m_sampleRate << " Hz not supported, falling back to " << info->defaultSampleRate << " Hz" << std::endl;
        m_sampleRate = info->defaultSampleRate;
    }

    // Reinitialize BTT for the chosen sample rate
    reinitBTT(m_sampleRate);

    m_filter.reset();
    m_filter.setLowPass(
        m_filterCutoff.load(std::memory_order_relaxed),
        static_cast<float>(m_sampleRate),
        m_filterQ.load(std::memory_order_relaxed),
        m_filterSteep.load(std::memory_order_relaxed)
    );

    PaError err = Pa_OpenStream(
        &m_stream,
        &inputParameters,
        nullptr, // No output
        m_sampleRate,
        m_bufferSize,
        paClipOff,
        paAudioCallback,
        this
    );

    if (err != paNoError) {
        std::cerr << "[AudioEngine] Pa_OpenStream error: " << Pa_GetErrorText(err) << std::endl;
        m_stream = nullptr;
        return false;
    }

    err = Pa_StartStream(m_stream);
    if (err != paNoError) {
        std::cerr << "[AudioEngine] Pa_StartStream error: " << Pa_GetErrorText(err) << std::endl;
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
        return false;
    }

    std::cout << "[AudioEngine] Stream active on [" << m_currentDeviceName
              << "] (Ch: " << m_currentChannels << ", SR: " << m_sampleRate
              << " Hz, Buffer: " << m_bufferSize << " frames)" << std::endl;

    return true;
}

void AudioEngine::stopStream() {
    if (m_stream) {
        Pa_StopStream(m_stream);
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
    }
    m_peakLevel.store(0.0f, std::memory_order_relaxed);
    m_rmsLevel.store(0.0f, std::memory_order_relaxed);
    m_pcmWritePos.store(0, std::memory_order_relaxed);
    m_pcmReadPos.store(0, std::memory_order_relaxed);
}

bool AudioEngine::isRunning() const {
    if (!m_stream) return false;
    return Pa_IsStreamActive(m_stream) == 1;
}

void AudioEngine::copyWaveform(float* outBuffer, size_t count) {
    std::lock_guard<std::mutex> lock(m_waveformMutex);
    size_t copyCount = std::min(count, WAVEFORM_SIZE);
    std::copy_n(m_waveformBuffer.begin(), copyCount, outBuffer);
}

size_t AudioEngine::consumeRawStereoPcm(float* outInterleavedStereo, size_t maxFrames) {
    if (!outInterleavedStereo || maxFrames == 0) return 0;

    const size_t writePos = m_pcmWritePos.load(std::memory_order_acquire);
    size_t readPos = m_pcmReadPos.load(std::memory_order_relaxed);
    if (writePos <= readPos) return 0;

    size_t avail = writePos - readPos;
    if (avail > maxFrames) {
        readPos = writePos - maxFrames;
        avail = maxFrames;
    }

    constexpr size_t kMask = PCM_RING_FRAMES - 1;
    const size_t firstIdx = readPos & kMask;
    const size_t firstPart = std::min(avail, PCM_RING_FRAMES - firstIdx);
    const size_t secondPart = avail - firstPart;

    std::copy_n(&m_pcmRingBuffer[firstIdx * 2], firstPart * 2, outInterleavedStereo);
    if (secondPart > 0) {
        std::copy_n(&m_pcmRingBuffer[0], secondPart * 2, outInterleavedStereo + firstPart * 2);
    }

    m_pcmReadPos.store(readPos + avail, std::memory_order_release);
    return avail;
}

void AudioEngine::setOnsetThreshold(double numStdDevs) {
    m_savedOnsetThreshold = numStdDevs;
    if (m_btt) {
        btt_set_onset_threshold(m_btt, numStdDevs);
    }
}

double AudioEngine::getOnsetThreshold() const {
    return m_btt ? btt_get_onset_threshold(m_btt) : m_savedOnsetThreshold;
}

void AudioEngine::setOnsetThresholdMin(double minVal) {
    m_savedOnsetThresholdMin = minVal;
    if (m_btt) {
        btt_set_onset_threshold_min(m_btt, minVal);
    }
}

double AudioEngine::getOnsetThresholdMin() const {
    return m_btt ? btt_get_onset_threshold_min(m_btt) : m_savedOnsetThresholdMin;
}

void AudioEngine::setNoiseCancellationThreshold(double dB) {
    m_savedNoiseCancellation = dB;
    if (m_btt) {
        btt_set_noise_cancellation_threshold(m_btt, dB);
    }
}

double AudioEngine::getNoiseCancellationThreshold() const {
    return m_btt ? btt_get_noise_cancellation_threshold(m_btt) : m_savedNoiseCancellation;
}

void AudioEngine::setTempoRange(double minBpm, double maxBpm) {
    m_savedMinTempo = minBpm;
    m_savedMaxTempo = maxBpm;
    if (m_btt) {
        btt_set_min_tempo(m_btt, minBpm);
        btt_set_max_tempo(m_btt, maxBpm);
    }
}

void AudioEngine::getTempoRange(double& minBpm, double& maxBpm) const {
    if (m_btt) {
        minBpm = btt_get_min_tempo(m_btt);
        maxBpm = btt_get_max_tempo(m_btt);
    } else {
        minBpm = m_savedMinTempo;
        maxBpm = m_savedMaxTempo;
    }
}

void AudioEngine::resetBeatTracker() {
    m_beatTriggered.store(false, std::memory_order_relaxed);
    m_beatCount.store(0, std::memory_order_relaxed);
    m_rawBpm.store(0.0f, std::memory_order_relaxed);
    m_currentBpm.store(0.0f, std::memory_order_relaxed);
    m_tempoCertainty.store(0.0f, std::memory_order_relaxed);
    m_beatStateResetPending.store(true, std::memory_order_relaxed);

    if (isRunning()) {
        // Defer btt_clear() to the PortAudio callback thread so it never races with btt_process().
        m_bttResetPending.store(true, std::memory_order_release);
    } else if (m_btt) {
        m_bttResetPending.store(false, std::memory_order_relaxed);
        btt_clear(m_btt);
    }
}

void AudioEngine::onOnsetDetected(void* self, unsigned long long sample_time) {
    auto* engine = static_cast<AudioEngine*>(self);
    engine->m_onsetTriggered.store(true, std::memory_order_relaxed);
    engine->m_onsetCount.fetch_add(1, std::memory_order_relaxed);
}

void AudioEngine::onBeatDetected(void* self, unsigned long long sample_time) {
    (void)sample_time;
    auto* engine = static_cast<AudioEngine*>(self);
    double rawBpm = engine->m_btt ? btt_get_tempo_bpm(engine->m_btt) : 0.0;
    int autoDiv = 1;
    while (rawBpm > 0.0 && (rawBpm / static_cast<double>(autoDiv)) > static_cast<double>(kMaxSyncedBpm)) {
        autoDiv *= 2;
    }

    const bool doubleTime = engine->m_doubleTime.load(std::memory_order_relaxed);
    const int beatSkipDivisor = doubleTime ? std::max(1, autoDiv / 2) : autoDiv;
    if (beatSkipDivisor > 1) {
        engine->m_beatSubCycle = (engine->m_beatSubCycle + 1) % beatSkipDivisor;
        if (engine->m_beatSubCycle != 0) {
            return;
        }
    } else {
        engine->m_beatSubCycle = 0;
    }

    engine->m_samplesSinceBeat = 0;
    engine->m_midBeatPending = (doubleTime && autoDiv == 1 && rawBpm > 0.0);

    engine->m_beatTriggered.store(true, std::memory_order_relaxed);
    engine->m_beatCount.fetch_add(1, std::memory_order_relaxed);
}

int AudioEngine::paAudioCallback(const void* inputBuffer, void* outputBuffer,
                                 unsigned long framesPerBuffer,
                                 const PaStreamCallbackTimeInfo* timeInfo,
                                 PaStreamCallbackFlags statusFlags,
                                 void* userData) {
    (void)outputBuffer;
    (void)timeInfo;
    (void)statusFlags;

    auto* engine = static_cast<AudioEngine*>(userData);
    if (!inputBuffer) return paContinue;

    const float* in = static_cast<const float*>(inputBuffer);
    engine->processAudioBlock(in, framesPerBuffer, engine->m_currentChannels);

    return paContinue;
}

void AudioEngine::processAudioBlock(const float* input, unsigned long frames, int channels) {
    if (frames == 0 || channels <= 0) return;

    // Push raw, unfiltered full-spectrum stereo PCM into SPSC ring buffer for ProjectM FFT
    {
        const size_t readPos = m_pcmReadPos.load(std::memory_order_acquire);
        const size_t writePos = m_pcmWritePos.load(std::memory_order_relaxed);
        const size_t avail = (writePos >= readPos) ? (writePos - readPos) : 0;
        const size_t freeFrames = (avail < PCM_RING_FRAMES) ? (PCM_RING_FRAMES - avail) : 0;
        const size_t toWrite = std::min(static_cast<size_t>(frames), freeFrames);
        constexpr size_t kMask = PCM_RING_FRAMES - 1;
        for (size_t i = 0; i < toWrite; ++i) {
            const size_t dst = ((writePos + i) & kMask) * 2;
            const float left = input[i * static_cast<size_t>(channels)];
            const float right = (channels >= 2) ? input[i * static_cast<size_t>(channels) + 1] : left;
            m_pcmRingBuffer[dst] = left;
            m_pcmRingBuffer[dst + 1] = right;
        }
        if (toWrite > 0) {
            m_pcmWritePos.store(writePos + toWrite, std::memory_order_release);
        }
    }

    static thread_local std::vector<float> monoBuffer;
    monoBuffer.resize(frames);

    for (unsigned long i = 0; i < frames; ++i) {
        float sample = 0.0f;
        for (int ch = 0; ch < channels; ++ch) {
            sample += input[i * channels + ch];
        }
        sample /= static_cast<float>(channels);
        monoBuffer[i] = sample;
    }

    // Update filter parameters or clear delay state if re-enabled
    if (m_filterDirty.exchange(false, std::memory_order_relaxed)) {
        m_filter.setLowPass(
            m_filterCutoff.load(std::memory_order_relaxed),
            static_cast<float>(m_sampleRate),
            m_filterQ.load(std::memory_order_relaxed),
            m_filterSteep.load(std::memory_order_relaxed)
        );
    }
    if (m_filterResetPending.exchange(false, std::memory_order_relaxed)) {
        m_filter.reset();
    }

    // Apply pre-filter to isolate lower frequencies before detection
    if (m_filterEnabled.load(std::memory_order_relaxed)) {
        m_filter.process(monoBuffer.data(), frames);
    }

    // Calculate level metrics on the signal being analyzed
    float peak = 0.0f;
    float sumSquares = 0.0f;
    for (unsigned long i = 0; i < frames; ++i) {
        float sample = monoBuffer[i];
        float absVal = std::fabs(sample);
        if (absVal > peak) peak = absVal;
        sumSquares += sample * sample;
    }

    float rms = std::sqrt(sumSquares / static_cast<float>(frames));

    // Update level meters
    m_peakLevel.store(peak, std::memory_order_relaxed);
    m_rmsLevel.store(rms, std::memory_order_relaxed);

    // Update waveform snapshot buffer
    {
        std::lock_guard<std::mutex> lock(m_waveformMutex);
        size_t toCopy = std::min(static_cast<size_t>(frames), WAVEFORM_SIZE);
        if (toCopy < WAVEFORM_SIZE) {
            std::copy(m_waveformBuffer.begin() + toCopy, m_waveformBuffer.end(), m_waveformBuffer.begin());
            std::copy(monoBuffer.begin(), monoBuffer.begin() + toCopy, m_waveformBuffer.end() - toCopy);
        } else {
            std::copy(monoBuffer.begin(), monoBuffer.begin() + WAVEFORM_SIZE, m_waveformBuffer.begin());
        }
    }

    // Clear BTT and sub-beat timing state on audio thread when beat tracker resets
    if (m_bttResetPending.exchange(false, std::memory_order_acquire)) {
        if (m_btt) {
            btt_clear(m_btt);
        }
        m_beatTriggered.store(false, std::memory_order_relaxed);
        m_beatCount.store(0, std::memory_order_relaxed);
        m_rawBpm.store(0.0f, std::memory_order_relaxed);
        m_currentBpm.store(0.0f, std::memory_order_relaxed);
        m_tempoCertainty.store(0.0f, std::memory_order_relaxed);
    }
    if (m_beatStateResetPending.exchange(false, std::memory_order_relaxed)) {
        m_beatSubCycle = 0;
        m_samplesSinceBeat = 0;
        m_midBeatPending = false;
    }

    // Process through BTT beat and onset tracker
    if (m_btt) {
        btt_process(m_btt, monoBuffer.data(), static_cast<int>(frames));

        float rawBpm = static_cast<float>(btt_get_tempo_bpm(m_btt));
        bool doubleTime = m_doubleTime.load(std::memory_order_relaxed);
        float syncedBpm = ApplySyncedBpmConstraints(rawBpm, doubleTime);
        double certainty = btt_get_tempo_certainty(m_btt);

        if (m_midBeatPending && rawBpm > 0.0f && rawBpm <= kMaxSyncedBpm) {
            unsigned long long halfPeriodSamples =
                static_cast<unsigned long long>((30.0 / static_cast<double>(rawBpm)) * m_sampleRate);
            m_samplesSinceBeat += frames;
            if (m_samplesSinceBeat >= halfPeriodSamples) {
                m_midBeatPending = false;
                if (doubleTime) {
                    m_beatTriggered.store(true, std::memory_order_relaxed);
                    m_beatCount.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }

        m_rawBpm.store(rawBpm, std::memory_order_relaxed);
        m_currentBpm.store(syncedBpm, std::memory_order_relaxed);
        m_tempoCertainty.store(static_cast<float>(certainty), std::memory_order_relaxed);
    }
}
