#pragma once

#include "GLHeaders.h"

#include "TempoUtils.h"
#include "VisualRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

enum class MilkAutoCycleAction {
    None = 0,
    SoftCut,
    HardCut
};

// Beat-synced auto-cycle scheduler for MilkDrop presets.
// Soft cut duration is hard-linked to a 1/8th note at the active synced BPM,
// and soft transitions are triggered one 1/8th note before the cycle downbeat so
// the crossfade finishes right as the new cycle starts.
class MilkBeatCycleScheduler {
public:
    static float eighthNoteSeconds(float syncedBpm, bool doubleTimeFallback = false) {
        const float effectiveBpm = ResolveModulationBpm(syncedBpm, doubleTimeFallback);
        const float beatSec = 60.0f / effectiveBpm;
        const float sec = 0.5f * beatSec; // 1/8th note = half a beat
        return std::clamp(sec, 0.02f, std::min(2.0f, 0.55f * beatSec));
    }

    void reset() {
        m_lastSwitchMasterBeat = -1;
        disarmPending();
    }

    void disarmPending() {
        m_preSwitchArmed = false;
        m_preSwitchTargetBeat = -1;
        m_preSwitchElapsedSec = 0.0;
    }

    float syncTempo(float syncedBpm, bool doubleTimeFallback) {
        m_activeSoftCutDuration = eighthNoteSeconds(syncedBpm, doubleTimeFallback);
        return m_activeSoftCutDuration;
    }

    float activeSoftCutSeconds() const { return m_activeSoftCutDuration; }
    bool isPreSwitchArmed() const { return m_preSwitchArmed; }

    MilkAutoCycleAction step(float dt,
                             bool beatTriggered,
                             int masterBeatCount,
                             float syncedBpm,
                             bool doubleTimeFallback,
                             bool enabled,
                             int intervalBeats,
                             bool hardCut,
                             bool hasPresets) {
        const float effectiveBpm = ResolveModulationBpm(syncedBpm, doubleTimeFallback);
        m_activeSoftCutDuration = eighthNoteSeconds(syncedBpm, doubleTimeFallback);

        if (masterBeatCount < m_lastSwitchMasterBeat ||
            (m_preSwitchArmed && (masterBeatCount + 1) < m_preSwitchTargetBeat)) {
            reset();
        }

        if (!enabled || intervalBeats <= 0 || !hasPresets) {
            disarmPending();
            return MilkAutoCycleAction::None;
        }

        if (hardCut) {
            disarmPending();
            if (beatTriggered && masterBeatCount > 0 &&
                (masterBeatCount % intervalBeats) == 0 &&
                masterBeatCount != m_lastSwitchMasterBeat) {
                m_lastSwitchMasterBeat = masterBeatCount;
                return MilkAutoCycleAction::HardCut;
            }
            return MilkAutoCycleAction::None;
        }

        if (beatTriggered && masterBeatCount > 0) {
            const bool isDownbeat = ((masterBeatCount % intervalBeats) == 0);
            const bool isPreBeat = (((masterBeatCount + 1) % intervalBeats) == 0);

            if (isDownbeat) {
                disarmPending();
                if (masterBeatCount > m_lastSwitchMasterBeat) {
                    m_lastSwitchMasterBeat = masterBeatCount;
                    if (isPreBeat) {
                        m_preSwitchArmed = true;
                        m_preSwitchTargetBeat = masterBeatCount + 1;
                        m_preSwitchElapsedSec = 0.0;
                    }
                    return MilkAutoCycleAction::SoftCut;
                }
            }

            if (isPreBeat && (masterBeatCount + 1) > m_lastSwitchMasterBeat) {
                m_preSwitchArmed = true;
                m_preSwitchTargetBeat = masterBeatCount + 1;
                m_preSwitchElapsedSec = 0.0;
            } else if (!isDownbeat) {
                disarmPending();
            }
            return MilkAutoCycleAction::None;
        }

        if (m_preSwitchArmed && dt > 0.0f) {
            m_preSwitchElapsedSec += static_cast<double>(dt);
            const double beatPeriodSec = 60.0 / static_cast<double>(effectiveBpm);
            const double leadTriggerAfterSec = std::max(0.0, beatPeriodSec - static_cast<double>(m_activeSoftCutDuration));
            const double halfFrameTolerance = std::min(0.010, 0.5 * static_cast<double>(dt));
            if (m_preSwitchElapsedSec + halfFrameTolerance >= leadTriggerAfterSec) {
                m_lastSwitchMasterBeat = m_preSwitchTargetBeat;
                disarmPending();
                return MilkAutoCycleAction::SoftCut;
            }
        }

        return MilkAutoCycleAction::None;
    }

private:
    int m_lastSwitchMasterBeat = -1;
    bool m_preSwitchArmed = false;
    int m_preSwitchTargetBeat = -1;
    double m_preSwitchElapsedSec = 0.0;
    float m_activeSoftCutDuration = 0.25f;
};

struct MilkdropParams {
    bool  enabled         = false;
    int   layerOrder      = 0;     // 0: BFG -> MilkDrop -> Media
                                   // 1: BFG -> Media -> MilkDrop
                                   // 2: MilkDrop -> BFG -> Media
                                   // 3: MilkDrop -> Media -> BFG
    int   blendMode       = 0;     // 0: Crossfade, 1: Add, 2: Screen, 3: Multiply,
                                   // 4: Overlay, 5: Soft Light, 6: Difference,
                                   // 7: Exclusion, 8: Darken (Min), 9: Lighten (Max),
                                   // 10: Luma Key
    float opacity         = 0.65f; // 0.0 .. 1.0 crossfade / blend mix
    bool  tintTwoTonr     = false; // Optional vz.2tonr tint on MilkDrop output
    bool  shuffle         = true;
    bool  hardCut         = false; // false: Soft Cut, true: Hard Cut
    int   autoCycleMode   = 2;     // 0: Manual, 1: 1 Bar, 2: 2 Bars, 3: 4 Bars, 4: 8 Bars, 5: 16 Bars
    float beatSensitivity = 1.0f;  // 0.1 .. 2.0
    float softCutDuration = 0.25f; // Legacy field retained for .preset compatibility; runtime uses tempo-linked 1/8th note
};

class ProjectMLayer {
public:
    static constexpr int kBlendModeCount = 11;
    static const char* const* blendModeNames();

    ProjectMLayer();
    ~ProjectMLayer();

    // Must be called with an active OpenGL 3.2+ Core context (e.g. visualWindow).
    bool init();
    void cleanup();
    bool isInitialized() const { return m_pm != nullptr; }

    // Feeds raw, unfiltered full-spectrum interleaved stereo float PCM [-1, 1].
    void feedAudio(const float* interleavedStereo, size_t frameCount);

    // Keeps projectM soft cut duration hard-linked to a 1/8th note at the active tempo.
    void syncTempoSoftCut(float syncedBpm, bool doubleTimeFallback);
    float activeSoftCutSeconds() const { return m_cycleScheduler.activeSoftCutSeconds(); }
    bool isPreSwitchArmed() const { return m_cycleScheduler.isPreSwitchArmed(); }

    // Syncs beat/transition parameters and drives beat-synced preset cycling (pre-downbeat for soft cuts).
    void update(float dt,
                bool beatTriggered,
                int masterBeatCount,
                float syncedBpm,
                bool doubleTimeFallback,
                const MilkdropParams& params,
                int beatsPerBar = 4);
    void resetCycleCounters() { m_cycleScheduler.reset(); }

    // Renders the active projectM preset into m_milkFbo (aspect-preserved, capped to 1920x1080).
    void renderToBuffer(int canvasW, int canvasH);

    // Composites m_milkTex onto the currently bound draw framebuffer with crossfade alpha
    // and optional vz.2tonr luminance tinting.
    void composite(int canvasW, int canvasH, const MilkdropParams& params,
                   const TwoTonrParams& twoTonr, float flash, float alpha);

    // Allocates/resizes an offscreen RGBA8 target (slot 0 = background, slot 1 = foreground)
    // for shader-based MilkDrop blend modes without reading back FBO 0.
    bool prepareAuxTarget(int slot, int width, int height, GLuint& outFbo, GLuint& outTex);

    // Composites using the configured MilkdropParams::blendMode against bgTex (and optional
    // upper fgTex when layerOrder places BFG above MilkDrop) onto the bound draw framebuffer.
    void compositeBlended(int canvasW, int canvasH, const MilkdropParams& params,
                          const TwoTonrParams& twoTonr, float flash, float alpha,
                          GLuint bgTex, GLuint fgTex = 0);

    // Folder & preset loading (call from the GL context thread).
    bool loadFolder(const std::string& folderPath, bool loadFirst = true, bool hardCut = true);
    bool loadFolderAndPreset(const std::string& folderPath, const std::string& presetPath, bool hardCut = true);
    bool loadPresetFile(const std::string& presetPath, bool hardCut = true);
    bool nextPreset(bool shuffle, bool hardCut);
    bool prevPreset(bool hardCut);
    void clearFolder();

    // Opens a native folder picker dialog; returns empty string if cancelled.
    std::string pickFolderDialog() const;

    const std::string& folderPath() const { return m_folderPath; }
    const std::string& activePresetPath() const { return m_activePresetPath; }
    const std::string& activePresetName() const { return m_activePresetName; }
    int presetCount() const { return static_cast<int>(m_presetPaths.size()); }
    int currentIndex() const { return m_currentIndex; }
    bool hasFolder() const { return !m_folderPath.empty(); }

    static int autoCycleBeatsForMode(int mode, int beatsPerBar = 4) {
        const int bpb = std::max(1, beatsPerBar);
        switch (mode) {
            case 1: return 1 * bpb;
            case 2: return 2 * bpb;
            case 3: return 4 * bpb;
            case 4: return 8 * bpb;
            case 5: return 16 * bpb;
            default: return 0; // Manual
        }
    }

private:
    struct AuxTarget {
        GLuint fbo = 0;
        GLuint tex = 0;
        int width = 0;
        int height = 0;
    };

    bool createShaderProgram();
    static bool ensureFboTexture(GLuint& fbo, GLuint& tex, int& curW, int& curH, int width, int height);
    bool ensureRenderFbo(int width, int height);
    void renderCompositePass(int canvasW, int canvasH, const MilkdropParams& params,
                             const TwoTonrParams& twoTonr, float flash, float alpha,
                             GLuint bgTex, GLuint fgTex);
    bool loadPresetAtIndex(int index, bool hardCut);
    bool nextPresetInternal(bool shuffle, bool hardCut);
    void updateTextureSearchPaths(const std::string& presetPath);
    static GLuint compileShader(GLenum type, const char* source);

    void* m_pm = nullptr; // Opaque projectm_handle

    GLuint m_milkFbo = 0;
    GLuint m_milkTex = 0;
    int m_fboWidth = 0;
    int m_fboHeight = 0;
    AuxTarget m_auxTargets[2];

    GLuint m_program = 0;
    GLuint m_vao = 0;
    GLuint m_vbo = 0;

    GLint m_uMilkTexLoc = -1;
    GLint m_uBgTexLoc = -1;
    GLint m_uFgTexLoc = -1;
    GLint m_uHasBgTexLoc = -1;
    GLint m_uHasFgTexLoc = -1;
    GLint m_uBlendModeLoc = -1;
    GLint m_uAlphaLoc = -1;
    GLint m_uTintEnabledLoc = -1;
    GLint m_uColor1Loc = -1;
    GLint m_uColor2Loc = -1;
    GLint m_uMidpointLoc = -1;
    GLint m_uThresholdLoc = -1;
    GLint m_uInvertLoc = -1;
    GLint m_uFlashLoc = -1;

    std::string m_folderPath;
    std::string m_activePresetPath;
    std::string m_activePresetName;
    std::vector<std::string> m_presetPaths;
    std::vector<int> m_history;
    int m_currentIndex = -1;

    MilkBeatCycleScheduler m_cycleScheduler;
    float m_lastBeatSensitivity = -1.0f;
    float m_lastSoftCutDuration = -1.0f;

    std::mt19937 m_rng;
};
