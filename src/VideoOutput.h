#pragma once

#include "GLHeaders.h"

#include <memory>
#include <string>

struct VideoOutputParams {
    bool enabled = false;
    int resolutionMode = 0; // Index into VideoOutput::resolutionLabels()
    std::string serverName = "Fatakda v2";
};

// Cross-platform GPU texture sharing output (Syphon on macOS, Spout2 on Windows).
class VideoOutput {
public:
    static constexpr int kResolutionModeCount = 5;

    static const char* const* resolutionLabels();
    static const char* backendName();
    static bool supportsClientTracking();

    VideoOutput();
    ~VideoOutput();

    VideoOutput(const VideoOutput&) = delete;
    VideoOutput& operator=(const VideoOutput&) = delete;

    bool init();
    void cleanup();

    // Ensures server state matches params and binds an offscreen RGBA8 capture FBO (width x height).
    // Returns false if output is disabled or initialization failed.
    bool beginCapture(int width, int height, const VideoOutputParams& params);

    // Flushes OpenGL writes, publishes the captured frame texture,
    // and optionally blits (aspect-preserved) to targetDrawFbo.
    void endCaptureAndPublish(GLuint targetDrawFbo, int targetW, int targetH, bool blitToTarget);

    // Stops and retires the server/sender if currently active.
    void stopServer();

    bool isActive() const;
    bool hasClients() const;
    int captureWidth() const;
    int captureHeight() const;
    std::string activeServerName() const;

    static void resolveCaptureSize(int mode,
                                   int windowFbW,
                                   int windowFbH,
                                   int fallbackW,
                                   int fallbackH,
                                   int& outW,
                                   int& outH);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

using SyphonParams = VideoOutputParams;
using SyphonOutput = VideoOutput;
