#pragma once

#include "GLHeaders.h"

#include <cstdint>
#include <memory>
#include <string>

class AudioEngine;

struct RecordingParams {
    static constexpr int kResolutionModeCount = 5;
    static constexpr int kFpsModeCount = 2;
    static constexpr int kQualityModeCount = 3;

    int resolutionMode = 0;   // 0: Match Visualizer, 1: 720p, 2: 1080p, 3: 1440p, 4: 4:3 (1440x1080)
    int fpsMode = 1;          // 0: 30 fps, 1: 60 fps
    int qualityMode = 1;      // 0: Standard (12 Mbps), 1: High (25 Mbps), 2: Master (45 Mbps)
    bool recordAudio = true;  // Full-spectrum live audio input (AAC)
    std::string outputDir;    // Empty = default Movies/Videos folder
    std::string filePrefix = "Fatakda";
};

struct RecordingStats {
    bool isRecording = false;
    bool isFinalizing = false;
    double elapsedSeconds = 0.0;
    uint64_t writtenFrames = 0;
    uint64_t droppedFrames = 0;
    uint64_t fileBytes = 0;
    int width = 0;
    int height = 0;
    int targetFps = 60;
    bool audioActive = false;
    std::string currentFilePath;
    std::string lastCompletedPath;
    std::string lastError;
};

// Cross-platform hardware-accelerated MP4 (H.264 + AAC) recorder
// (macOS AVAssetWriter in MediaRecorder.mm; Windows IMFSinkWriter in MediaRecorderWin.cpp).
class MediaRecorder {
public:
    static const char* const* resolutionLabels();
    static const char* const* fpsLabels();
    static const char* const* qualityLabels();
    static int targetFpsForMode(int fpsMode);
    static int bitrateForQuality(int qualityMode);
    static void resolveRecordingSize(int mode,
                                     int windowFbW,
                                     int windowFbH,
                                     int fallbackW,
                                     int fallbackH,
                                     int& outW,
                                     int& outH);

    MediaRecorder();
    ~MediaRecorder();

    MediaRecorder(const MediaRecorder&) = delete;
    MediaRecorder& operator=(const MediaRecorder&) = delete;

    // Must be called with visualWindow's OpenGL context active.
    bool init();
    void cleanup();

    bool start(const RecordingParams& params,
               int width,
               int height,
               AudioEngine& audioEngine);
    bool stop(AudioEngine& audioEngine);

    bool isRecording() const;
    int captureWidth() const;
    int captureHeight() const;
    RecordingStats stats() const;

    // Offscreen capture target when visualizer window is closed or resized differently from recording resolution.
    bool beginOffscreenRender(int& outW, int& outH);
    void endOffscreenRenderAndCapture(GLuint targetDrawFbo,
                                      int targetW,
                                      int targetH,
                                      bool blitToTarget,
                                      double nowSteadySec);

    // Captures an already-rendered framebuffer (e.g., FBO 0 or Syphon FBO) at recording resolution.
    void captureFromFramebuffer(GLint srcFbo, int srcW, int srcH, double nowSteadySec);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
