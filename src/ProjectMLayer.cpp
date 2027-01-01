#include "ProjectMLayer.h"
#include "PlatformPaths.h"
#include "WindowUtils.h"

#include <projectM-4/projectM.h>
#include <projectM-4/render_opengl.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kMaxMilkRenderWidth  = 1920;
constexpr int kMaxMilkRenderHeight = 1080;

const char* kMilkCompositeVertexShader = R"(
#version 150
in vec2 inPos;
out vec2 vUV;

void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    vUV = inPos * 0.5 + 0.5;
}
)";

const char* kMilkCompositeFragmentShader = R"(
#version 150
in vec2 vUV;
out vec4 fragColor;

uniform sampler2D uMilkTex;
uniform sampler2D uBgTex;
uniform sampler2D uFgTex;
uniform int uHasBgTex;
uniform int uHasFgTex;
uniform int uBlendMode;
uniform float uAlpha;
uniform int uTintEnabled;
uniform vec3 uColor1;
uniform vec3 uColor2;
uniform float uMidpoint;
uniform float uThreshold;
uniform float uInvert;
uniform float uFlash;

vec3 applyMilkBlend(vec3 b, vec3 s, int mode) {
    if (mode == 1) {
        // Add
        return min(b + s, vec3(1.0));
    } else if (mode == 2) {
        // Screen
        return 1.0 - (1.0 - b) * (1.0 - s);
    } else if (mode == 3) {
        // Multiply
        return b * s;
    } else if (mode == 4) {
        // Overlay
        vec3 lo = 2.0 * b * s;
        vec3 hi = 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
        return mix(lo, hi, step(0.5, b));
    } else if (mode == 5) {
        // Soft Light (W3C formula)
        vec3 d = mix(
            ((16.0 * b - 12.0) * b + 4.0) * b,
            sqrt(max(b, vec3(0.0))),
            step(0.25, b)
        );
        vec3 lo = b - (1.0 - 2.0 * s) * b * (1.0 - b);
        vec3 hi = b + (2.0 * s - 1.0) * (d - b);
        return mix(lo, hi, step(0.5, s));
    } else if (mode == 6) {
        // Difference
        return abs(b - s);
    } else if (mode == 7) {
        // Exclusion
        return b + s - 2.0 * b * s;
    } else if (mode == 8) {
        // Darken (Min)
        return min(b, s);
    } else if (mode == 9) {
        // Lighten (Max)
        return max(b, s);
    }
    return s; // Crossfade
}

void main() {
    vec3 milkRgb = texture(uMilkTex, vUV).rgb;
    vec3 outRgb = milkRgb;

    if (uTintEnabled != 0) {
        // Exact Rec.709 luminance + vz.2tonr curve from VisualRenderer.cpp
        float lum = dot(milkRgb, vec3(0.2126, 0.7152, 0.0722));
        float halfWidth = max(0.001, (1.0 - uThreshold) * 0.5);
        float edge0 = clamp(uMidpoint - halfWidth, 0.0, 1.0);
        float edge1 = clamp(uMidpoint + halfWidth, 0.0, 1.0);
        float tVal = (edge1 > edge0) ? smoothstep(edge0, edge1, lum) : step(uMidpoint, lum);
        if (uInvert > 0.5) {
            tVal = 1.0 - tVal;
        }
        vec3 toneColor = mix(uColor1, uColor2, tVal);
        toneColor += vec3(uFlash * 0.35);
        outRgb = clamp(toneColor, 0.0, 1.0);
    }

    float clampedAlpha = clamp(uAlpha, 0.0, 1.0);
    if (uHasBgTex == 0) {
        fragColor = vec4(outRgb, clampedAlpha);
        return;
    }

    vec3 bgRgb = texture(uBgTex, vUV).rgb;
    vec3 finalRgb;

    if (uHasFgTex == 0) {
        // MilkDrop sits above bgRgb
        if (uBlendMode == 10) {
            // Luma Key: cut dark MilkDrop background so underlying layer shows through
            float keyLum = dot(outRgb, vec3(0.2126, 0.7152, 0.0722));
            float keyMask = smoothstep(0.03, 0.25, keyLum);
            finalRgb = mix(bgRgb, outRgb, clampedAlpha * keyMask);
        } else {
            vec3 blended = applyMilkBlend(bgRgb, outRgb, uBlendMode);
            finalRgb = mix(bgRgb, blended, clampedAlpha);
        }
    } else {
        // BFG (fgRgb) sits above MilkDrop [+ Media] (bgRgb)
        vec3 fgRgb = texture(uFgTex, vUV).rgb;
        if (uBlendMode == 10) {
            float keyLum = dot(bgRgb, vec3(0.2126, 0.7152, 0.0722));
            float keyMask = smoothstep(0.03, 0.25, keyLum);
            finalRgb = mix(fgRgb, bgRgb, clampedAlpha * keyMask);
        } else {
            vec3 blended = applyMilkBlend(bgRgb, fgRgb, uBlendMode);
            finalRgb = mix(fgRgb, blended, clampedAlpha);
        }
    }

    fragColor = vec4(clamp(finalRgb, 0.0, 1.0), 1.0);
}
)";

std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string normalizePathForCompare(const std::string& p) {
    if (p.empty()) return "";
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(PlatformPaths::pathFromUtf8(p), ec);
    if (!ec) return PlatformPaths::pathToUtf8(canonical);
    return PlatformPaths::pathToUtf8(PlatformPaths::pathFromUtf8(p).lexically_normal());
}

void computeCappedRenderSize(int canvasW, int canvasH, int& outW, int& outH) {
    outW = std::max(16, canvasW);
    outH = std::max(16, canvasH);
    if (outW > kMaxMilkRenderWidth || outH > kMaxMilkRenderHeight) {
        float scaleW = static_cast<float>(kMaxMilkRenderWidth) / static_cast<float>(outW);
        float scaleH = static_cast<float>(kMaxMilkRenderHeight) / static_cast<float>(outH);
        float scale = std::min(scaleW, scaleH);
        outW = std::max(16, static_cast<int>(std::lround(outW * scale)));
        outH = std::max(16, static_cast<int>(std::lround(outH * scale)));
    }
}

} // namespace

const char* const* ProjectMLayer::blendModeNames() {
    static const char* const kNames[ProjectMLayer::kBlendModeCount] = {
        "Crossfade",
        "Add",
        "Screen",
        "Multiply",
        "Overlay",
        "Soft Light",
        "Difference",
        "Exclusion",
        "Darken (Min)",
        "Lighten (Max)",
        "Luma Key"
    };
    return kNames;
}

ProjectMLayer::ProjectMLayer()
    : m_rng(std::random_device{}()) {}

ProjectMLayer::~ProjectMLayer() {
    cleanup();
}

GLuint ProjectMLayer::compileShader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint success = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::cerr << "[ProjectMLayer] Shader compile error:\n" << log << std::endl;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool ProjectMLayer::createShaderProgram() {
    GLuint vs = compileShader(GL_VERTEX_SHADER, kMilkCompositeVertexShader);
    if (!vs) return false;
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, kMilkCompositeFragmentShader);
    if (!fs) {
        glDeleteShader(vs);
        return false;
    }

    m_program = glCreateProgram();
    glAttachShader(m_program, vs);
    glAttachShader(m_program, fs);
    glLinkProgram(m_program);

    GLint success = 0;
    glGetProgramiv(m_program, GL_LINK_STATUS, &success);
    glDeleteShader(vs);
    glDeleteShader(fs);

    if (!success) {
        char log[1024];
        glGetProgramInfoLog(m_program, sizeof(log), nullptr, log);
        std::cerr << "[ProjectMLayer] Program link error:\n" << log << std::endl;
        glDeleteProgram(m_program);
        m_program = 0;
        return false;
    }

    m_uMilkTexLoc     = glGetUniformLocation(m_program, "uMilkTex");
    m_uBgTexLoc       = glGetUniformLocation(m_program, "uBgTex");
    m_uFgTexLoc       = glGetUniformLocation(m_program, "uFgTex");
    m_uHasBgTexLoc    = glGetUniformLocation(m_program, "uHasBgTex");
    m_uHasFgTexLoc    = glGetUniformLocation(m_program, "uHasFgTex");
    m_uBlendModeLoc   = glGetUniformLocation(m_program, "uBlendMode");
    m_uAlphaLoc       = glGetUniformLocation(m_program, "uAlpha");
    m_uTintEnabledLoc = glGetUniformLocation(m_program, "uTintEnabled");
    m_uColor1Loc      = glGetUniformLocation(m_program, "uColor1");
    m_uColor2Loc      = glGetUniformLocation(m_program, "uColor2");
    m_uMidpointLoc    = glGetUniformLocation(m_program, "uMidpoint");
    m_uThresholdLoc   = glGetUniformLocation(m_program, "uThreshold");
    m_uInvertLoc      = glGetUniformLocation(m_program, "uInvert");
    m_uFlashLoc       = glGetUniformLocation(m_program, "uFlash");

    return true;
}

bool ProjectMLayer::init() {
    if (m_pm) return true;

    if (!createShaderProgram()) {
        return false;
    }

    const float vertices[] = {
        -1.0f, -1.0f,
         3.0f, -1.0f,
        -1.0f,  3.0f
    };

    glGenVertexArrays(1, &m_vao);
    glBindVertexArray(m_vao);

    glGenBuffers(1, &m_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    GLint posAttrib = glGetAttribLocation(m_program, "inPos");
    if (posAttrib >= 0) {
        glEnableVertexAttribArray(posAttrib);
        glVertexAttribPointer(posAttrib, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    projectm_handle pm = projectm_create();
    if (!pm) {
        std::cerr << "[ProjectMLayer] projectm_create() failed!" << std::endl;
        cleanup();
        return false;
    }

    m_pm = static_cast<void*>(pm);

    // Disable projectM internal preset timers & audio-driven auto switching so Fatakda's
    // BTT beat clock has sole authority over preset switches.
    projectm_set_fps(pm, 60);
    projectm_set_aspect_correction(pm, true);
    projectm_set_preset_locked(pm, true);
    projectm_set_hard_cut_enabled(pm, false);
    projectm_set_preset_duration(pm, 1000000.0);
    projectm_set_soft_cut_duration(pm, 0.25);
    projectm_set_beat_sensitivity(pm, 1.0f);

    m_lastBeatSensitivity = 1.0f;
    m_lastSoftCutDuration = 0.25f;
    m_cycleScheduler.reset();

    if (!ensureRenderFbo(640, 480)) {
        std::cerr << "[ProjectMLayer] Failed to allocate initial FBO!" << std::endl;
        cleanup();
        return false;
    }

    projectm_set_window_size(pm, static_cast<size_t>(m_fboWidth), static_cast<size_t>(m_fboHeight));
    return true;
}

void ProjectMLayer::cleanup() {
    if (m_pm) {
        projectm_destroy(static_cast<projectm_handle>(m_pm));
        m_pm = nullptr;
    }

    if (m_milkFbo) {
        glDeleteFramebuffers(1, &m_milkFbo);
        m_milkFbo = 0;
    }
    if (m_milkTex) {
        glDeleteTextures(1, &m_milkTex);
        m_milkTex = 0;
    }
    m_fboWidth = 0;
    m_fboHeight = 0;

    for (AuxTarget& target : m_auxTargets) {
        if (target.fbo) {
            glDeleteFramebuffers(1, &target.fbo);
            target.fbo = 0;
        }
        if (target.tex) {
            glDeleteTextures(1, &target.tex);
            target.tex = 0;
        }
        target.width = 0;
        target.height = 0;
    }

    if (m_program) {
        glDeleteProgram(m_program);
        m_program = 0;
    }
    if (m_vbo) {
        glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (m_vao) {
        glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
}

bool ProjectMLayer::ensureFboTexture(GLuint& fbo, GLuint& tex, int& curW, int& curH, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (fbo && tex && curW == width && curH == height) {
        return true;
    }

    GLint prevDrawFbo = 0;
    GLint prevReadFbo = 0;
    GLint prevTex = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

    if (!fbo) {
        glGenFramebuffers(1, &fbo);
    }
    if (!tex) {
        glGenTextures(1, &tex);
    }

    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));

    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status == GL_FRAMEBUFFER_COMPLETE) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        return false;
    }

    curW = width;
    curH = height;
    return true;
}

bool ProjectMLayer::ensureRenderFbo(int width, int height) {
    return ensureFboTexture(m_milkFbo, m_milkTex, m_fboWidth, m_fboHeight, width, height);
}

bool ProjectMLayer::prepareAuxTarget(int slot, int width, int height, GLuint& outFbo, GLuint& outTex) {
    if (slot < 0 || slot >= 2) return false;
    AuxTarget& target = m_auxTargets[slot];
    if (!ensureFboTexture(target.fbo, target.tex, target.width, target.height, width, height)) {
        return false;
    }
    outFbo = target.fbo;
    outTex = target.tex;
    return true;
}

void ProjectMLayer::feedAudio(const float* interleavedStereo, size_t frameCount) {
    if (!m_pm || !interleavedStereo || frameCount == 0) return;

    projectm_handle pm = static_cast<projectm_handle>(m_pm);
    unsigned int maxPerCall = projectm_pcm_get_max_samples();
    if (maxPerCall == 0) maxPerCall = 2048;

    size_t offsetFrames = 0;
    while (offsetFrames < frameCount) {
        unsigned int chunk = static_cast<unsigned int>(
            std::min<size_t>(frameCount - offsetFrames, static_cast<size_t>(maxPerCall)));
        projectm_pcm_add_float(pm, interleavedStereo + offsetFrames * 2, chunk, PROJECTM_STEREO);
        offsetFrames += chunk;
    }
}

void ProjectMLayer::syncTempoSoftCut(float syncedBpm, bool doubleTimeFallback) {
    float eighthNoteSec = m_cycleScheduler.syncTempo(syncedBpm, doubleTimeFallback);
    if (!m_pm) return;
    if (std::fabs(eighthNoteSec - m_lastSoftCutDuration) > 0.0005f) {
        projectm_set_soft_cut_duration(static_cast<projectm_handle>(m_pm),
                                       static_cast<double>(eighthNoteSec));
        m_lastSoftCutDuration = eighthNoteSec;
    }
}

void ProjectMLayer::update(float dt,
                           bool beatTriggered,
                           int masterBeatCount,
                           float syncedBpm,
                           bool doubleTimeFallback,
                           const MilkdropParams& params,
                           int beatsPerBar) {
    if (!m_pm) return;
    projectm_handle pm = static_cast<projectm_handle>(m_pm);

    float clampedSens = std::clamp(params.beatSensitivity, 0.1f, 2.0f);
    if (std::fabs(clampedSens - m_lastBeatSensitivity) > 0.001f) {
        projectm_set_beat_sensitivity(pm, clampedSens);
        m_lastBeatSensitivity = clampedSens;
    }

    const int intervalBeats = autoCycleBeatsForMode(params.autoCycleMode, beatsPerBar);
    const MilkAutoCycleAction action = m_cycleScheduler.step(
        dt,
        beatTriggered,
        masterBeatCount,
        syncedBpm,
        doubleTimeFallback,
        params.enabled,
        intervalBeats,
        params.hardCut,
        !m_presetPaths.empty());

    // Keep projectM's soft cut duration hard-linked to a 1/8th note at the active tempo
    // (updating before transition start, or while idle so manual Next/Prev uses it too).
    const float eighthNoteSec = m_cycleScheduler.activeSoftCutSeconds();
    if (std::fabs(eighthNoteSec - m_lastSoftCutDuration) > 0.0005f) {
        projectm_set_soft_cut_duration(pm, static_cast<double>(eighthNoteSec));
        m_lastSoftCutDuration = eighthNoteSec;
    }

    if (action == MilkAutoCycleAction::SoftCut) {
        nextPresetInternal(params.shuffle, false);
    } else if (action == MilkAutoCycleAction::HardCut) {
        nextPresetInternal(params.shuffle, true);
    }
}

void ProjectMLayer::renderToBuffer(int canvasW, int canvasH) {
    if (!m_pm) return;

    int renderW = 0;
    int renderH = 0;
    computeCappedRenderSize(canvasW, canvasH, renderW, renderH);

    bool sizeChanged = (renderW != m_fboWidth || renderH != m_fboHeight);
    if (!ensureRenderFbo(renderW, renderH)) return;

    projectm_handle pm = static_cast<projectm_handle>(m_pm);
    if (sizeChanged) {
        projectm_set_window_size(pm, static_cast<size_t>(renderW), static_cast<size_t>(renderH));
    }

    GLint prevDrawFbo = 0;
    GLint prevReadFbo = 0;
    GLint prevViewport[4] = {0, 0, 0, 0};
    GLint prevActiveTex = GL_TEXTURE0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);

    GLboolean prevBlend   = glIsEnabled(GL_BLEND);
    GLboolean prevDepth   = glIsEnabled(GL_DEPTH_TEST);
    GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);

    glBindFramebuffer(GL_FRAMEBUFFER, m_milkFbo);
    glViewport(0, 0, renderW, renderH);

    projectm_opengl_render_frame_fbo(pm, static_cast<uint32_t>(m_milkFbo));

    // Restore GL state that projectM may mutate during internal preset passes.
    if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);

    glUseProgram(0);
    glBindVertexArray(0);
    glActiveTexture(static_cast<GLenum>(prevActiveTex));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
}

void ProjectMLayer::renderCompositePass(int canvasW, int canvasH, const MilkdropParams& params,
                                        const TwoTonrParams& twoTonr, float flash, float alpha,
                                        GLuint bgTex, GLuint fgTex) {
    if (!m_pm || !m_program || !m_milkTex || canvasW <= 0 || canvasH <= 0) return;

    const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
    const bool hasBg = (bgTex != 0);
    const bool hasFg = hasBg && (fgTex != 0);

    glViewport(0, 0, canvasW, canvasH);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);

    if (!hasBg && clampedAlpha < 0.999f) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    } else {
        glDisable(GL_BLEND);
    }

    glUseProgram(m_program);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_milkTex);
    glUniform1i(m_uMilkTexLoc, 0);

    // Bind complete fallback textures on unused units so Apple Metal OpenGL never flags unbound samplers.
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hasBg ? bgTex : m_milkTex);
    glUniform1i(m_uBgTexLoc, 1);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, hasFg ? fgTex : m_milkTex);
    glUniform1i(m_uFgTexLoc, 2);

    glUniform1i(m_uHasBgTexLoc, hasBg ? 1 : 0);
    glUniform1i(m_uHasFgTexLoc, hasFg ? 1 : 0);
    glUniform1i(m_uBlendModeLoc, std::clamp(params.blendMode, 0, kBlendModeCount - 1));
    glUniform1f(m_uAlphaLoc, clampedAlpha);
    glUniform1i(m_uTintEnabledLoc, params.tintTwoTonr ? 1 : 0);

    glUniform3fv(m_uColor1Loc, 1, twoTonr.color1);
    glUniform3fv(m_uColor2Loc, 1, twoTonr.color2);
    glUniform1f(m_uMidpointLoc, twoTonr.midpoint);
    glUniform1f(m_uThresholdLoc, twoTonr.threshold);
    glUniform1f(m_uInvertLoc, twoTonr.invert ? 1.0f : 0.0f);
    glUniform1f(m_uFlashLoc, flash);

    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glDisable(GL_BLEND);
}

void ProjectMLayer::composite(int canvasW, int canvasH, const MilkdropParams& params,
                              const TwoTonrParams& twoTonr, float flash, float alpha) {
    if (std::clamp(alpha, 0.0f, 1.0f) <= 0.001f) return;
    renderCompositePass(canvasW, canvasH, params, twoTonr, flash, alpha, 0, 0);
}

void ProjectMLayer::compositeBlended(int canvasW, int canvasH, const MilkdropParams& params,
                                     const TwoTonrParams& twoTonr, float flash, float alpha,
                                     GLuint bgTex, GLuint fgTex) {
    renderCompositePass(canvasW, canvasH, params, twoTonr, flash, alpha, bgTex, fgTex);
}

void ProjectMLayer::updateTextureSearchPaths(const std::string& presetPath) {
    if (!m_pm) return;

    std::vector<std::string> candidates;
    auto pushUniqueDir = [&](const fs::path& dir) {
        if (dir.empty()) return;
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
        std::string s = PlatformPaths::pathToUtf8(dir);
        if (std::find(candidates.begin(), candidates.end(), s) == candidates.end()) {
            candidates.push_back(s);
        }
    };

    if (!m_folderPath.empty()) {
        fs::path root = PlatformPaths::pathFromUtf8(m_folderPath);
        pushUniqueDir(root);
        pushUniqueDir(root / "textures");
    }
    if (!presetPath.empty()) {
        fs::path parent = PlatformPaths::pathFromUtf8(presetPath).parent_path();
        pushUniqueDir(parent);
        pushUniqueDir(parent / "textures");
    }

    if (!candidates.empty()) {
        std::vector<const char*> ptrs;
        ptrs.reserve(candidates.size());
        for (const auto& dir : candidates) {
            ptrs.push_back(dir.c_str());
        }
        projectm_set_texture_search_paths(static_cast<projectm_handle>(m_pm),
                                          ptrs.data(), ptrs.size());
    }
}

bool ProjectMLayer::loadPresetAtIndex(int index, bool hardCut) {
    if (!m_pm || index < 0 || index >= static_cast<int>(m_presetPaths.size())) {
        return false;
    }

    const std::string& path = m_presetPaths[static_cast<size_t>(index)];
    updateTextureSearchPaths(path);
    projectm_load_preset_file(static_cast<projectm_handle>(m_pm), path.c_str(), !hardCut);

    m_currentIndex = index;
    m_activePresetPath = path;
    m_activePresetName = PlatformPaths::pathToUtf8(PlatformPaths::pathFromUtf8(path).stem());
    return true;
}

bool ProjectMLayer::loadFolder(const std::string& folderPath, bool loadFirst, bool hardCut) {
    m_cycleScheduler.disarmPending();
    if (folderPath.empty()) return false;

    std::error_code ec;
    fs::path dir = PlatformPaths::pathFromUtf8(folderPath);
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return false;
    }

    std::vector<std::string> found;
    auto opts = fs::directory_options::skip_permission_denied |
                fs::directory_options::follow_directory_symlink;
    fs::recursive_directory_iterator it(dir, opts, ec);
    fs::recursive_directory_iterator end;

    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (it.depth() > 8) {
            it.disable_recursion_pending();
        }
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc)) continue;
        std::string ext = toLowerAscii(PlatformPaths::pathToUtf8(it->path().extension()));
        if (ext == ".milk") {
            found.push_back(PlatformPaths::pathToUtf8(it->path()));
        }
    }

    std::sort(found.begin(), found.end(), [](const std::string& a, const std::string& b) {
        std::string nameA = toLowerAscii(PlatformPaths::pathToUtf8(PlatformPaths::pathFromUtf8(a).filename()));
        std::string nameB = toLowerAscii(PlatformPaths::pathToUtf8(PlatformPaths::pathFromUtf8(b).filename()));
        if (nameA != nameB) return nameA < nameB;
        return toLowerAscii(a) < toLowerAscii(b);
    });

    m_folderPath = PlatformPaths::pathToUtf8(dir);
    m_presetPaths = std::move(found);
    m_history.clear();
    m_currentIndex = -1;
    m_activePresetPath.clear();
    m_activePresetName.clear();

    if (m_presetPaths.empty()) {
        return false;
    }

    if (loadFirst) {
        return loadPresetAtIndex(0, hardCut);
    }
    return true;
}

bool ProjectMLayer::loadFolderAndPreset(const std::string& folderPath,
                                        const std::string& presetPath,
                                        bool hardCut) {
    bool folderOk = false;
    if (!folderPath.empty()) {
        folderOk = loadFolder(folderPath, /*loadFirst=*/false, hardCut);
    }

    if (!presetPath.empty()) {
        std::string targetNorm = normalizePathForCompare(presetPath);
        for (size_t i = 0; i < m_presetPaths.size(); ++i) {
            if (normalizePathForCompare(m_presetPaths[i]) == targetNorm) {
                return loadPresetAtIndex(static_cast<int>(i), hardCut);
            }
        }
        // Preset may have been passed standalone or folder didn't match; try direct load.
        std::error_code ec;
        const fs::path presetFsPath = PlatformPaths::pathFromUtf8(presetPath);
        if (fs::exists(presetFsPath, ec) && fs::is_regular_file(presetFsPath, ec)) {
            if (m_folderPath.empty()) {
                loadFolder(PlatformPaths::pathToUtf8(presetFsPath.parent_path()), /*loadFirst=*/false, hardCut);
                for (size_t i = 0; i < m_presetPaths.size(); ++i) {
                    if (normalizePathForCompare(m_presetPaths[i]) == targetNorm) {
                        return loadPresetAtIndex(static_cast<int>(i), hardCut);
                    }
                }
            }
            return loadPresetFile(presetPath, hardCut);
        }
    }

    if (folderOk && !m_presetPaths.empty()) {
        return loadPresetAtIndex(0, hardCut);
    }
    return false;
}

bool ProjectMLayer::loadPresetFile(const std::string& presetPath, bool hardCut) {
    m_cycleScheduler.disarmPending();
    if (!m_pm || presetPath.empty()) return false;

    std::error_code ec;
    fs::path p = PlatformPaths::pathFromUtf8(presetPath);
    if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) {
        return false;
    }

    std::string targetNorm = normalizePathForCompare(presetPath);
    for (size_t i = 0; i < m_presetPaths.size(); ++i) {
        if (normalizePathForCompare(m_presetPaths[i]) == targetNorm) {
            return loadPresetAtIndex(static_cast<int>(i), hardCut);
        }
    }

    updateTextureSearchPaths(presetPath);
    projectm_load_preset_file(static_cast<projectm_handle>(m_pm), presetPath.c_str(), !hardCut);
    m_activePresetPath = presetPath;
    m_activePresetName = PlatformPaths::pathToUtf8(p.stem());
    return true;
}

bool ProjectMLayer::nextPresetInternal(bool shuffle, bool hardCut) {
    if (!m_pm || m_presetPaths.empty()) return false;

    int count = static_cast<int>(m_presetPaths.size());
    int nextIdx = 0;

    if (m_currentIndex >= 0 && m_currentIndex < count) {
        m_history.push_back(m_currentIndex);
        if (m_history.size() > 128) {
            m_history.erase(m_history.begin());
        }

        if (shuffle && count > 1) {
            std::uniform_int_distribution<int> dist(0, count - 2);
            int pick = dist(m_rng);
            nextIdx = (pick >= m_currentIndex) ? (pick + 1) : pick;
        } else {
            nextIdx = (m_currentIndex + 1) % count;
        }
    }

    return loadPresetAtIndex(nextIdx, hardCut);
}

bool ProjectMLayer::nextPreset(bool shuffle, bool hardCut) {
    m_cycleScheduler.disarmPending();
    return nextPresetInternal(shuffle, hardCut);
}

bool ProjectMLayer::prevPreset(bool hardCut) {
    m_cycleScheduler.disarmPending();
    if (!m_pm || m_presetPaths.empty()) return false;

    int count = static_cast<int>(m_presetPaths.size());
    int prevIdx = 0;

    if (!m_history.empty()) {
        prevIdx = m_history.back();
        m_history.pop_back();
        if (prevIdx < 0 || prevIdx >= count) {
            prevIdx = 0;
        }
    } else if (m_currentIndex >= 0 && m_currentIndex < count) {
        prevIdx = (m_currentIndex - 1 + count) % count;
    }

    return loadPresetAtIndex(prevIdx, hardCut);
}

void ProjectMLayer::clearFolder() {
    m_cycleScheduler.disarmPending();
    m_folderPath.clear();
    m_activePresetPath.clear();
    m_activePresetName.clear();
    m_presetPaths.clear();
    m_history.clear();
    m_currentIndex = -1;
    if (m_pm) {
        projectm_load_preset_file(static_cast<projectm_handle>(m_pm),
                                  "idle://Geiss & Sperl - Feedback (projectM idle HDR mix).milk",
                                  false);
    }
}

std::string ProjectMLayer::pickFolderDialog() const {
    return WindowMonitor::pickFolderDialog(m_folderPath);
}
