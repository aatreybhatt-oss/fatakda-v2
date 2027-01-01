#pragma once

#include "MediaRecorder.h"
#include "PlatformPaths.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace MediaRecorderCommon {

inline const char* const* resolutionLabels() {
    static const std::array<const char*, RecordingParams::kResolutionModeCount> kLabels = {{
        "Match Visualizer",
        "1280 x 720 (720p)",
        "1920 x 1080 (1080p)",
        "2560 x 1440 (1440p)",
        "1440 x 1080 (4:3)"
    }};
    return kLabels.data();
}

inline const char* const* fpsLabels() {
    static const std::array<const char*, RecordingParams::kFpsModeCount> kLabels = {{
        "30 fps",
        "60 fps"
    }};
    return kLabels.data();
}

inline const char* const* qualityLabels() {
    static const std::array<const char*, RecordingParams::kQualityModeCount> kLabels = {{
        "Standard (12 Mbps)",
        "High (25 Mbps)",
        "Master (45 Mbps)"
    }};
    return kLabels.data();
}

inline int targetFpsForMode(int fpsMode) {
    return (fpsMode == 0) ? 30 : 60;
}

inline int bitrateForQuality(int qualityMode) {
    switch (qualityMode) {
        case 0: return 12000000;
        case 2: return 45000000;
        case 1:
        default: return 25000000;
    }
}

inline void resolveRecordingSize(int mode,
                                 int windowFbW,
                                 int windowFbH,
                                 int fallbackW,
                                 int fallbackH,
                                 int& outW,
                                 int& outH) {
    switch (mode) {
        case 1: outW = 1280; outH = 720; break;
        case 2: outW = 1920; outH = 1080; break;
        case 3: outW = 2560; outH = 1440; break;
        case 4: outW = 1440; outH = 1080; break;
        case 0:
        default:
            if (windowFbW > 0 && windowFbH > 0) {
                outW = windowFbW;
                outH = windowFbH;
            } else if (fallbackW > 0 && fallbackH > 0) {
                outW = fallbackW;
                outH = fallbackH;
            } else {
                outW = 1920;
                outH = 1080;
            }
            break;
    }
    // H.264 YUV420 requires even dimensions
    outW = std::max(64, outW & ~1);
    outH = std::max(64, outH & ~1);
}

inline std::string sanitizeFilePrefix(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
            ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.' || out.front() == '\t')) {
        out.erase(out.begin());
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.' || out.back() == '\t')) {
        out.pop_back();
    }
    if (out.empty()) out = "Fatakda";
    if (out.size() > 64) out.resize(64);
    return out;
}

inline std::string buildUniqueOutputPath(const std::string& directory,
                                         const std::string& prefix,
                                         std::string& outError) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dirPath = PlatformPaths::pathFromUtf8(directory);
    fs::create_directories(dirPath, ec);
    if (ec) {
        outError = "Failed to create output folder: " + ec.message();
        return "";
    }

    const std::string cleanPrefix = sanitizeFilePrefix(prefix);
    const std::time_t nowT = std::time(nullptr);
    std::tm localTm{};
#ifdef _WIN32
    localtime_s(&localTm, &nowT);
#else
    localtime_r(&nowT, &localTm);
#endif
    char timeBuf[32];
    std::snprintf(timeBuf, sizeof(timeBuf), "%04d-%02d-%02d_%02d-%02d-%02d",
                  localTm.tm_year + 1900, localTm.tm_mon + 1, localTm.tm_mday,
                  localTm.tm_hour, localTm.tm_min, localTm.tm_sec);

    fs::path candidate = dirPath / PlatformPaths::pathFromUtf8(cleanPrefix + "_" + timeBuf + ".mp4");
    for (int suffix = 2; fs::exists(candidate, ec) && suffix < 1000; ++suffix) {
        candidate = dirPath / PlatformPaths::pathFromUtf8(cleanPrefix + "_" + timeBuf + "_" + std::to_string(suffix) + ".mp4");
    }
    return PlatformPaths::pathToUtf8(candidate);
}

inline int chooseAacSampleRate(double inputSampleRate) {
    if (!std::isfinite(inputSampleRate) || inputSampleRate <= 0.0) {
        return 48000;
    }
    if (std::fabs(inputSampleRate - 44100.0) < 100.0 ||
        std::fabs(inputSampleRate - 88200.0) < 200.0) {
        return 44100;
    }
    return 48000;
}

// Resamples interleaved stereo float PCM into target AAC sample rate (44.1k or 48k).
inline void resampleStereoLinear(const float* inInterleaved,
                                 size_t inFrames,
                                 double inRate,
                                 int outRate,
                                 double& inOutPhase,
                                 std::vector<float>& outInterleaved) {
    outInterleaved.clear();
    if (!inInterleaved || inFrames == 0) return;

    if (std::fabs(inRate - static_cast<double>(outRate)) < 1.0) {
        outInterleaved.assign(inInterleaved, inInterleaved + inFrames * 2);
        return;
    }

    const double step = inRate / static_cast<double>(outRate);
    double pos = inOutPhase;
    const size_t estFrames = static_cast<size_t>(std::ceil(static_cast<double>(inFrames) / step)) + 4;
    outInterleaved.reserve(estFrames * 2);

    while (pos < static_cast<double>(inFrames)) {
        const size_t i0 = static_cast<size_t>(pos);
        const size_t i1 = std::min(i0 + 1, inFrames - 1);
        const float frac = static_cast<float>(pos - static_cast<double>(i0));
        const float l = inInterleaved[i0 * 2] + (inInterleaved[i1 * 2] - inInterleaved[i0 * 2]) * frac;
        const float r = inInterleaved[i0 * 2 + 1] + (inInterleaved[i1 * 2 + 1] - inInterleaved[i0 * 2 + 1]) * frac;
        outInterleaved.push_back(std::clamp(l, -1.0f, 1.0f));
        outInterleaved.push_back(std::clamp(r, -1.0f, 1.0f));
        pos += step;
    }
    inOutPhase = pos - static_cast<double>(inFrames);
}

} // namespace MediaRecorderCommon
