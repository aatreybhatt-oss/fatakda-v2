#pragma once

#include "GLHeaders.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct MediaOverlayParams {
    float baseScale = 0.50f;     // Centered base fraction of canvas fit size
    float opacity = 1.0f;        // [0.0, 1.0] alpha opacity
    int lfoAxis = 2;             // 0: Off, 1: X Axis, 2: Y Axis (Default), 3: Both X & Y
    float lfoMoveAmount = 0.0f;  // Symmetric LFO travel distance in normalized screen units
    float bounceDepth = 0.35f;   // Transient AD Envelope zoom bounce multiplier
    float rmsZoomFactor = 0.30f; // Scales smoothed RMS * audioRmsMod to media size
    float rmsSmoothing = 0.65f;  // [0.0, 1.0] dual-stage RMS smoothing for jitter-free zoom
    int autoCycleMode = 2;       // 0: Manual, 1: 1 Bar, 2: 2 Bars, 3: 4 Bars, 4: 5s, 5: 10s
    bool shuffle = false;
};

class MediaLayer {
public:
    MediaLayer();
    ~MediaLayer();

    MediaLayer(const MediaLayer&) = delete;
    MediaLayer& operator=(const MediaLayer&) = delete;

    // Must be called with the target OpenGL context active
    bool init();
    void cleanup();

    // Accepts dropped files and/or folders; populates playlist and loads first valid item
    bool loadPaths(const std::vector<std::string>& droppedPaths);
    void clear();

    void nextItem(bool allowShuffle = true);
    void prevItem();
    void resetCycleCounters();

    // Advances animated GIFs / video frame textures and playlist auto-cycling synced to masterBeatCount
    void update(float dt,
                bool beatTriggered,
                uint64_t masterBeatCount,
                const MediaOverlayParams& params,
                int beatsPerBar = 4,
                bool musicalClockActive = false);

    // Draws centered media over the visualizer canvas with OpenGL alpha blending
    void render(int canvasWidth,
                int canvasHeight,
                float effectiveScale,
                float offsetX,
                float offsetY,
                float opacity);

    bool hasMedia() const;
    int getItemCount() const;
    int getCurrentIndex() const;
    int getBeatCounter() const;
    std::string getCurrentFileName() const;
    const std::vector<std::string>& getSourcePaths() const;
    bool isCurrentVideo() const;
    std::string getStatusText() const;
    int getMediaWidth() const;
    int getMediaHeight() const;

    // Extracted two-tone colors (Main + Contrasting color) for the currently loaded media
    bool hasExtractedPalette() const;
    uint64_t getPaletteGeneration() const;
    void copyExtractedColors(float outMainRgb[3], float outContrastRgb[3]) const;

    static bool isImageExtension(const std::string& extLower);
    static bool isVideoExtension(const std::string& extLower);
    static bool isSupportedMediaFile(const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
