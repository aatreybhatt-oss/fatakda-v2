#pragma once

#include "GLHeaders.h"
#include <cstdint>
#include <memory>
#include <string>

// Platform-specific native window monitor & system integration
// (macOS implementation in WindowUtils.mm; Windows implementation swaps in here).
class WindowMonitor {
public:
    WindowMonitor();
    ~WindowMonitor();

    WindowMonitor(const WindowMonitor&) = delete;
    WindowMonitor& operator=(const WindowMonitor&) = delete;

    void attach(GLFWwindow* visualWindow);
    void detach();

    bool isVisualInFullscreenTransition() const;
    bool consumeNeedsContextUpdate();

    static bool initGLContext();
    static void updateOpenGLContext(GLFWwindow* window);
    static void disableFullscreen(GLFWwindow* window);
    static bool isWindowOccluded(GLFWwindow* window);
    static float backingScaleFactor(GLFWwindow* window);
    static std::string resolveFontPath(const char* fileName);
    static std::string pickFolderDialog(const std::string& initialDir = "");
    static void revealFileInFinder(const std::string& path);
    static bool createWordmarkTexture(const std::string& utf8Text,
                                      const std::string& fontPath,
                                      float pointSize,
                                      float scaleFactor,
                                      uint8_t r,
                                      uint8_t g,
                                      uint8_t b,
                                      GLuint& outTex,
                                      int& outLogicalW,
                                      int& outLogicalH);
    static bool saveCurrentFramebufferPng(const std::string& pngPath, int fbW, int fbH);

private:
    friend struct CocoaWindowMonitorTestAccess;
    void attachToObject(void* nsObject, bool enableActivity);

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

using CocoaWindowMonitor = WindowMonitor;
