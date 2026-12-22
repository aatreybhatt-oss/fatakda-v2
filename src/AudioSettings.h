#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "AudioEngine.h"
#include "PlatformPaths.h"

// Global audio input & onset detection settings stored independently of visual presets
struct GlobalAudioSettings {
    std::string deviceName;               // Empty = system default input device
    double sampleRate = 48000.0;
    unsigned long bufferSize = 512;
    bool filterEnabled = false;
    float filterCutoff = 180.0f;
    float onsetThreshold = 0.1f;
    float onsetThresholdMin = 5.0f;
    float noiseCancellation = -74.0f;
};

class AudioSettingsManager {
public:
    explicit AudioSettingsManager(std::string customPath = "")
        : m_path(customPath.empty() ? defaultSettingsPath() : std::move(customPath)) {}

    const std::string& getPath() const { return m_path; }

    static std::string defaultSettingsPath() {
        return PlatformPaths::appSupportSubpath("audio_input_onset.cfg", "audio_input_onset.cfg");
    }

    static GlobalAudioSettings clamped(GlobalAudioSettings s) {
        s.deviceName.erase(std::remove(s.deviceName.begin(), s.deviceName.end(), '\n'), s.deviceName.end());
        s.deviceName.erase(std::remove(s.deviceName.begin(), s.deviceName.end(), '\r'), s.deviceName.end());
        if (!std::isfinite(s.sampleRate) || s.sampleRate < 8000.0 || s.sampleRate > 384000.0) {
            s.sampleRate = 48000.0;
        }
        s.bufferSize = std::clamp<unsigned long>(s.bufferSize, 64ul, 4096ul);
        s.filterCutoff = std::clamp(s.filterCutoff, 40.0f, 800.0f);
        s.onsetThreshold = std::clamp(s.onsetThreshold, 0.01f, 1.5f);
        s.onsetThresholdMin = std::clamp(s.onsetThresholdMin, 0.1f, 20.0f);
        s.noiseCancellation = std::clamp(s.noiseCancellation, -90.0f, -30.0f);
        return s;
    }

    static int findDeviceIndex(const std::vector<AudioDeviceInfo>& devices, const std::string& preferredName) {
        if (!preferredName.empty()) {
            for (size_t i = 0; i < devices.size(); ++i) {
                if (devices[i].name == preferredName) {
                    return static_cast<int>(i);
                }
            }
        }
        for (size_t i = 0; i < devices.size(); ++i) {
            if (devices[i].isDefault) {
                return static_cast<int>(i);
            }
        }
        return devices.empty() ? -1 : 0;
    }

    static GlobalAudioSettings capture(const AudioEngine& audio) {
        GlobalAudioSettings s;
        if (audio.getCurrentDeviceId() >= 0) {
            s.deviceName = audio.getCurrentDeviceName();
        }
        s.sampleRate = audio.getSampleRate();
        s.bufferSize = audio.getBufferSize();
        s.filterEnabled = audio.isFilterEnabled();
        s.filterCutoff = audio.getFilterCutoff();
        s.onsetThreshold = static_cast<float>(audio.getOnsetThreshold());
        s.onsetThresholdMin = static_cast<float>(audio.getOnsetThresholdMin());
        s.noiseCancellation = static_cast<float>(audio.getNoiseCancellationThreshold());
        return clamped(s);
    }

    static void applyDetectionParams(const GlobalAudioSettings& raw,
                                     AudioEngine& audio,
                                     float& uiOnsetThreshold,
                                     float& uiOnsetThresholdMin,
                                     float& uiNoiseCancellation) {
        const GlobalAudioSettings s = clamped(raw);
        audio.setFilterEnabled(s.filterEnabled);
        audio.setFilterCutoff(s.filterCutoff);
        audio.setOnsetThreshold(static_cast<double>(s.onsetThreshold));
        audio.setOnsetThresholdMin(static_cast<double>(s.onsetThresholdMin));
        audio.setNoiseCancellationThreshold(static_cast<double>(s.noiseCancellation));

        uiOnsetThreshold = static_cast<float>(audio.getOnsetThreshold());
        uiOnsetThresholdMin = static_cast<float>(audio.getOnsetThresholdMin());
        uiNoiseCancellation = static_cast<float>(audio.getNoiseCancellationThreshold());
    }

    static bool writeToFile(const std::string& path, const GlobalAudioSettings& raw) {
        const GlobalAudioSettings s = clamped(raw);
        std::error_code ec;
        std::filesystem::path fsPath(path);
        if (fsPath.has_parent_path()) {
            std::filesystem::create_directories(fsPath.parent_path(), ec);
            if (ec) return false;
        }
        std::ofstream out(path, std::ios::trunc);
        if (!out.is_open()) return false;

        out << "# Fatakda v2 Global Audio Input & Onset Settings\n";
        out << std::setprecision(7);
        out << "input.deviceName=" << s.deviceName << "\n";
        out << "input.sampleRate=" << s.sampleRate << "\n";
        out << "input.bufferSize=" << s.bufferSize << "\n";
        out << "audio.filterEnabled=" << (s.filterEnabled ? 1 : 0) << "\n";
        out << "audio.filterCutoff=" << s.filterCutoff << "\n";
        out << "audio.onsetThreshold=" << s.onsetThreshold << "\n";
        out << "audio.onsetThresholdMin=" << s.onsetThresholdMin << "\n";
        out << "audio.noiseCancellation=" << s.noiseCancellation << "\n";
        return out.good();
    }

    static bool readFromFile(const std::string& path, GlobalAudioSettings& outSettings) {
        std::ifstream in(path);
        if (!in.is_open()) return false;

        std::unordered_map<std::string, std::string> kv;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line[start] == '#') continue;
            size_t eq = line.find('=', start);
            if (eq == std::string::npos) continue;
            std::string k = line.substr(start, eq - start);
            while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
            std::string v = line.substr(eq + 1);
            size_t vStart = v.find_first_not_of(" \t");
            v = (vStart == std::string::npos) ? "" : v.substr(vStart);
            kv[k] = v;
        }
        if (kv.empty()) return false;

        GlobalAudioSettings s;
        auto getFloat = [&](const char* key, float fallback) -> float {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            try {
                float v = std::stof(it->second);
                return std::isfinite(v) ? v : fallback;
            } catch (...) {
                return fallback;
            }
        };
        auto getDouble = [&](const char* key, double fallback) -> double {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            try {
                double v = std::stod(it->second);
                return std::isfinite(v) ? v : fallback;
            } catch (...) {
                return fallback;
            }
        };
        auto getULong = [&](const char* key, unsigned long fallback) -> unsigned long {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            try {
                return std::stoul(it->second);
            } catch (...) {
                return fallback;
            }
        };
        auto getBool = [&](const char* key, bool fallback) -> bool {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            if (it->second == "1" || it->second == "true") return true;
            if (it->second == "0" || it->second == "false") return false;
            try {
                return std::stoi(it->second) != 0;
            } catch (...) {
                return fallback;
            }
        };

        if (auto it = kv.find("input.deviceName"); it != kv.end()) {
            s.deviceName = it->second;
        }
        s.sampleRate = getDouble("input.sampleRate", s.sampleRate);
        s.bufferSize = getULong("input.bufferSize", s.bufferSize);
        s.filterEnabled = getBool("audio.filterEnabled", s.filterEnabled);
        s.filterCutoff = getFloat("audio.filterCutoff", s.filterCutoff);
        s.onsetThreshold = getFloat("audio.onsetThreshold", s.onsetThreshold);
        s.onsetThresholdMin = getFloat("audio.onsetThresholdMin", s.onsetThresholdMin);
        s.noiseCancellation = getFloat("audio.noiseCancellation", s.noiseCancellation);

        outSettings = clamped(s);
        return true;
    }

    GlobalAudioSettings load() const {
        GlobalAudioSettings s;
        readFromFile(m_path, s);
        return clamped(s);
    }

    void markDirty(double nowTime) {
        m_dirty = true;
        m_flushAt = nowTime + 0.35;
    }

    bool saveNow(const AudioEngine& audio) {
        m_dirty = false;
        return writeToFile(m_path, capture(audio));
    }

    void flushIfDue(double nowTime, const AudioEngine& audio) {
        if (m_dirty && nowTime >= m_flushAt) {
            saveNow(audio);
        }
    }

    void flushNow(const AudioEngine& audio) {
        if (m_dirty) {
            saveNow(audio);
        }
    }

private:
    std::string m_path;
    bool m_dirty = false;
    double m_flushAt = 0.0;
};
