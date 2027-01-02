#include "GLHeaders.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include "AudioEngine.h"
#include "AudioSettings.h"
#include "LinkSync.h"
#include "MidiClockInput.h"
#include "PlatformPaths.h"
#include "TempoClock.h"
#include "VisualRenderer.h"
#include "ModulationEngine.h"
#include "VisualAutomation.h"
#include "MediaLayer.h"
#include "ProjectMLayer.h"
#include "VideoOutput.h"
#include "MediaRecorder.h"
#include "WindowUtils.h"
#include "ImGuiKnobs.h"
#include "FatakdaTheme.h"
#include "PresetManager.h"
#include "PresetPlaylist.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

static void glfw_error_callback(int error, const char* description) {
    std::cerr << "GLFW Error " << error << ": " << description << std::endl;
}

static std::vector<std::string> g_pendingDroppedPaths;

static void glfw_drop_callback(GLFWwindow* window, int pathCount, const char* paths[]) {
    (void)window;
    for (int i = 0; i < pathCount; ++i) {
        if (paths[i]) {
            g_pendingDroppedPaths.emplace_back(paths[i]);
        }
    }
}

static bool IsWindowOpen(GLFWwindow* window) {
    return window &&
           glfwGetWindowAttrib(window, GLFW_VISIBLE) == GLFW_TRUE &&
           glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_FALSE;
}

static bool ContainsCaseInsensitive(const std::string& haystack, const char* needle) {
    if (!needle || needle[0] == '\0') return true;
    const size_t needleLen = std::strlen(needle);
    if (needleLen > haystack.size()) return false;
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle, needle + needleLen,
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != haystack.end();
}

static bool DrawDurationInputMMSS(const char* label,
                                  float width,
                                  float& inOutSeconds,
                                  bool highlightActive = false) {
    char buf[24];
    std::string formatted = PresetPlaylist::formatDurationMMSS(static_cast<double>(inOutSeconds), true);
    std::snprintf(buf, sizeof(buf), "%s", formatted.c_str());

    auto charFilter = [](ImGuiInputTextCallbackData* data) -> int {
        ImWchar c = data->EventChar;
        if ((c >= '0' && c <= '9') || c == ':' || c == '.') {
            return 0;
        }
        return 1;
    };

    ImGui::SetNextItemWidth(width);
    if (highlightActive) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.067f, 0.480f, 0.505f, 1.0f));
    }
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_AutoSelectAll |
                                ImGuiInputTextFlags_EnterReturnsTrue |
                                ImGuiInputTextFlags_CallbackCharFilter;
    bool enterPressed = ImGui::InputText(label, buf, sizeof(buf), flags, charFilter);
    if (highlightActive) {
        ImGui::PopStyleColor();
    }

    if (enterPressed || ImGui::IsItemDeactivatedAfterEdit()) {
        float parsedSec = 0.0f;
        if (PresetPlaylist::parseTimeMMSS(buf, parsedSec)) {
            inOutSeconds = parsedSec;
            return true;
        }
    }
    return false;
}

static bool DrawDurationInputBarsBeats(const char* label,
                                       float width,
                                       int beatsPerBar,
                                       int& inOutBars,
                                       int& inOutBeats,
                                       bool highlightActive = false) {
    char buf[24];
    std::string formatted = PresetPlaylist::formatBarsBeats(inOutBars, inOutBeats, beatsPerBar);
    std::snprintf(buf, sizeof(buf), "%s", formatted.c_str());

    auto charFilter = [](ImGuiInputTextCallbackData* data) -> int {
        ImWchar c = data->EventChar;
        if ((c >= '0' && c <= '9') || c == '.' || c == ':') {
            return 0;
        }
        return 1;
    };

    ImGui::SetNextItemWidth(width);
    if (highlightActive) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.067f, 0.480f, 0.505f, 1.0f));
    }
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_AutoSelectAll |
                                ImGuiInputTextFlags_EnterReturnsTrue |
                                ImGuiInputTextFlags_CallbackCharFilter;
    bool enterPressed = ImGui::InputText(label, buf, sizeof(buf), flags, charFilter);
    if (highlightActive) {
        ImGui::PopStyleColor();
    }

    if (enterPressed || ImGui::IsItemDeactivatedAfterEdit()) {
        int parsedBars = 0;
        int parsedBeats = 0;
        if (PresetPlaylist::parseBarsBeats(buf, beatsPerBar, parsedBars, parsedBeats)) {
            inOutBars = parsedBars;
            inOutBeats = parsedBeats;
            return true;
        }
    }
    return false;
}

// Renders all active visual layers in the configured crossfade layer order
static void RenderVisualizerScene(int vw, int vh,
                                  VisualRenderer& visualRenderer,
                                  const VisualParams& effectiveParams,
                                  float time1, float time2, float effectiveFlash,
                                  ProjectMLayer& projectMLayer,
                                  const MilkdropParams& milkParams,
                                  MediaLayer& mediaLayer,
                                  float mediaScale, float mediaOffsetX, float mediaOffsetY,
                                  float mediaOpacity) {
    if (vw <= 0 || vh <= 0) return;
    glViewport(0, 0, vw, vh);

    if (!milkParams.enabled || !projectMLayer.isInitialized()) {
        visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, 1.0f);
        if (mediaLayer.hasMedia()) {
            mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
        }
        return;
    }

    projectMLayer.renderToBuffer(vw, vh);

    const float milkAlphaAboveBfg = std::clamp(milkParams.opacity, 0.0f, 1.0f);
    const float bfgAlphaAboveMilk = 1.0f - milkAlphaAboveBfg;

    if (milkParams.blendMode != 0) {
        GLint targetDrawFbo = 0;
        GLint targetReadFbo = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &targetDrawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &targetReadFbo);

        GLuint bgFbo = 0, bgTex = 0;
        GLuint fgFbo = 0, fgTex = 0;
        const bool milkUnderBfg = (milkParams.layerOrder == 2 || milkParams.layerOrder == 3);
        bool targetsOk = projectMLayer.prepareAuxTarget(0, vw, vh, bgFbo, bgTex);
        if (targetsOk && milkUnderBfg) {
            targetsOk = projectMLayer.prepareAuxTarget(1, vw, vh, fgFbo, fgTex);
        }

        if (targetsOk) {
            const bool mediaBetween = (milkParams.layerOrder == 1 || milkParams.layerOrder == 3);
            glBindFramebuffer(GL_FRAMEBUFFER, bgFbo);
            if (milkUnderBfg) {
                projectMLayer.composite(vw, vh, milkParams, effectiveParams.twoTonr, effectiveFlash, 1.0f);
            } else {
                visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, 1.0f);
            }
            if (mediaBetween && mediaLayer.hasMedia()) {
                mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            }
            if (milkUnderBfg) {
                glBindFramebuffer(GL_FRAMEBUFFER, fgFbo);
                visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, 1.0f);
            }
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetDrawFbo));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetReadFbo));
            projectMLayer.compositeBlended(vw, vh, milkParams, effectiveParams.twoTonr, effectiveFlash,
                                           milkAlphaAboveBfg, bgTex, milkUnderBfg ? fgTex : 0);
            if (!mediaBetween && mediaLayer.hasMedia()) {
                mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            }
            return;
        }

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetDrawFbo));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetReadFbo));
    }

    switch (milkParams.layerOrder) {
        case 0: // BFG -> MilkDrop -> Media
            visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, 1.0f);
            projectMLayer.composite(vw, vh, milkParams, effectiveParams.twoTonr, effectiveFlash, milkAlphaAboveBfg);
            if (mediaLayer.hasMedia()) {
                mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            }
            break;
        case 1: // BFG -> Media -> MilkDrop
            visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, 1.0f);
            if (mediaLayer.hasMedia()) {
                mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            }
            projectMLayer.composite(vw, vh, milkParams, effectiveParams.twoTonr, effectiveFlash, milkAlphaAboveBfg);
            break;
        case 2: // MilkDrop -> BFG -> Media
            projectMLayer.composite(vw, vh, milkParams, effectiveParams.twoTonr, effectiveFlash, 1.0f);
            visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, bfgAlphaAboveMilk);
            if (mediaLayer.hasMedia()) {
                mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            }
            break;
        case 3: // MilkDrop -> Media -> BFG
        default:
            projectMLayer.composite(vw, vh, milkParams, effectiveParams.twoTonr, effectiveFlash, 1.0f);
            if (mediaLayer.hasMedia()) {
                mediaLayer.render(vw, vh, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            }
            visualRenderer.render(vw, vh, effectiveParams, time1, time2, effectiveFlash, bfgAlphaAboveMilk);
            break;
    }
}

// Renders the visualizer scene either directly to FBO 0 or into SyphonOutput's capture FBO
static void RenderFrameAndSyphon(GLFWwindow* visualWin,
                                 bool blitToWindow,
                                 int& lastValidW,
                                 int& lastValidH,
                                 VisualRenderer& visualRenderer,
                                 const VisualParams& effectiveParams,
                                 float time1,
                                 float time2,
                                 float effectiveFlash,
                                 ProjectMLayer& projectMLayer,
                                 const MilkdropParams& milkParams,
                                 MediaLayer& mediaLayer,
                                 float mediaScale,
                                 float mediaOffsetX,
                                 float mediaOffsetY,
                                 float mediaOpacity,
                                 VideoOutput& videoOutput,
                                 const VideoOutputParams& videoOutParams,
                                 FatakdaTheme::VisualPreviewCapturer* previewCapturer = nullptr,
                                 MediaRecorder* mediaRecorder = nullptr,
                                 double nowTimeSec = 0.0) {
    int vw = 0, vh = 0;
    glfwGetFramebufferSize(visualWin, &vw, &vh);
    if (vw > 0 && vh > 0) {
        lastValidW = vw;
        lastValidH = vh;
    }

    const bool recActive = (mediaRecorder != nullptr && mediaRecorder->isRecording());

    if (videoOutParams.enabled) {
        int capW = 0, capH = 0;
        VideoOutput::resolveCaptureSize(videoOutParams.resolutionMode, vw, vh,
                                        lastValidW, lastValidH, capW, capH);
        if (videoOutput.beginCapture(capW, capH, videoOutParams)) {
            RenderVisualizerScene(capW, capH, visualRenderer, effectiveParams, time1, time2, effectiveFlash,
                                  projectMLayer, milkParams,
                                  mediaLayer, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            GLint drawFbo = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
            if (previewCapturer) {
                previewCapturer->captureFromFramebuffer(drawFbo, capW, capH);
            }
            if (recActive) {
                mediaRecorder->captureFromFramebuffer(drawFbo, capW, capH, nowTimeSec);
            }
            videoOutput.endCaptureAndPublish(0, vw, vh, blitToWindow && vw > 0 && vh > 0);
            return;
        }
    } else if (videoOutput.isActive()) {
        videoOutput.stopServer();
    }

    if (recActive) {
        int recW = 0, recH = 0;
        if (mediaRecorder->beginOffscreenRender(recW, recH)) {
            RenderVisualizerScene(recW, recH, visualRenderer, effectiveParams, time1, time2, effectiveFlash,
                                  projectMLayer, milkParams,
                                  mediaLayer, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            if (previewCapturer) {
                GLint drawFbo = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
                previewCapturer->captureFromFramebuffer(drawFbo, recW, recH);
            }
            mediaRecorder->endOffscreenRenderAndCapture(0, vw, vh,
                                                        blitToWindow && vw > 0 && vh > 0,
                                                        nowTimeSec);
            return;
        }
    }

    if (blitToWindow && vw > 0 && vh > 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        RenderVisualizerScene(vw, vh, visualRenderer, effectiveParams, time1, time2, effectiveFlash,
                              projectMLayer, milkParams,
                              mediaLayer, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
        if (previewCapturer) {
            previewCapturer->captureFromFramebuffer(0, vw, vh);
        }
    } else if (previewCapturer) {
        const int refW = (vw > 0) ? vw : lastValidW;
        const int refH = (vh > 0) ? vh : lastValidH;
        int capW = 0, capH = 0;
        if (previewCapturer->beginOffscreenRender(refW, refH, capW, capH)) {
            RenderVisualizerScene(capW, capH, visualRenderer, effectiveParams, time1, time2, effectiveFlash,
                                  projectMLayer, milkParams,
                                  mediaLayer, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity);
            previewCapturer->endOffscreenRender();
        }
    }
}

// Opens (restores + pre-renders + shows) or closes (hides) the visualizer window cleanly
static void SetVisualizerWindowOpen(GLFWwindow* visualWin,
                                    GLFWwindow* controlWin,
                                    bool open,
                                    int& lastValidW,
                                    int& lastValidH,
                                    VisualRenderer& renderer,
                                    const VisualParams& params,
                                    float time1,
                                    float time2,
                                    float flash,
                                    ProjectMLayer& projectMLayer,
                                    const MilkdropParams& milkParams,
                                    MediaLayer& mediaLayer,
                                    float mediaScale,
                                    float mediaOffsetX,
                                    float mediaOffsetY,
                                    float mediaOpacity,
                                    VideoOutput& videoOutput,
                                    const VideoOutputParams& videoOutParams) {
    if (!visualWin) return;

    if (open) {
        if (glfwGetWindowAttrib(visualWin, GLFW_ICONIFIED) == GLFW_TRUE) {
            glfwRestoreWindow(visualWin);
        }

        // Render an up-to-date frame before showing to avoid flashing a stale buffer
        glfwMakeContextCurrent(visualWin);
        int vw = 0, vh = 0;
        glfwGetFramebufferSize(visualWin, &vw, &vh);
        if (vw > 0 && vh > 0) {
            RenderFrameAndSyphon(visualWin, true, lastValidW, lastValidH,
                                 renderer, params, time1, time2, flash,
                                 projectMLayer, milkParams,
                                 mediaLayer, mediaScale, mediaOffsetX, mediaOffsetY, mediaOpacity,
                                 videoOutput, videoOutParams);
            glfwSwapBuffers(visualWin);
        }

        glfwShowWindow(visualWin);
        if (controlWin) {
            glfwMakeContextCurrent(controlWin);
        }
    } else {
        glfwHideWindow(visualWin);
    }
}

// Per-layer 2-bar random pattern basis switching (synchronized to master bar/beat clock)
static void DrawNoiseShuffleButton(const char* idTag,
                                   NoiseLayerRandomizer& randomizer,
                                   uint64_t masterBeatCount,
                                   int beatsPerBar,
                                   bool musicalClockActive,
                                   float width) {
    const int intervalBeats = NoiseLayerRandomizer::twoBarBeatCount(beatsPerBar);
    char label[64];
    if (randomizer.enabled) {
        int step = NoiseLayerRandomizer::displayStep(masterBeatCount, intervalBeats, musicalClockActive);
        snprintf(label, sizeof(label), "Shuffle (%d/%d)###%s",
                 step, intervalBeats, idTag);
    } else {
        snprintf(label, sizeof(label), "Shuffle###%s", idTag);
    }
    const ImVec4 btnColor = randomizer.enabled
        ? FatakdaTheme::kEmeraldGreen
        : FatakdaTheme::kCobaltBlue;
    if (FatakdaTheme::DrawColoredButton(label, btnColor, width, 21.0f)) {
        randomizer.setEnabled(!randomizer.enabled);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Randomize pattern shape every 2 bars (%d beats)", intervalBeats);
    }
}

// Renders one Pattern sub-card (#39363A) with compact rotary knobs and modulated tiles
static void DrawPatternPanel(const char* idPrefix,
                             const char* title,
                             BFGener8rParams& bfg,
                             const BFGener8rParams& effBfg,
                             float defaultSeed,
                             ParamModulation& modZoom,
                             ParamModulation& modSpeed,
                             NoiseLayerRandomizer& randomizer,
                             uint64_t masterBeatCount,
                             int beatsPerBar,
                             bool musicalClockActive,
                             const char* const* patternBasisNames,
                             float panelW,
                             float panelH) {
    ImGui::PushID(idPrefix);
    if (FatakdaTheme::BeginInsetPanel("##PatternSubCard", ImVec2(panelW, panelH))) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float availW = ImGui::GetContentRegionAvail().x;

        // Top row: "Pattern #1" + generator dropdown
        ImGui::PushFont(nullptr, style.FontSizeBase * 1.18f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(FatakdaTheme::kTextPrimary, "%s", title);
        const float titleW = ImGui::GetItemRectSize().x;
        ImGui::PopFont();

        ImGui::SameLine();
        const float comboW = std::max(100.0f, availW - titleW - style.ItemSpacing.x);
        ImGui::SetNextItemWidth(comboW);
        ImGui::Combo("##Basis", &bfg.basis, patternBasisNames, 8);

        // Middle row: Zoom + Speed modulated tiles (borderless dark aesthetic)
        const float tileW = std::max(128.0f, (availW - style.ItemSpacing.x) * 0.5f);
        FatakdaUI::ModulatedKnobTile("Zoom", "Zoom", &bfg.zoom, 0.5f, 20.0f, 3.5f, "%.1f",
                                     modZoom, effBfg.zoom, tileW, false, FatakdaTheme::kColTealU32,
                                     "Spatial frequency / zoom (double-click to reset)", false);
        ImGui::SameLine();
        FatakdaUI::ModulatedKnobTile("Speed", "Speed", &bfg.speed, 0.0f, 3.0f, 0.6f, "%.2fx",
                                     modSpeed, effBfg.speed, tileW, false, FatakdaTheme::kColTealU32,
                                     "Animation rate multiplier (double-click to reset)", false);

        // Bottom row: Seed, Octave, Lacun., Gain (all 4 kept visible; fractal controls disabled when non-fractal)
        const bool isFractal = (bfg.basis == 2 || bfg.basis == 3);
        const float cellW = std::max(54.0f, (availW - style.ItemSpacing.x * 3.0f) * 0.25f);

        FatakdaUI::KnobStyle plainOpt;
        plainOpt.diameter = 32.0f;
        plainOpt.cellWidth = cellW;
        plainOpt.accentColor = FatakdaTheme::kColTealU32;

        plainOpt.tooltip = "Pattern seed offset (double-click to reset)";
        FatakdaUI::KnobFloat("Seed", "##Seed", &bfg.seed, 0.0f, 100.0f, defaultSeed, "%.1f", plainOpt);
        ImGui::SameLine();
        ImGui::BeginDisabled(!isFractal);
        plainOpt.tooltip = isFractal ? "Fractal octaves (double-click to reset)" : "Fractal octaves (select fractal basis)";
        FatakdaUI::KnobInt("Octave", "##Oct", &bfg.octaves, 1, 6, 4, "%d", plainOpt);
        ImGui::SameLine();
        plainOpt.tooltip = isFractal ? "Fractal lacunarity (double-click to reset)" : "Fractal lacunarity (select fractal basis)";
        FatakdaUI::KnobFloat("Lacun.", "##Lac", &bfg.lacunarity, 1.0f, 4.0f, 2.0f, "%.2f", plainOpt);
        ImGui::SameLine();
        plainOpt.tooltip = isFractal ? "Fractal octave gain (double-click to reset)" : "Fractal octave gain (select fractal basis)";
        FatakdaUI::KnobFloat("Gain", "##Gain", &bfg.gain, 0.1f, 1.0f, 0.5f, "%.2f", plainOpt);
        ImGui::EndDisabled();

        // Footer button centered: Shuffle
        const float shuffleBtnW = randomizer.enabled ? 116.0f : 92.0f;
        const float curX = ImGui::GetCursorPosX();
        if (availW > shuffleBtnW) {
            ImGui::SetCursorPosX(curX + (availW - shuffleBtnW) * 0.5f);
        }
        DrawNoiseShuffleButton("Shuffle", randomizer, masterBeatCount, beatsPerBar, musicalClockActive, shuffleBtnW);
    }
    FatakdaTheme::EndInsetPanel();
    ImGui::PopID();
}

// Toggle button for Auto Color (extracts main + contrasting color per displayed media item)
static void DrawAutoColorButton(const char* idTag,
                                bool& autoColorEnabled,
                                MoodMachine& moodMachine,
                                const MediaLayer& mediaLayer,
                                TwoTonrParams& twoTonr,
                                uint64_t& lastAppliedPaletteGen,
                                float width = 0.0f) {
    const ImVec4 btnColor = autoColorEnabled
        ? FatakdaTheme::kEmeraldGreen
        : FatakdaTheme::kCobaltBlue;
    char label[48];
    snprintf(label, sizeof(label), "Auto###%s", idTag);
    if (FatakdaTheme::DrawColoredButton(label, btnColor, width, 21.0f)) {
        autoColorEnabled = !autoColorEnabled;
        if (autoColorEnabled) {
            moodMachine.enabled = false;
            if (mediaLayer.hasExtractedPalette()) {
                mediaLayer.copyExtractedColors(twoTonr.color1, twoTonr.color2);
                lastAppliedPaletteGen = mediaLayer.getPaletteGeneration();
            }
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(autoColorEnabled
                              ? "Auto Color: ON (extracting Shadows/Highlights from displayed media)"
                              : "Auto Color: OFF (click to extract colors from displayed media)");
    }
}

#ifdef _WIN32
static constexpr const char* kFileViewerName = "Explorer";
#else
static constexpr const char* kFileViewerName = "Finder";
#endif

static void RefreshPresetsPreservingSelection(PresetManager& presetManager, int& selectedPresetIdx) {
    const auto& curPresets = presetManager.getPresets();
    std::string prevName = (selectedPresetIdx >= 0 &&
                            selectedPresetIdx < static_cast<int>(curPresets.size()))
        ? curPresets[static_cast<size_t>(selectedPresetIdx)].name
        : "";
    presetManager.refresh();
    selectedPresetIdx = prevName.empty() ? -1 : presetManager.findPresetIndex(prevName);
}

static void RevealPresetInFileViewer(PresetManager& presetManager,
                                     int& selectedPresetIdx,
                                     int targetIdx,
                                     std::string& presetStatusMsg,
                                     double& presetStatusUntil,
                                     double nowTime,
                                     bool deferRefresh = false,
                                     bool* outNeedsRefresh = nullptr) {
    bool isFile = false;
    bool needsRefresh = false;
    const std::string targetPath = presetManager.resolveRevealPath(targetIdx, isFile, needsRefresh);
    if (needsRefresh) {
        if (deferRefresh) {
            if (outNeedsRefresh) {
                *outNeedsRefresh = true;
            }
        } else {
            RefreshPresetsPreservingSelection(presetManager, selectedPresetIdx);
        }
    }
    if (!targetPath.empty()) {
        WindowMonitor::revealFileInFinder(targetPath);
        if (!isFile && targetIdx >= 0) {
            presetStatusMsg = "Preset file missing; opened presets folder";
            presetStatusUntil = nowTime + 3.0;
        }
    }
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit()) {
        std::cerr << "Failed to initialize GLFW" << std::endl;
        return 1;
    }

    // OpenGL 3.3 Core Profile for macOS compatibility
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);

    const char* glsl_version = "#version 150";

    // WINDOW 1: Control Center (1260x720 widescreen dashboard, drag-resizable, fullscreen disabled)
    int workX = 40, workY = 40, workW = 1440, workH = 900;
    if (GLFWmonitor* primary = glfwGetPrimaryMonitor()) {
        glfwGetMonitorWorkarea(primary, &workX, &workY, &workW, &workH);
    }
    const int initControlW = std::min(1260, std::max(980, workW - 32));
    const int initControlH = std::min(720, std::max(640, workH - 48));
    GLFWwindow* controlWindow = glfwCreateWindow(initControlW, initControlH, "Fatakda v2 - Control Center", nullptr, nullptr);
    if (!controlWindow) {
        std::cerr << "Failed to create control window" << std::endl;
        glfwTerminate();
        return 1;
    }
    WindowMonitor::disableFullscreen(controlWindow);

    // WINDOW 2: Visual Window (Independent OpenGL context so macOS resize/fullscreen
    // never contends on a shared CGL context lock with Control Center)
    GLFWwindow* visualWindow = glfwCreateWindow(960, 720, "Fatakda v2 - Visuals", nullptr, nullptr);
    if (!visualWindow) {
        std::cerr << "Failed to create visual window" << std::endl;
        glfwDestroyWindow(controlWindow);
        glfwTerminate();
        return 1;
    }

    WindowMonitor windowMonitor;
    windowMonitor.attach(visualWindow);

    glfwSetWindowPos(controlWindow, workX + std::max(12, (workW - initControlW) / 2 - 40),
                     workY + std::max(12, (workH - initControlH) / 2));
    int posX = 0, posY = 0;
    glfwGetWindowPos(controlWindow, &posX, &posY);
    if (workW >= initControlW + 720) {
        glfwSetWindowPos(visualWindow, posX + initControlW + 16, posY);
    } else {
        glfwSetWindowPos(visualWindow, workX + std::max(24, workW - 980), posY + 28);
    }

    // If user clicks the 'X' button on the visual window, hide it rather than destroying
    glfwSetWindowCloseCallback(visualWindow, [](GLFWwindow* win) {
        glfwSetWindowShouldClose(win, GLFW_FALSE);
        glfwHideWindow(win);
    });

    // Enable drag-and-drop of images, videos, and folders onto visualizer (and control window)
    glfwSetDropCallback(visualWindow, glfw_drop_callback);
    glfwSetDropCallback(controlWindow, glfw_drop_callback);

    // Initialize Visual Renderer & Media Layer inside visualWindow's OpenGL context
    glfwMakeContextCurrent(visualWindow);
    if (!WindowMonitor::initGLContext()) {
        std::cerr << "Failed to initialize OpenGL loader for visualWindow" << std::endl;
    }
    glfwSwapInterval(1);
    VisualRenderer visualRenderer;
    if (!visualRenderer.init()) {
        std::cerr << "Failed to initialize VisualRenderer" << std::endl;
    }
    MediaLayer mediaLayer;
    if (!mediaLayer.init()) {
        std::cerr << "Failed to initialize MediaLayer" << std::endl;
    }
    ProjectMLayer projectMLayer;
    if (!projectMLayer.init()) {
        std::cerr << "Failed to initialize ProjectMLayer" << std::endl;
    }
    VideoOutput videoOutput;
    if (!videoOutput.init()) {
        std::cerr << "Failed to initialize VideoOutput" << std::endl;
    }
    MediaRecorder mediaRecorder;
    if (!mediaRecorder.init()) {
        std::cerr << "Failed to initialize MediaRecorder" << std::endl;
    }
    FatakdaTheme::VisualPreviewCapturer previewCapturer;
    previewCapturer.init();
    int lastValidVisualW = 1920;
    int lastValidVisualH = 1440;
    glfwGetFramebufferSize(visualWindow, &lastValidVisualW, &lastValidVisualH);
    if (lastValidVisualW <= 0 || lastValidVisualH <= 0) {
        lastValidVisualW = 1920;
        lastValidVisualH = 1440;
    }

    // Initialize Dear ImGui inside controlWindow's OpenGL context
    glfwMakeContextCurrent(controlWindow);
    if (!WindowMonitor::initGLContext()) {
        std::cerr << "Failed to initialize OpenGL loader for controlWindow" << std::endl;
    }
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    std::string imguiIniPath;
    if (std::filesystem::path appSupport = PlatformPaths::appSupportDir(); !appSupport.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(appSupport, ec);
        if (!ec) {
            imguiIniPath = PlatformPaths::pathToUtf8(appSupport / "imgui.ini");
            io.IniFilename = imguiIniPath.c_str();
        }
    }
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // Fatakda theme & typography (Ubuntu Regular UI + Shrikhand Gujarati wordmark)
    ImGuiStyle& style = ImGui::GetStyle();
    FatakdaTheme::ApplyTheme(style);

    {
        std::string ubuntuFontPath = WindowMonitor::resolveFontPath("Ubuntu-R.ttf");
        if (!ubuntuFontPath.empty()) {
            ImFontConfig fontCfg;
            fontCfg.OversampleH = 2;
            fontCfg.OversampleV = 2;
            ImFont* loaded = io.Fonts->AddFontFromFileTTF(ubuntuFontPath.c_str(), 14.5f, &fontCfg);
            if (!loaded) {
                std::cerr << "Warning: failed to load UI font from " << ubuntuFontPath << std::endl;
            }
        }
    }

    GLuint wordmarkTex = 0;
    int wordmarkW = 0;
    int wordmarkH = 0;
    {
        const float backingScale = WindowMonitor::backingScaleFactor(controlWindow);
        const std::string shrikhandPath = WindowMonitor::resolveFontPath("Shrikhand-Regular.ttf");
        if (!shrikhandPath.empty()) {
            WindowMonitor::createWordmarkTexture("\xE0\xAA\xAB\xE0\xAA\x9F\xE0\xAA\xBE\xE0\xAA\x95\xE0\xAA\xA1\xE0\xAA\xBE",
                                                      shrikhandPath,
                                                      23.0f,
                                                      backingScale,
                                                      251, 255, 254,
                                                      wordmarkTex,
                                                      wordmarkW,
                                                      wordmarkH);
        }
    }

    GLuint controlPreviewTex = 0;
    int controlPreviewW = 0;
    int controlPreviewH = 0;
    uint64_t uploadedPreviewSeq = 0;
    bool previewHasSignal = false;
    std::vector<uint8_t> previewUploadBuf;

    ImGui_ImplGlfw_InitForOpenGL(controlWindow, true);
    ImGui_ImplOpenGL3_Init(glsl_version);

    // Initialize Audio Engine & restore global input / LP filter / onset settings
    AudioEngine audioEngine;
    if (!audioEngine.init()) {
        std::cerr << "Failed to initialize Audio Engine" << std::endl;
    }

    AudioSettingsManager audioSettingsMgr;
    const GlobalAudioSettings initialAudio = audioSettingsMgr.load();

    auto devices = audioEngine.refreshInputDevices();
    int selectedDeviceIdx = AudioSettingsManager::findDeviceIndex(devices, initialAudio.deviceName);

    float onsetThreshold = initialAudio.onsetThreshold;
    float onsetThresholdMin = initialAudio.onsetThresholdMin;
    float noiseCancellation = initialAudio.noiseCancellation;
    AudioSettingsManager::applyDetectionParams(initialAudio,
                                               audioEngine,
                                               onsetThreshold,
                                               onsetThresholdMin,
                                               noiseCancellation);

    if (selectedDeviceIdx >= 0 && selectedDeviceIdx < static_cast<int>(devices.size())) {
        audioEngine.startStream(devices[selectedDeviceIdx].id,
                                initialAudio.sampleRate,
                                initialAudio.bufferSize);
    } else {
        audioEngine.setSampleRate(initialAudio.sampleRate);
        audioEngine.setBufferSize(initialAudio.bufferSize);
    }

    // Initialize Tempo Clock, Ableton Link, and MIDI Clock receiver
    LinkSync linkSync;
    linkSync.init(initialAudio.manualBpm);

    MidiClockInput midiClockInput;
    midiClockInput.init("Fatakda v2 Clock In");
    auto midiSources = midiClockInput.refreshSources();
    midiClockInput.selectSourceByName(initialAudio.midiClockSource);

    TempoClock tempoClock;
    tempoClock.setManualBpm(initialAudio.manualBpm);
    tempoClock.setTimeSignature(initialAudio.timeSigNum, initialAudio.timeSigDen);
    tempoClock.setRateChoice(initialAudio.tempoRateChoice, audioEngine);
    tempoClock.setMode(static_cast<TempoSourceMode>(initialAudio.tempoSource), audioEngine, linkSync);
    TempoFrameState tempoState;

    // UI state variables
    float visualTransientIntensity = 0.0f;
    float visualBeatIntensity = 0.0f;
    float smoothedRms = 0.0f;
    float peakHold = 0.0f;
    float peakHoldTimer = 0.0f;

    double minTempo = 50.0, maxTempo = 200.0;
    audioEngine.getTempoRange(minTempo, maxTempo);
    float minBpmVal = static_cast<float>(minTempo);
    float maxBpmVal = static_cast<float>(maxTempo);

    std::vector<float> waveformData(AudioEngine::WAVEFORM_SIZE, 0.0f);

    // Visual animation & modulation state
    VisualParams visualParams;
    VisualParams effectiveParams;
    float effectiveFlash = 0.0f;
    ModulationSystem modSystem;

    std::random_device rd;
    uint32_t baseSeed = rd();
    NoiseLayerRandomizer noiseRand1(baseSeed ^ 0xA5A51337u);
    NoiseLayerRandomizer noiseRand2(baseSeed ^ 0x5A5A9F01u);
    MoodMachine moodMachine(baseSeed ^ 0x3C6EF372u);
    MediaOverlayParams mediaParams;
    TwoStageRmsSmoother mediaRmsSmoother;
    MilkdropParams milkParams;
    VideoOutputParams videoOutParams;
    char videoOutNameBuf[128] = "Fatakda v2";
    RecordingParams recParams;
    recParams.resolutionMode = initialAudio.recResolutionMode;
    recParams.fpsMode = initialAudio.recFpsMode;
    recParams.qualityMode = initialAudio.recQualityMode;
    recParams.recordAudio = initialAudio.recRecordAudio;
    recParams.outputDir = initialAudio.recOutputDir;
    recParams.filePrefix = initialAudio.recFilePrefix.empty() ? "Fatakda" : initialAudio.recFilePrefix;
    char recPrefixBuf[64] = {};
    snprintf(recPrefixBuf, sizeof(recPrefixBuf), "%s", recParams.filePrefix.c_str());
    bool pendingRecStart = false;
    bool pendingRecStop = false;
    float smoothedRawRms = 0.0f;
    float rawPeakHold = 0.0f;
    float rawPeakHoldTimer = 0.0f;
    std::vector<float> rawStereoPcmBuf(AudioEngine::PCM_RING_FRAMES * 2, 0.0f);

    float time1 = 0.0f;
    float time2 = 0.0f;
    float shaderFlash = 0.0f;
    uint64_t acceptedTransientCount = 0;

    bool autoColorEnabled = false;
    uint64_t lastAppliedPaletteGen = 0;

    bool pendingPrevMedia = false;
    bool pendingNextMedia = false;
    bool pendingClearMedia = false;
    bool pendingPresetMediaApply = false;
    std::vector<std::string> pendingPresetMediaPaths;

    bool pendingPrevMilk = false;
    bool pendingNextMilk = false;
    bool pendingMilkResetIdle = false;
    bool pendingMilkFolderApply = false;
    std::string pendingMilkFolderPath;
    std::string pendingMilkPresetPath;

    PresetManager presetManager;
    PresetPlaylist presetPlaylist;
    int selectedPresetIdx = -1;
    char presetNameBuf[96] = "Preset 1";
    std::string presetStatusMsg;
    double presetStatusUntil = 0.0;
    bool openSavePresetModal = false;
    bool focusPresetNameInput = false;

    char playlistFilterBuf[64] = "";
    char playlistNameBuf[96] = "Setlist 1";
    bool openSavePlaylistModal = false;
    bool focusPlaylistNameInput = false;
    int activeMainTab = 0; // 0 = Controls, 1 = Preset Playlist, 2 = Record

    auto applyPresetByIndex = [&](int presetIdx, double timestamp, const char* statusPrefix) -> bool {
        const auto& presets = presetManager.getPresets();
        if (presetIdx < 0 || presetIdx >= static_cast<int>(presets.size())) {
            presetStatusMsg = "Preset not found";
            presetStatusUntil = timestamp + 3.0;
            return false;
        }
        PresetState loaded;
        if (!presetManager.loadPreset(presetIdx, loaded)) {
            presetStatusMsg = "Failed to load preset";
            presetStatusUntil = timestamp + 3.0;
            return false;
        }
        PresetManager::apply(loaded,
                             audioEngine,
                             minBpmVal,
                             maxBpmVal,
                             visualParams,
                             noiseRand1,
                             noiseRand2,
                             moodMachine,
                             autoColorEnabled,
                             modSystem,
                             mediaParams,
                             mediaLayer,
                             milkParams,
                             lastAppliedPaletteGen,
                             shaderFlash);
        modSystem.apply(visualParams, shaderFlash, effectiveParams, effectiveFlash);
        pendingPresetMediaApply = true;
        pendingPresetMediaPaths = loaded.mediaPaths;
        pendingMilkResetIdle = false;
        pendingMilkFolderApply = true;
        pendingMilkFolderPath = loaded.milkFolderPath;
        pendingMilkPresetPath = loaded.milkPresetPath;
        lastAppliedPaletteGen = 0;
        selectedPresetIdx = presetIdx;
        presetStatusMsg = std::string(statusPrefix) + " '" + presets[static_cast<size_t>(presetIdx)].name + "'";
        presetStatusUntil = timestamp + 3.0;
        return true;
    };

    auto applyPresetByName = [&](const std::string& presetName, double timestamp, const char* statusPrefix) -> bool {
        int idx = presetManager.findPresetIndex(presetName);
        if (idx < 0) {
            presetStatusMsg = "Missing preset '" + presetName + "'";
            presetStatusUntil = timestamp + 3.5;
            return false;
        }
        return applyPresetByIndex(idx, timestamp, statusPrefix);
    };

    int visualSwapInterval = 1;
    int controlSwapInterval = 1;
    double prevFrameTime = glfwGetTime();
    double lastTransitionRenderTime = -1.0;

    // Main loop
    while (!glfwWindowShouldClose(controlWindow)) {
        glfwPollEvents();

        double nowTime = glfwGetTime();
        double rawDt = nowTime - prevFrameTime;
        prevFrameTime = nowTime;
        float dt = static_cast<float>(rawDt);
        if (dt <= 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
        double playlistDt = (rawDt > 0.0) ? std::min(rawDt, 0.25) : 0.0;

        audioSettingsMgr.flushIfDue(nowTime, audioEngine, &tempoClock, &midiClockInput, &recParams);

        // Fetch live audio metrics
        float currentRms = audioEngine.getRmsLevel();
        float currentPeak = audioEngine.getPeakLevel();
        smoothedRms += (currentRms - smoothedRms) * std::min(1.0f, dt * 20.0f);

        float currentRawRms = audioEngine.getRawRmsLevel();
        float currentRawPeak = audioEngine.getRawPeakLevel();
        smoothedRawRms += (currentRawRms - smoothedRawRms) * std::min(1.0f, dt * 20.0f);
        if (currentRawPeak > rawPeakHold) {
            rawPeakHold = currentRawPeak;
            rawPeakHoldTimer = 1.2f;
        } else {
            rawPeakHoldTimer -= dt;
            if (rawPeakHoldTimer <= 0.0f) {
                rawPeakHold = std::max(0.0f, rawPeakHold - dt * 1.4f);
            }
        }

        if (currentPeak > peakHold) {
            peakHold = currentPeak;
            peakHoldTimer = 1.2f;
        } else {
            peakHoldTimer -= dt;
            if (peakHoldTimer <= 0.0f) {
                peakHold = std::max(0.0f, peakHold - dt * 1.5f);
            }
        }

        audioEngine.copyWaveform(waveformData.data(), waveformData.size());

        // Always drain full-spectrum unfiltered stereo PCM so projectM never receives stale ring audio
        size_t rawStereoFrames = audioEngine.consumeRawStereoPcm(rawStereoPcmBuf.data(), AudioEngine::PCM_RING_FRAMES);
        if (rawStereoFrames > 0 && milkParams.enabled && projectMLayer.isInitialized()) {
            projectMLayer.feedAudio(rawStereoPcmBuf.data(), rawStereoFrames);
        }

        // Advance master Tempo Clock (Auto BTT, Manual, Ableton Link, or MIDI Clock)
        tempoState = tempoClock.update(dt, audioEngine, linkSync, midiClockInput);
        const float currentBpm = tempoState.beatUnitBpm;
        const bool doubleTime = tempoState.isDoubleTime;
        const int activeBeatsPerBar = tempoState.beatsPerBar;
        const uint64_t masterBeatCount = tempoState.masterBeatCount;
        const bool beatTriggered = tempoState.beatTriggered;
        const bool useMusicalPlaylist = presetPlaylist.isMusicalTimingActive(tempoState.musicalClockActive);

        // Advance preset playlist auto-cycle timer (MM:SS or Bars.Beats) before visual synthesis & GL updates
        {
            std::string autoPresetName;
            bool stoppedAtEnd = false;
            bool noValidPresets = false;
            if (presetPlaylist.updateAutoCycle(playlistDt,
                                               tempoState.beatDelta,
                                               tempoState.musicalClockActive,
                                               activeBeatsPerBar,
                                               presetManager,
                                               autoPresetName,
                                               stoppedAtEnd,
                                               noValidPresets)) {
                applyPresetByName(autoPresetName, nowTime, "Playlist:");
            } else if (stoppedAtEnd) {
                presetStatusMsg = "Playlist finished";
                presetStatusUntil = nowTime + 3.0;
            } else if (noValidPresets) {
                presetStatusMsg = "Auto-cycle stopped (saved presets missing)";
                presetStatusUntil = nowTime + 4.0;
            }
        }

        // Process audio triggers & enforce AD envelope decay-duration lockout on transients
        bool rawOnsetTriggered = audioEngine.consumeOnsetEvent();
        modSystem.update(dt,
                         currentBpm,
                         currentRms,
                         rawOnsetTriggered,
                         doubleTime,
                         activeBeatsPerBar,
                         tempoState.musicalClockActive,
                         tempoState.continuousBeat,
                         tempoState.displayQuarterBpm);

        bool transientTriggered = modSystem.adEnvelope.lastTriggerAccepted;
        if (transientTriggered) {
            ++acceptedTransientCount;
            visualTransientIntensity = 1.0f;
            shaderFlash = visualParams.transientFlashEnabled ? visualParams.transientFlash : 0.0f;
        }
        if (beatTriggered) {
            visualBeatIntensity = 1.0f;
            noiseRand1.onBeat(masterBeatCount, visualParams.bfg1.basis, 8, activeBeatsPerBar);
            noiseRand2.onBeat(masterBeatCount, visualParams.bfg2.basis, 8, activeBeatsPerBar);
        }

        // Decay indicators
        visualTransientIntensity = std::max(0.0f, visualTransientIntensity - dt * 5.0f);
        visualBeatIntensity = std::max(0.0f, visualBeatIntensity - dt * 4.0f);
        shaderFlash = std::max(0.0f, shaderFlash - dt * 4.0f);

        // Update Mood Machine (tempo-synced high-contrast complementary duotone colors)
        moodMachine.update(dt,
                           currentBpm,
                           visualParams.twoTonr.color1,
                           visualParams.twoTonr.color2,
                           doubleTime,
                           activeBeatsPerBar);

        // Calculate user-assigned modulations applied to visual parameters
        modSystem.apply(visualParams, shaderFlash, effectiveParams, effectiveFlash);

        // Animate visual time modulated by incoming audio RMS and effective speeds
        float timeIncrement = (visualParams.baseDrift + smoothedRms * visualParams.audioRmsMod);
        time1 += dt * timeIncrement * effectiveParams.bfg1.speed;
        time2 += dt * timeIncrement * effectiveParams.bfg2.speed;

        // Calculate combined smoothed RMS (same RMS acceleration control) + Transient AD Envelope zoom & LFO motion
        const float mediaSmoothedRms = mediaRmsSmoother.update(dt, currentRms, mediaParams.rmsSmoothing);
        const float mediaRmsZoom = (mediaSmoothedRms * visualParams.audioRmsMod) * mediaParams.rmsZoomFactor;
        const float mediaEnvBounce = modSystem.adEnvelope.getValue() * mediaParams.bounceDepth;
        const float effectiveMediaScale = std::clamp(mediaParams.baseScale * (1.0f + mediaRmsZoom + mediaEnvBounce), 0.05f, 4.0f);

        const float lfoPosVal = modSystem.tempoLFO.getValue(); // [-1.0, +1.0]
        const float mediaOffsetX = (mediaParams.lfoAxis == 1 || mediaParams.lfoAxis == 3) ? (lfoPosVal * mediaParams.lfoMoveAmount) : 0.0f;
        const float mediaOffsetY = (mediaParams.lfoAxis == 2 || mediaParams.lfoAxis == 3) ? (lfoPosVal * mediaParams.lfoMoveAmount) : 0.0f;

        // Handle dropped files/folders, preset loads, and media / MilkDrop updates in visualWindow's GL context
        const bool milkNeedsGL = pendingPrevMilk || pendingNextMilk || pendingMilkResetIdle ||
                                 pendingMilkFolderApply || projectMLayer.isPreSwitchArmed() ||
                                 (milkParams.enabled && projectMLayer.isInitialized());
        if (!g_pendingDroppedPaths.empty() || pendingPresetMediaApply || pendingPrevMedia ||
            pendingNextMedia || pendingClearMedia || mediaLayer.hasMedia() || milkNeedsGL) {
            glfwMakeContextCurrent(visualWindow);
            if (projectMLayer.isInitialized()) {
                projectMLayer.syncTempoSoftCut(currentBpm, doubleTime);
            }
            if (!g_pendingDroppedPaths.empty()) {
                std::vector<std::string> dropped = std::move(g_pendingDroppedPaths);
                g_pendingDroppedPaths.clear();

                std::vector<std::string> milkDropped;
                std::vector<std::string> mediaCandidates;
                for (const auto& dp : dropped) {
                    std::string lower = dp;
                    for (char& ch : lower) {
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    }
                    if (lower.size() >= 5 && lower.compare(lower.size() - 5, 5, ".milk") == 0) {
                        milkDropped.push_back(dp);
                    } else {
                        mediaCandidates.push_back(dp);
                    }
                }

                bool loadedAnything = false;
                if (!milkDropped.empty()) {
                    pendingMilkFolderApply = false;
                    if (projectMLayer.loadPresetFile(milkDropped.front(), milkParams.hardCut)) {
                        milkParams.enabled = true;
                        loadedAnything = true;
                    }
                }
                if (!mediaCandidates.empty()) {
                    if (mediaLayer.loadPaths(mediaCandidates)) {
                        pendingPresetMediaApply = false;
                        pendingPresetMediaPaths.clear();
                        loadedAnything = true;
                    } else if (mediaCandidates.size() == 1 &&
                               projectMLayer.loadFolder(mediaCandidates.front(), true, milkParams.hardCut)) {
                        pendingMilkFolderApply = false;
                        milkParams.enabled = true;
                        loadedAnything = true;
                    }
                }
                if (loadedAnything && !IsWindowOpen(visualWindow)) {
                    glfwShowWindow(visualWindow);
                }
            }
            if (pendingPresetMediaApply) {
                pendingPresetMediaApply = false;
                if (pendingPresetMediaPaths.empty()) {
                    if (mediaLayer.hasMedia()) {
                        mediaLayer.clear();
                    }
                } else if (mediaLayer.getSourcePaths() != pendingPresetMediaPaths || !mediaLayer.hasMedia()) {
                    if (!mediaLayer.loadPaths(pendingPresetMediaPaths)) {
                        mediaLayer.clear();
                        presetStatusMsg = "Preset loaded (saved media not found)";
                        presetStatusUntil = nowTime + 4.0;
                    }
                }
                pendingPresetMediaPaths.clear();
            }
            if (pendingClearMedia) {
                pendingClearMedia = false;
                mediaLayer.clear();
            }
            if (pendingPrevMedia) {
                pendingPrevMedia = false;
                mediaLayer.prevItem();
            }
            if (pendingNextMedia) {
                pendingNextMedia = false;
                mediaLayer.nextItem(mediaParams.shuffle);
            }
            if (mediaLayer.hasMedia()) {
                mediaLayer.update(dt,
                                  beatTriggered,
                                  masterBeatCount,
                                  mediaParams,
                                  activeBeatsPerBar,
                                  tempoState.musicalClockActive);
            }

            if (pendingMilkResetIdle) {
                pendingMilkResetIdle = false;
                projectMLayer.clearFolder();
            }
            if (pendingMilkFolderApply) {
                pendingMilkFolderApply = false;
                if (pendingMilkFolderPath.empty() && pendingMilkPresetPath.empty()) {
                    projectMLayer.clearFolder();
                } else if (!pendingMilkPresetPath.empty()) {
                    if (projectMLayer.folderPath() == pendingMilkFolderPath &&
                        projectMLayer.activePresetPath() == pendingMilkPresetPath &&
                        projectMLayer.isInitialized() &&
                        (projectMLayer.hasFolder() || !projectMLayer.activePresetPath().empty())) {
                        // Already running this exact MilkDrop folder and preset; avoid redundant disk rescan.
                    } else if (!projectMLayer.loadFolderAndPreset(pendingMilkFolderPath, pendingMilkPresetPath, milkParams.hardCut)) {
                        presetStatusMsg = "Preset loaded (saved .milk not found)";
                        presetStatusUntil = nowTime + 4.0;
                    }
                } else if (!pendingMilkFolderPath.empty()) {
                    if (!projectMLayer.loadFolder(pendingMilkFolderPath, true, milkParams.hardCut)) {
                        presetStatusMsg = "No .milk files found in folder";
                        presetStatusUntil = nowTime + 4.0;
                    }
                }
                pendingMilkFolderPath.clear();
                pendingMilkPresetPath.clear();
            }
            if (pendingPrevMilk) {
                pendingPrevMilk = false;
                projectMLayer.prevPreset(milkParams.hardCut);
            }
            if (pendingNextMilk) {
                pendingNextMilk = false;
                projectMLayer.nextPreset(milkParams.shuffle, milkParams.hardCut);
            }
            if (projectMLayer.isInitialized()) {
                projectMLayer.update(dt,
                                     beatTriggered,
                                     static_cast<int>(masterBeatCount & 0x7FFFFFFFull),
                                     currentBpm,
                                     doubleTime,
                                     milkParams,
                                     activeBeatsPerBar);
            }
        }

        // Sync extracted main + contrasting colors onto vz.2tonr whenever a new image displays
        if (autoColorEnabled && mediaLayer.hasExtractedPalette()) {
            uint64_t palGen = mediaLayer.getPaletteGeneration();
            if (palGen != lastAppliedPaletteGen) {
                mediaLayer.copyExtractedColors(visualParams.twoTonr.color1, visualParams.twoTonr.color2);
                lastAppliedPaletteGen = palGen;
                modSystem.apply(visualParams, shaderFlash, effectiveParams, effectiveFlash);
            }
        }

        // -------------------------------------------------------------
        // 1. RENDER VISUAL WINDOW (Second Window)
        // -------------------------------------------------------------
        const bool isVisualizerOpen = IsWindowOpen(visualWindow);
        const bool isInFsTransition = windowMonitor.isVisualInFullscreenTransition();
        const bool needsVisCtxUpdate = isVisualizerOpen && windowMonitor.consumeNeedsContextUpdate();

        if (pendingRecStop) {
            pendingRecStop = false;
            mediaRecorder.stop(audioEngine);
            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
        }
        if (pendingRecStart) {
            pendingRecStart = false;
            if (!mediaRecorder.isRecording()) {
                glfwMakeContextCurrent(visualWindow);
                int visFbW = 0, visFbH = 0;
                glfwGetFramebufferSize(visualWindow, &visFbW, &visFbH);
                if (visFbW > 0 && visFbH > 0) {
                    lastValidVisualW = visFbW;
                    lastValidVisualH = visFbH;
                }
                int recW = 0, recH = 0;
                MediaRecorder::resolveRecordingSize(recParams.resolutionMode,
                                                    visFbW, visFbH,
                                                    lastValidVisualW, lastValidVisualH,
                                                    recW, recH);
                audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                mediaRecorder.start(recParams, recW, recH, audioEngine);
            }
        }

        // Always render visual pipeline whenever the visualizer window, video output,
        // active recording, or the Control Center window is open so recording & Preview stay live.
        bool renderVisual = isVisualizerOpen || videoOutParams.enabled || videoOutput.isActive() ||
                            mediaRecorder.isRecording() || IsWindowOpen(controlWindow);
        if (isVisualizerOpen && isInFsTransition) {
            if (!needsVisCtxUpdate &&
                lastTransitionRenderTime >= 0.0 &&
                (nowTime - lastTransitionRenderTime) < (1.0 / 60.0)) {
                renderVisual = false;
            }
        } else if (!isInFsTransition) {
            lastTransitionRenderTime = -1.0;
        }

        const bool isControlFocused = (glfwGetWindowAttrib(controlWindow, GLFW_FOCUSED) == GLFW_TRUE);
        const bool renderControl = isControlFocused || !isVisualizerOpen || !WindowMonitor::isWindowOccluded(controlWindow);
        bool didVSync = false;

        if (renderVisual) {
            glfwMakeContextCurrent(visualWindow);
            if (needsVisCtxUpdate) {
                WindowMonitor::updateOpenGLContext(visualWindow);
            }
            // Disable VSync blocking during Cocoa fullscreen Space transitions so AppKit
            // never stalls on CGLFlushDrawable while animating across Spaces.
            const int desiredVisualSwap = (isVisualizerOpen && !isInFsTransition) ? 1 : 0;
            if (visualSwapInterval != desiredVisualSwap) {
                glfwSwapInterval(desiredVisualSwap);
                visualSwapInterval = desiredVisualSwap;
            }

            RenderFrameAndSyphon(visualWindow, isVisualizerOpen, lastValidVisualW, lastValidVisualH,
                                 visualRenderer, effectiveParams, time1, time2, effectiveFlash,
                                 projectMLayer, milkParams,
                                 mediaLayer, effectiveMediaScale, mediaOffsetX, mediaOffsetY, mediaParams.opacity,
                                 videoOutput, videoOutParams, &previewCapturer, &mediaRecorder, nowTime);

            int vw = 0, vh = 0;
            if (isVisualizerOpen) {
                glfwGetFramebufferSize(visualWindow, &vw, &vh);
            }
            if (isVisualizerOpen && vw > 0 && vh > 0) {
                glfwSwapBuffers(visualWindow);
                if (isInFsTransition) {
                    lastTransitionRenderTime = nowTime;
                } else if (desiredVisualSwap == 1) {
                    didVSync = true;
                }
            }
        } else {
            previewCapturer.markNoSignal();
        }

        // -------------------------------------------------------------
        // 2. RENDER CONTROL WINDOW (Dear ImGui)
        // -------------------------------------------------------------
        // Skip drawing/swapping Control Center while occluded (e.g. visualWindow fullscreen on same Space)
        bool toggleVisualizerRequested = false;

        if (renderControl) {
            glfwMakeContextCurrent(controlWindow);
            // Only wait on VSync here if visualWindow didn't already pace the frame
            const int desiredControlSwap = (didVSync || isInFsTransition) ? 0 : 1;
            if (controlSwapInterval != desiredControlSwap) {
                glfwSwapInterval(desiredControlSwap);
                controlSwapInterval = desiredControlSwap;
            }

            // Upload latest async visual preview frame into Control Center's GL texture when changed
            {
                int newW = 0, newH = 0;
                bool sig = false;
                if (previewCapturer.copyLatestIfChanged(uploadedPreviewSeq, previewUploadBuf, newW, newH, sig)) {
                    if (controlPreviewTex == 0) {
                        glGenTextures(1, &controlPreviewTex);
                        glBindTexture(GL_TEXTURE_2D, controlPreviewTex);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    } else {
                        glBindTexture(GL_TEXTURE_2D, controlPreviewTex);
                    }
                    GLint prevUnpackAlign = 4, prevRowLen = 0;
                    glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpackAlign);
                    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prevRowLen);
                    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                    if (newW != controlPreviewW || newH != controlPreviewH) {
                        controlPreviewW = newW;
                        controlPreviewH = newH;
                        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, controlPreviewW, controlPreviewH, 0,
                                     GL_RGBA, GL_UNSIGNED_BYTE, previewUploadBuf.data());
                    } else {
                        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, controlPreviewW, controlPreviewH,
                                        GL_RGBA, GL_UNSIGNED_BYTE, previewUploadBuf.data());
                    }
                    glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
                    glPixelStorei(GL_UNPACK_ROW_LENGTH, prevRowLen);
                    glBindTexture(GL_TEXTURE_2D, 0);
                }
                previewHasSignal = sig;
            }

            int cw, ch;
            glfwGetFramebufferSize(controlWindow, &cw, &ch);

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();

        // Full window UI in logical points
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);

        ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoTitleBar |
                                       ImGuiWindowFlags_NoResize |
                                       ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoScrollbar |
                                       ImGuiWindowFlags_NoScrollWithMouse;

        const RecordingStats recStats = mediaRecorder.stats();

        ImGui::Begin("Fatakda Control Center", nullptr, window_flags);

        // -------------------------------------------------------------
        // HEADER BAR: Gujarati Wordmark + Preset Bank + Window Toggle
        // -------------------------------------------------------------
        {
            const auto& presets = presetManager.getPresets();
            if (selectedPresetIdx >= static_cast<int>(presets.size())) {
                selectedPresetIdx = -1;
            }
            const char* presetPreview = (selectedPresetIdx >= 0)
                ? presets[static_cast<size_t>(selectedPresetIdx)].name.c_str()
                : "Preset Name";

            const float openLabelW = ImGui::CalcTextSize("Open Visualizer Window").x;
            const float closeLabelW = ImGui::CalcTextSize("Close Visualizer Window").x;
            const float visBtnWidth = std::max(openLabelW, closeLabelW) + style.FramePadding.x * 2.0f + 16.0f;

            const float headerStartY = ImGui::GetCursorPosY();
            const float wmH = (wordmarkTex != 0 && wordmarkH > 0) ? static_cast<float>(wordmarkH) : 26.0f;
            const float rowCtrlH = 22.0f;
            const float ctrlOffsetY = std::max(0.0f, (wmH - rowCtrlH) * 0.5f);

            if (wordmarkTex != 0 && wordmarkW > 0 && wordmarkH > 0) {
                ImGui::Image(static_cast<ImTextureID>(wordmarkTex),
                             ImVec2(static_cast<float>(wordmarkW), static_cast<float>(wordmarkH)));
            } else {
                ImGui::PushFont(nullptr, style.FontSizeBase * 1.45f);
                ImGui::TextColored(FatakdaTheme::kTextPrimary, "Fatakda v2");
                ImGui::PopFont();
            }

            ImGui::SameLine(0.0f, 14.0f);
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Presets");
            ImGui::PopFont();

            ImGui::SameLine(0.0f, 8.0f);
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            if (FatakdaTheme::BeginTealCombo("##PresetSelect", presetPreview, 165.0f)) {
                for (size_t i = 0; i < presets.size(); ++i) {
                    bool isSel = (selectedPresetIdx == static_cast<int>(i));
                    if (ImGui::Selectable(presets[i].name.c_str(), isSel)) {
                        if (applyPresetByIndex(static_cast<int>(i), nowTime, "Loaded")) {
                            presetPlaylist.clearActiveCue();
                        }
                    }
                    if (isSel) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                if (presets.empty()) {
                    ImGui::TextDisabled("(No saved presets yet)");
                }
                ImGui::EndCombo();
            }

            ImGui::SameLine();
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            if (FatakdaTheme::DrawColoredButton("Save", FatakdaTheme::kCobaltBlue, 52.0f, rowCtrlH)) {
                if (selectedPresetIdx >= 0 && selectedPresetIdx < static_cast<int>(presets.size())) {
                    std::string activeName = presets[static_cast<size_t>(selectedPresetIdx)].name;
                    PresetState snap = PresetManager::capture(audioEngine,
                                                              visualParams,
                                                              noiseRand1,
                                                              noiseRand2,
                                                              moodMachine,
                                                              autoColorEnabled,
                                                              modSystem,
                                                              mediaParams,
                                                              mediaLayer,
                                                              milkParams,
                                                              projectMLayer);
                    if (presetManager.savePreset(activeName, snap, selectedPresetIdx)) {
                        presetStatusMsg = "Saved '" + activeName + "'";
                    } else {
                        presetStatusMsg = "Save failed";
                    }
                    presetStatusUntil = nowTime + 3.0;
                } else {
                    std::snprintf(presetNameBuf, sizeof(presetNameBuf), "Preset %zu", presets.size() + 1);
                    openSavePresetModal = true;
                }
            }

            ImGui::SameLine();
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            if (FatakdaTheme::DrawColoredButton("Save as...", FatakdaTheme::kCobaltBlue, 76.0f, rowCtrlH)) {
                if (selectedPresetIdx >= 0 && selectedPresetIdx < static_cast<int>(presets.size())) {
                    std::snprintf(presetNameBuf, sizeof(presetNameBuf), "%s", presets[static_cast<size_t>(selectedPresetIdx)].name.c_str());
                } else {
                    std::snprintf(presetNameBuf, sizeof(presetNameBuf), "Preset %zu", presets.size() + 1);
                }
                openSavePresetModal = true;
            }

            ImGui::SameLine();
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            ImGui::BeginDisabled(selectedPresetIdx < 0);
            if (FatakdaTheme::DrawColoredButton("Delete", FatakdaTheme::kCrimsonRed, 58.0f, rowCtrlH)) {
                std::string delName = presets[static_cast<size_t>(selectedPresetIdx)].name;
                if (presetManager.deletePreset(selectedPresetIdx)) {
                    selectedPresetIdx = -1;
                    presetStatusMsg = "Deleted '" + delName + "'";
                } else {
                    presetStatusMsg = "Delete failed";
                }
                presetStatusUntil = nowTime + 3.0;
            }
            ImGui::EndDisabled();

            ImGui::SameLine();
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            if (FatakdaTheme::DrawColoredButton("Default", FatakdaTheme::kCobaltBlue, 64.0f, rowCtrlH)) {
                PresetManager::apply(PresetState{},
                                     audioEngine,
                                     minBpmVal,
                                     maxBpmVal,
                                     visualParams,
                                     noiseRand1,
                                     noiseRand2,
                                     moodMachine,
                                     autoColorEnabled,
                                     modSystem,
                                     mediaParams,
                                     mediaLayer,
                                     milkParams,
                                     lastAppliedPaletteGen,
                                     shaderFlash);
                modSystem.apply(visualParams, shaderFlash, effectiveParams, effectiveFlash);
                pendingPresetMediaApply = true;
                pendingPresetMediaPaths.clear();
                pendingMilkFolderApply = false;
                pendingMilkFolderPath.clear();
                pendingMilkPresetPath.clear();
                pendingMilkResetIdle = true;
                lastAppliedPaletteGen = 0;
                selectedPresetIdx = -1;
                {
                    std::string unusedInit;
                    bool unusedValid = false;
                    presetPlaylist.setAutoCycleEnabled(false, presetManager, unusedInit, unusedValid);
                    presetPlaylist.clearActiveCue();
                }
                presetStatusMsg = "Reset to default";
                presetStatusUntil = nowTime + 3.0;
            }

            ImGui::SameLine();
            ImGui::SetCursorPosY(headerStartY + ctrlOffsetY);
            {
                char revealBtnLabel[32];
                std::snprintf(revealBtnLabel, sizeof(revealBtnLabel), "%s##PresetReveal", kFileViewerName);
#ifdef _WIN32
                constexpr float kPresetRevealBtnW = 68.0f;
#else
                constexpr float kPresetRevealBtnW = 58.0f;
#endif
                if (FatakdaTheme::DrawColoredButton(revealBtnLabel, FatakdaTheme::kCobaltBlue, kPresetRevealBtnW, rowCtrlH)) {
                    RevealPresetInFileViewer(presetManager,
                                             selectedPresetIdx,
                                             selectedPresetIdx,
                                             presetStatusMsg,
                                             presetStatusUntil,
                                             nowTime);
                }
                if (ImGui::IsItemHovered()) {
                    if (selectedPresetIdx >= 0 && selectedPresetIdx < static_cast<int>(presets.size())) {
                        ImGui::SetTooltip("Show in %s: %s",
                                          kFileViewerName,
                                          presets[static_cast<size_t>(selectedPresetIdx)].path.c_str());
                    } else {
                        ImGui::SetTooltip("Open presets folder in %s: %s",
                                          kFileViewerName,
                                          presetManager.getDirectory().c_str());
                    }
                }
            }

            if (recStats.isRecording) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::SetCursorPosY(headerStartY + ctrlOffsetY + 2.0f);
                const int totalSec = static_cast<int>(std::floor(std::max(0.0, recStats.elapsedSeconds)));
                const int hrs = totalSec / 3600;
                const int mins = (totalSec % 3600) / 60;
                const int secs = totalSec % 60;
                if (hrs > 0) {
                    ImGui::TextColored(FatakdaTheme::kCrimsonRed, "[REC %d:%02d:%02d]", hrs, mins, secs);
                } else {
                    ImGui::TextColored(FatakdaTheme::kCrimsonRed, "[REC %02d:%02d]", mins, secs);
                }
            }

            if (presetPlaylist.isAutoCycleEnabled() && presetPlaylist.itemCount() > 0) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::SetCursorPosY(headerStartY + ctrlOffsetY + 2.0f);
                int cueDisplay = (presetPlaylist.activeItemIndex() >= 0) ? (presetPlaylist.activeItemIndex() + 1) : 1;
                std::string badgeRem = useMusicalPlaylist
                    ? (PresetPlaylist::formatCountdownBarsBeats(presetPlaylist.remainingBeats(activeBeatsPerBar), activeBeatsPerBar) + "b")
                    : PresetPlaylist::formatCountdownMMSS(presetPlaylist.remainingSeconds());
                ImGui::TextColored(FatakdaTheme::kEmeraldGreen,
                                   "[PLAYLIST %d/%d %s]",
                                   cueDisplay,
                                   presetPlaylist.itemCount(),
                                   badgeRem.c_str());
            } else if (!presetStatusMsg.empty() && nowTime < presetStatusUntil) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::SetCursorPosY(headerStartY + ctrlOffsetY + 2.0f);
                ImGui::TextColored(FatakdaTheme::kEmeraldGreen, "%s", presetStatusMsg.c_str());
            } else if (videoOutput.isActive()) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::SetCursorPosY(headerStartY + ctrlOffsetY + 2.0f);
                const bool live = !VideoOutput::supportsClientTracking() || videoOutput.hasClients();
                std::string upperBackend = VideoOutput::backendName();
                for (char& ch : upperBackend) {
                    ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                }
                ImGui::TextColored(live ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kTealAccent,
                                   live ? "[%s LIVE]" : "[%s]",
                                   upperBackend.c_str());
            }

            const float lastRightX = ImGui::GetItemRectMax().x;
            const float winRightX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            if (winRightX - lastRightX >= visBtnWidth + style.ItemSpacing.x) {
                ImGui::SameLine();
                ImGui::SetCursorScreenPos(ImVec2(winRightX - visBtnWidth,
                                                 ImGui::GetWindowPos().y + headerStartY + ctrlOffsetY));
            }
            const ImVec4 visBtnColor = isVisualizerOpen ? FatakdaTheme::kCrimsonRed : FatakdaTheme::kEmeraldGreen;
            if (FatakdaTheme::DrawColoredButton(isVisualizerOpen ? "Close Visualizer Window" : "Open Visualizer Window",
                                                visBtnColor, visBtnWidth, rowCtrlH)) {
                toggleVisualizerRequested = true;
            }

            ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), headerStartY + wmH + 3.0f));

            if (openSavePresetModal) {
                ImGui::OpenPopup("Save Preset");
                openSavePresetModal = false;
                focusPresetNameInput = true;
            }

            ImVec2 modalCenter = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(modalCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            if (ImGui::BeginPopupModal("Save Preset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Preset Name:");
                if (focusPresetNameInput) {
                    ImGui::SetKeyboardFocusHere();
                    focusPresetNameInput = false;
                }
                ImGui::SetNextItemWidth(260.0f);
                bool enterPressed = ImGui::InputText("##PresetNameInput",
                                                     presetNameBuf,
                                                     sizeof(presetNameBuf),
                                                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                std::string cleanPreview = PresetManager::sanitizeName(presetNameBuf);
                if (cleanPreview.empty()) {
                    ImGui::TextColored(FatakdaTheme::kCrimsonRed, "Enter a valid preset name.");
                } else {
                    ImGui::TextDisabled("File: %s.preset", cleanPreview.c_str());
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", presetManager.presetFilePathForName(cleanPreview).c_str());
                    }
                }
                const auto& curSources = mediaLayer.getSourcePaths();
                if (!curSources.empty()) {
                    ImGui::TextDisabled("Includes media: %zu source%s",
                                        curSources.size(),
                                        curSources.size() == 1 ? "" : "s");
                }
                if (!projectMLayer.activePresetName().empty() || !projectMLayer.folderPath().empty()) {
                    const char* milkLabel = !projectMLayer.activePresetName().empty()
                        ? projectMLayer.activePresetName().c_str()
                        : projectMLayer.folderPath().c_str();
                    ImGui::TextDisabled("Includes Milkdrop: %s", milkLabel);
                }

                ImGui::Spacing();
                ImGui::BeginDisabled(cleanPreview.empty());
                if (FatakdaTheme::DrawColoredButton("Save Preset", FatakdaTheme::kEmeraldGreen, 125.0f, 24.0f) ||
                    (enterPressed && !cleanPreview.empty())) {
                    PresetState snap = PresetManager::capture(audioEngine,
                                                              visualParams,
                                                              noiseRand1,
                                                              noiseRand2,
                                                              moodMachine,
                                                              autoColorEnabled,
                                                              modSystem,
                                                              mediaParams,
                                                              mediaLayer,
                                                              milkParams,
                                                              projectMLayer);
                    if (presetManager.savePreset(cleanPreview, snap, selectedPresetIdx)) {
                        presetStatusMsg = "Saved '" + cleanPreview + "'";
                    } else {
                        presetStatusMsg = "Save failed";
                    }
                    presetStatusUntil = nowTime + 3.0;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (FatakdaTheme::DrawColoredButton("Cancel", FatakdaTheme::kInsetDark, 125.0f, 24.0f) ||
                    ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }

        // Pill Tab Switcher (Controls | Preset Playlist | Record)
        {
            const ImVec4 controlsTabCol = (activeMainTab == 0) ? FatakdaTheme::kCobaltBlue : FatakdaTheme::kTabInactive;
            if (FatakdaTheme::DrawColoredButton("Controls", controlsTabCol, 86.0f, 22.0f, 6.0f, activeMainTab == 0)) {
                activeMainTab = 0;
            }
            ImGui::SameLine(0.0f, 8.0f);
            const ImVec4 playlistTabCol = (activeMainTab == 1) ? FatakdaTheme::kCobaltBlue : FatakdaTheme::kTabInactive;
            if (FatakdaTheme::DrawColoredButton("Preset Playlist", playlistTabCol, 124.0f, 22.0f, 6.0f, activeMainTab == 1)) {
                activeMainTab = 1;
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImVec4 recordTabCol = FatakdaTheme::kTabInactive;
            if (recStats.isRecording) {
                recordTabCol = FatakdaTheme::kCrimsonRed;
            } else if (activeMainTab == 2) {
                recordTabCol = FatakdaTheme::kCobaltBlue;
            }
            if (FatakdaTheme::DrawColoredButton("Record", recordTabCol, 86.0f, 22.0f, 6.0f, activeMainTab == 2)) {
                activeMainTab = 2;
            }
        }

        if (activeMainTab == 0) {
            // Main tab body: 2-column widescreen Controls dashboard
            const ImVec2 bodyAvail = ImGui::GetContentRegionAvail();
            constexpr float kMinBodyW = 960.0f;
            constexpr float kMinBodyH = 626.0f;
            const bool needScroll = (bodyAvail.x < kMinBodyW - 1.0f || bodyAvail.y < kMinBodyH - 1.0f);
            ImGuiWindowFlags bodyFlags = needScroll
                ? ImGuiWindowFlags_HorizontalScrollbar
                : (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

            if (ImGui::BeginChild("##ControlSections", bodyAvail, ImGuiChildFlags_None, bodyFlags)) {
                const float contentW = std::max(kMinBodyW, bodyAvail.x);
                const float contentH = std::max(kMinBodyH, bodyAvail.y);
                constexpr float kGap = 8.0f;
                const float leftColW = std::floor((contentW - kGap) * 0.625f);
                const float rightColW = contentW - kGap - leftColW;

                // =========================================================
                // LEFT COLUMN (Pattern Synthesis + Media + Milkdrop)
                // =========================================================
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                if (ImGui::BeginChild("##LeftColumn", ImVec2(leftColW, contentH), ImGuiChildFlags_None,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                    const float synthCardH = std::floor((contentH - kGap) * 0.635f);
                    const float bottomLeftH = contentH - kGap - synthCardH;

                    // 1. Top Synthesis Card (#6D676E): Pattern #1 | Colors | Pattern #2 + Mixer Row
                    if (FatakdaTheme::BeginCard("##SynthesisCard", ImVec2(leftColW, synthCardH))) {
                        const float synthAvailW = ImGui::GetContentRegionAvail().x;
                        const float synthAvailH = ImGui::GetContentRegionAvail().y;

                        const char* patternBasisNames[] = {
                            "noise.simplex",
                            "noise.perlin",
                            "fractal.fbm",
                            "fractal.multi.rigid",
                            "noise.voronoi",
                            "noise.voronoi.smooth",
                            "noise.voronoi.crackle",
                            "noise.checker"
                        };

                        constexpr float kColPanelW = 104.0f;
                        constexpr float kSubGap = 6.0f;
                        const float patW = std::floor((synthAvailW - kColPanelW - kSubGap * 2.0f) * 0.5f);
                        const float topRowH = std::max(242.0f, synthAvailH - 122.0f);

                        DrawPatternPanel("Pattern1", "Pattern #1",
                                         visualParams.bfg1, effectiveParams.bfg1, 0.0f,
                                         modSystem.modZoom1, modSystem.modSpeed1,
                                         noiseRand1, masterBeatCount, activeBeatsPerBar,
                                         tempoState.musicalClockActive, patternBasisNames,
                                         patW, topRowH);

                        ImGui::SameLine(0.0f, kSubGap);

                        // Center Colors Column (Shadows, Highlights, Psych!, Auto, Invert)
                        if (ImGui::BeginChild("##ColorsCol", ImVec2(kColPanelW, topRowH), ImGuiChildFlags_None,
                                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                            auto centerXFor = [&](float w) {
                                ImGui::SetCursorPosX(std::max(0.0f, (kColPanelW - w) * 0.5f));
                            };

                            ImGui::PushFont(nullptr, style.FontSizeBase * 1.15f);
                            const float colLblW = ImGui::CalcTextSize("Colors").x;
                            centerXFor(colLblW);
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Colors");
                            ImGui::PopFont();

                            ImGui::BeginDisabled(moodMachine.enabled);
                            constexpr float kSwatchW = 44.0f;
                            constexpr float kSwatchH = 36.0f;
                            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);

                            centerXFor(kSwatchW);
                            ImVec4 shadowCol(visualParams.twoTonr.color1[0],
                                             visualParams.twoTonr.color1[1],
                                             visualParams.twoTonr.color1[2], 1.0f);
                            if (ImGui::ColorButton("##ShadowSwatch", shadowCol,
                                                   ImGuiColorEditFlags_NoAlpha, ImVec2(kSwatchW, kSwatchH))) {
                                ImGui::OpenPopup("##ShadowPickerPopup");
                            }
                            if (ImGui::BeginPopup("##ShadowPickerPopup")) {
                                ImGui::ColorPicker3("##ShadowPicker", visualParams.twoTonr.color1,
                                                    ImGuiColorEditFlags_NoAlpha);
                                ImGui::EndPopup();
                            }
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.85f);
                            centerXFor(ImGui::CalcTextSize("Shadows").x);
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Shadows");
                            ImGui::PopFont();

                            centerXFor(kSwatchW);
                            ImVec4 highCol(visualParams.twoTonr.color2[0],
                                           visualParams.twoTonr.color2[1],
                                           visualParams.twoTonr.color2[2], 1.0f);
                            if (ImGui::ColorButton("##HighlightSwatch", highCol,
                                                   ImGuiColorEditFlags_NoAlpha, ImVec2(kSwatchW, kSwatchH))) {
                                ImGui::OpenPopup("##HighlightPickerPopup");
                            }
                            if (ImGui::BeginPopup("##HighlightPickerPopup")) {
                                ImGui::ColorPicker3("##HighlightPicker", visualParams.twoTonr.color2,
                                                    ImGuiColorEditFlags_NoAlpha);
                                ImGui::EndPopup();
                            }
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.85f);
                            centerXFor(ImGui::CalcTextSize("Highlights").x);
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Highlights");
                            ImGui::PopFont();

                            ImGui::PopStyleVar();
                            ImGui::EndDisabled();

                            constexpr float kColorBtnW = 78.0f;
                            centerXFor(kColorBtnW);
                            const ImVec4 psychCol = moodMachine.enabled ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue;
                            if (FatakdaTheme::DrawColoredButton("Psych!###MoodMachine", psychCol, kColorBtnW, 20.0f)) {
                                bool nextMood = !moodMachine.enabled;
                                if (nextMood) autoColorEnabled = false;
                                moodMachine.setEnabled(nextMood, visualParams.twoTonr.color1);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Tempo-synced high-contrast color morphing (Psych! mode)");
                            }
                            if (moodMachine.enabled) {
                                const char* moodSpeedLabels[] = { "1 Beat", "2 Beats", "1 Bar", "2 Bars" };
                                centerXFor(kColorBtnW);
                                ImGui::SetNextItemWidth(kColorBtnW);
                                ImGui::Combo("##MoodMorphSpeed", &moodMachine.morphBeatsChoice, moodSpeedLabels, 4);
                            }

                            centerXFor(kColorBtnW);
                            DrawAutoColorButton("AutoColor",
                                                autoColorEnabled,
                                                moodMachine,
                                                mediaLayer,
                                                visualParams.twoTonr,
                                                lastAppliedPaletteGen,
                                                kColorBtnW);

                            centerXFor(kColorBtnW);
                            const ImVec4 invCol = visualParams.twoTonr.invert
                                ? FatakdaTheme::kEmeraldGreen
                                : FatakdaTheme::kCobaltBlue;
                            if (FatakdaTheme::DrawColoredButton("Invert###InvertTones", invCol, kColorBtnW, 20.0f)) {
                                visualParams.twoTonr.invert = !visualParams.twoTonr.invert;
                            }
                        }
                        ImGui::EndChild();

                        ImGui::SameLine(0.0f, kSubGap);

                        DrawPatternPanel("Pattern2", "Pattern #2",
                                         visualParams.bfg2, effectiveParams.bfg2, 42.0f,
                                         modSystem.modZoom2, modSystem.modSpeed2,
                                         noiseRand2, masterBeatCount, activeBeatsPerBar,
                                         tempoState.musicalClockActive, patternBasisNames,
                                         synthAvailW - patW - kColPanelW - kSubGap * 2.0f, topRowH);

                        // Mixer & Tone Controls Row
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                        const char* mixModeNames[] = {
                            "Domain Warp (Distorted)",
                            "Alpha Crossfade",
                            "Add",
                            "Multiply",
                            "Screen",
                            "Overlay",
                            "Difference",
                            "Darken (Min)",
                            "Lighten (Max)"
                        };

                        constexpr float kPlainMixerW = 68.0f;
                        const float modTileW = std::floor((synthAvailW - kPlainMixerW * 2.0f - style.ItemSpacing.x * 5.0f) * 0.25f);
                        const float mixerRowStartX = ImGui::GetCursorPosX();

                        ImGui::AlignTextToFramePadding();
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Blend Mode :");
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(205.0f);
                        ImGui::Combo("##MixMode", &visualParams.modemixr.mode, mixModeNames, 9);

                        const float flashColX = mixerRowStartX + (modTileW + style.ItemSpacing.x) * 3.0f;
                        const float flashBtnW = 76.0f;
                        if (flashColX > ImGui::GetCursorPosX() + 4.0f) {
                            ImGui::SameLine();
                            ImGui::SetCursorPosX(flashColX + std::max(0.0f, (modTileW - flashBtnW) * 0.5f));
                        } else {
                            ImGui::SameLine();
                        }
                        const ImVec4 flashBtnCol = visualParams.transientFlashEnabled
                            ? FatakdaTheme::kEmeraldGreen
                            : FatakdaTheme::kCobaltBlue;
                        if (FatakdaTheme::DrawColoredButton("Flash###FlashToggle", flashBtnCol, flashBtnW, 21.0f)) {
                            visualParams.transientFlashEnabled = !visualParams.transientFlashEnabled;
                            if (!visualParams.transientFlashEnabled) {
                                shaderFlash = 0.0f;
                            }
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Onset brightness flare on transient attacks");
                        }

                        FatakdaUI::ModulatedKnobTile("Mix", "MixAmount", &visualParams.modemixr.mixAmount,
                                                     0.0f, 1.0f, 0.75f, "%.2f",
                                                     modSystem.modMixAmount, effectiveParams.modemixr.mixAmount,
                                                     modTileW, false, FatakdaTheme::kColTealU32,
                                                     "Blend / warp amount between Pattern #1 and Pattern #2 (double-click resets)", false);
                        ImGui::SameLine();
                        FatakdaUI::ModulatedKnobTile("Mid", "Midpoint", &visualParams.twoTonr.midpoint,
                                                     0.0f, 1.0f, 0.50f, "%.2f",
                                                     modSystem.modMidpoint, effectiveParams.twoTonr.midpoint,
                                                     modTileW, false, FatakdaTheme::kColTealU32,
                                                     "Tonal transition midpoint between Shadows and Highlights (double-click resets)", false);
                        ImGui::SameLine();
                        FatakdaUI::ModulatedKnobTile("Thresh", "Threshold", &visualParams.twoTonr.threshold,
                                                     0.0f, 1.0f, 0.35f, "%.2f",
                                                     modSystem.modThreshold, effectiveParams.twoTonr.threshold,
                                                     modTileW, false, FatakdaTheme::kColTealU32,
                                                     "0.0 = Smooth gradient | 1.0 = Hard stencil (double-click resets)", false);
                        ImGui::SameLine();
                        ImGui::BeginDisabled(!visualParams.transientFlashEnabled);
                        FatakdaUI::ModulatedKnobTile("Flash", "Flash", &visualParams.transientFlash,
                                                     0.0f, 1.5f, 0.6f, "%.2f",
                                                     modSystem.modFlash, effectiveFlash,
                                                     modTileW, false, FatakdaTheme::kColTealU32,
                                                     "Brightness flare intensity on detected transient hits (double-click resets)", false);
                        ImGui::EndDisabled();

                        FatakdaUI::KnobStyle tailKnob;
                        tailKnob.diameter = 34.0f;
                        tailKnob.cellWidth = kPlainMixerW;
                        tailKnob.accentColor = FatakdaTheme::kColTealU32;
                        ImGui::SameLine();
                        tailKnob.tooltip = "Visual evolution speed driven by incoming audio RMS (double-click resets)";
                        FatakdaUI::KnobFloat("RMS", "##AudioMod", &visualParams.audioRmsMod, 0.0f, 15.0f, 4.0f, "%.1fx", tailKnob);
                        ImGui::SameLine();
                        tailKnob.tooltip = "Continuous baseline animation drift speed (double-click resets)";
                        FatakdaUI::KnobFloat("Drift", "##BaseDrift", &visualParams.baseDrift, 0.0f, 2.0f, 0.25f, "%.2f", tailKnob);
                    }
                    FatakdaTheme::EndCard();

                    // 2. Bottom Left Row: Media Card | Milkdrop Card
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kGap);
                    const float mediaCardW = std::floor((leftColW - kGap) * 0.445f);
                    const float milkCardW = leftColW - kGap - mediaCardW;

                    // MEDIA CARD (#6D676E)
                    if (FatakdaTheme::BeginCard("##MediaCard", ImVec2(mediaCardW, bottomLeftH))) {
                        const bool hasMedia = mediaLayer.hasMedia();
                        const int itemCount = mediaLayer.getItemCount();
                        const float cardAvailW = ImGui::GetContentRegionAvail().x;

                        // Header
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 1.0f);
                        ImGui::PushFont(nullptr, style.FontSizeBase * 1.18f);
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Media");
                        ImGui::PopFont();
                        ImGui::SameLine();
                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                        if (hasMedia) {
                            std::string nameShort = mediaLayer.getCurrentFileName();
                            if (nameShort.size() > 22) nameShort = nameShort.substr(0, 19) + "...";
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "[%d/%d] %s",
                                               mediaLayer.getCurrentIndex() + 1, itemCount, nameShort.c_str());
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s (%dx%d)",
                                                  mediaLayer.getCurrentFileName().c_str(),
                                                  mediaLayer.getMediaWidth(),
                                                  mediaLayer.getMediaHeight());
                            }
                        } else {
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Drop Image / Video");
                        }
                        ImGui::PopFont();

                        // Row 1: Prev | Next | Shuffle | Cycle | Clear
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
                        ImGui::BeginDisabled(itemCount <= 1);
                        if (FatakdaTheme::DrawArrowStepButton("##MediaPrev", "Prev", false, false, -1, FatakdaTheme::kCobaltBlue, 52.0f, 21.0f)) {
                            pendingPrevMedia = true;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        if (FatakdaTheme::DrawArrowStepButton("##MediaNext", "Next", true, false, 1, FatakdaTheme::kCobaltBlue, 52.0f, 21.0f)) {
                            pendingNextMedia = true;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        if (FatakdaTheme::DrawColoredButton("Shuffle###MediaShuffle",
                                                            mediaParams.shuffle ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                            58.0f, 21.0f)) {
                            mediaParams.shuffle = !mediaParams.shuffle;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        const char* autoCycleModes[] = {
                            "Manual",
                            "1 bar",
                            "2 bars",
                            "4 bars",
                            "5s",
                            "10s"
                        };
                        ImGui::SetNextItemWidth(74.0f);
                        ImGui::Combo("##MediaCycle", &mediaParams.autoCycleMode, autoCycleModes, 6);
                        ImGui::EndDisabled();

                        ImGui::SameLine(0.0f, 4.0f);
                        ImGui::BeginDisabled(!hasMedia);
                        if (FatakdaTheme::DrawColoredButton("Clear##ClearMedia", FatakdaTheme::kCrimsonRed, 48.0f, 21.0f)) {
                            pendingClearMedia = true;
                        }
                        ImGui::EndDisabled();

                        // Row 2: LFO Axis + live scale/offset readout
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
                        const char* lfoAxisNames[] = { "LFO: Off", "LFO: X", "LFO: Y", "LFO: X & Y" };
                        ImGui::SetNextItemWidth(104.0f);
                        ImGui::Combo("##MediaLfoAxis", &mediaParams.lfoAxis, lfoAxisNames, 4);
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Tempo LFO travel axis");
                        }
                        ImGui::SameLine();
                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Size %.2fx | %+.2f, %+.2f",
                                           effectiveMediaScale, mediaOffsetX, mediaOffsetY);
                        ImGui::PopFont();

                        // Row 3: 5 rotary knobs evenly across Media card
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 7.0f);
                        const float mediaCellW = std::floor((cardAvailW - 2.0f * 4.0f) / 5.0f);
                        FatakdaUI::KnobStyle mediaOpt;
                        mediaOpt.diameter = 32.0f;
                        mediaOpt.cellWidth = mediaCellW;
                        mediaOpt.accentColor = FatakdaTheme::kColTealU32;

                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.88f);
                        mediaOpt.tooltip = "Centered base media scale (double-click resets)";
                        FatakdaUI::KnobFloat("Base Size", "##MediaBaseScale", &mediaParams.baseScale, 0.10f, 1.50f, 0.50f, "%.2fx", mediaOpt);
                        ImGui::SameLine(0.0f, 2.0f);
                        mediaOpt.tooltip = "Dual-stage RMS zoom smoothing (double-click resets)";
                        FatakdaUI::KnobFloat("Smoothing", "##MediaRmsSmooth", &mediaParams.rmsSmoothing, 0.0f, 1.0f, 0.65f, "%.2f", mediaOpt);
                        ImGui::SameLine(0.0f, 2.0f);
                        mediaOpt.tooltip = "Overlay alpha opacity (double-click resets)";
                        FatakdaUI::KnobFloat("Opacity", "##MediaOpacity", &mediaParams.opacity, 0.0f, 1.0f, 1.0f, "%.2f", mediaOpt);
                        ImGui::SameLine(0.0f, 2.0f);
                        mediaOpt.tooltip = "Transient AD Envelope zoom bounce depth (double-click resets)";
                        FatakdaUI::KnobFloat("Bounce", "##MediaBounceDepth", &mediaParams.bounceDepth, 0.0f, 1.50f, 0.35f, "%.2f", mediaOpt);
                        ImGui::SameLine(0.0f, 2.0f);
                        mediaOpt.tooltip = "Tempo LFO spatial travel distance (double-click resets)";
                        FatakdaUI::KnobFloat("LFO Travel", "##MediaLfoAmount", &mediaParams.lfoMoveAmount, 0.0f, 0.90f, 0.0f, "%.2f", mediaOpt);
                        ImGui::PopFont();
                    }
                    FatakdaTheme::EndCard();

                    ImGui::SameLine(0.0f, kGap);

                    // MILKDROP CARD (#6D676E)
                    if (FatakdaTheme::BeginCard("##MilkdropCard", ImVec2(milkCardW, bottomLeftH))) {
                        const int milkCount = projectMLayer.presetCount();
                        const float cardAvailW = ImGui::GetContentRegionAvail().x;

                        // Header Row: Milkdrop | Off/On | Folder | Tint | Clear | [count]
                        ImGui::PushFont(nullptr, style.FontSizeBase * 1.18f);
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Milkdrop");
                        ImGui::PopFont();
                        ImGui::SameLine(0.0f, 8.0f);
                        if (FatakdaTheme::DrawColoredButton(milkParams.enabled ? "On###MilkEnable" : "Off###MilkEnable",
                                                            milkParams.enabled ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCrimsonRed,
                                                            42.0f, 21.0f)) {
                            milkParams.enabled = !milkParams.enabled;
                        }
                        ImGui::SameLine(0.0f, 5.0f);
                        if (FatakdaTheme::DrawColoredButton("Folder", FatakdaTheme::kCobaltBlue, 56.0f, 21.0f)) {
                            std::string picked = projectMLayer.pickFolderDialog();
                            prevFrameTime = glfwGetTime();
                            if (!picked.empty()) {
                                pendingMilkResetIdle = false;
                                pendingMilkFolderApply = true;
                                pendingMilkFolderPath = picked;
                                pendingMilkPresetPath.clear();
                                milkParams.enabled = true;
                            }
                        }
                        ImGui::SameLine(0.0f, 5.0f);
                        if (FatakdaTheme::DrawColoredButton("Tint###MilkTint",
                                                            milkParams.tintTwoTonr ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                            44.0f, 21.0f)) {
                            milkParams.tintTwoTonr = !milkParams.tintTwoTonr;
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Tint Milkdrop using Shadows & Highlights colors");
                        }
                        ImGui::SameLine(0.0f, 5.0f);
                        ImGui::BeginDisabled(!projectMLayer.hasFolder() && milkCount == 0);
                        if (FatakdaTheme::DrawColoredButton("Clear##MilkClear", FatakdaTheme::kCrimsonRed, 48.0f, 21.0f)) {
                            pendingMilkFolderApply = false;
                            pendingMilkFolderPath.clear();
                            pendingMilkPresetPath.clear();
                            pendingMilkResetIdle = true;
                        }
                        ImGui::EndDisabled();
                        if (milkCount > 0) {
                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "[%d/%d]",
                                               projectMLayer.currentIndex() + 1, milkCount);
                            if (ImGui::IsItemHovered() && !projectMLayer.activePresetPath().empty()) {
                                ImGui::SetTooltip("%s", projectMLayer.activePresetName().c_str());
                            }
                            ImGui::PopFont();
                        }

                        // Row 1: Prev | Next | Shuffle | Soft/Hard | Beat Cycle
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
                        ImGui::BeginDisabled(milkCount == 0);
                        if (FatakdaTheme::DrawArrowStepButton("##MilkPrev", "Prev", false, false, -1, FatakdaTheme::kCobaltBlue, 52.0f, 21.0f)) {
                            pendingPrevMilk = true;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        if (FatakdaTheme::DrawArrowStepButton("##MilkNext", "Next", true, false, 1, FatakdaTheme::kCobaltBlue, 52.0f, 21.0f)) {
                            pendingNextMilk = true;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        if (FatakdaTheme::DrawColoredButton("Shuffle###MilkShuffle",
                                                            milkParams.shuffle ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                            58.0f, 21.0f)) {
                            milkParams.shuffle = !milkParams.shuffle;
                        }
                        ImGui::EndDisabled();

                        ImGui::SameLine(0.0f, 4.0f);
                        if (FatakdaTheme::DrawColoredButton(milkParams.hardCut ? "Hard###MilkCut" : "Soft###MilkCut",
                                                            milkParams.hardCut ? FatakdaTheme::kCrimsonRed : FatakdaTheme::kTealAccent,
                                                            46.0f, 21.0f)) {
                            milkParams.hardCut = !milkParams.hardCut;
                        }
                        if (ImGui::IsItemHovered()) {
                            const float eighthMs = MilkBeatCycleScheduler::eighthNoteSeconds(currentBpm, doubleTime) * 1000.0f;
                            ImGui::SetTooltip(milkParams.hardCut
                                                  ? "Hard Cut on beat"
                                                  : "Soft Cut: pre-beat transition (%.0f ms @ %.1f BPM)",
                                              eighthMs, ResolveModulationBpm(currentBpm, doubleTime));
                        }

                        ImGui::SameLine(0.0f, 4.0f);
                        const char* milkCycleModes[] = {
                            "Manual",
                            "1 bar",
                            "2 bars",
                            "4 bars",
                            "8 bars",
                            "16 bars"
                        };
                        ImGui::SetNextItemWidth(86.0f);
                        ImGui::Combo("##MilkCycle", &milkParams.autoCycleMode, milkCycleModes, 6);

                        {
                            const int cycleInterval = ProjectMLayer::autoCycleBeatsForMode(milkParams.autoCycleMode, activeBeatsPerBar);
                            const float eighthMs = MilkBeatCycleScheduler::eighthNoteSeconds(currentBpm, doubleTime) * 1000.0f;
                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            ImGui::AlignTextToFramePadding();
                            if (cycleInterval > 0) {
                                int step = tempoClock.displayStepForInterval(cycleInterval);
                                ImGui::TextColored(FatakdaTheme::kTextMuted, "%d/%db | 1/8:%.0fms", step, cycleInterval, eighthMs);
                            } else {
                                ImGui::TextColored(FatakdaTheme::kTextMuted, "1/8:%.0fms", eighthMs);
                            }
                            ImGui::PopFont();
                        }

                        // Row 2: Blend Mode + Layer Order (no Vizzie/BFG labels)
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
                        const float blendW = std::floor(cardAvailW * 0.43f);
                        ImGui::SetNextItemWidth(blendW);
                        ImGui::Combo("##MilkBlendMode", &milkParams.blendMode,
                                     ProjectMLayer::blendModeNames(), ProjectMLayer::kBlendModeCount);
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Milkdrop Blend Mode");
                        }

                        ImGui::SameLine(0.0f, 5.0f);
                        const char* layerOrderNames[] = {
                            "Pattern > Milk > Media",
                            "Pattern > Media > Milk",
                            "Milk > Pattern > Media",
                            "Milk > Media > Pattern"
                        };
                        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x));
                        ImGui::Combo("##MilkLayerOrder", &milkParams.layerOrder, layerOrderNames, 4);

                        // Row 3: Centered Opacity & Beat Sens. + compact active preset line
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 7.0f);
                        constexpr float kMilkCellW = 92.0f;
                        const float pairW = kMilkCellW * 2.0f + 18.0f;
                        if (cardAvailW > pairW) {
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cardAvailW - pairW) * 0.5f);
                        }
                        FatakdaUI::KnobStyle milkOpt;
                        milkOpt.diameter = 34.0f;
                        milkOpt.cellWidth = kMilkCellW;
                        milkOpt.accentColor = FatakdaTheme::kColTealU32;
                        milkOpt.tooltip = "Blend mix amount between Procedural Pattern and Milkdrop (double-click resets)";
                        FatakdaUI::KnobFloat("Opacity", "##MilkOpacity", &milkParams.opacity, 0.0f, 1.0f, 0.65f, "%.2f", milkOpt);
                        ImGui::SameLine(0.0f, 18.0f);
                        milkOpt.tooltip = "Milkdrop FFT beat reaction sensitivity (double-click resets)";
                        FatakdaUI::KnobFloat("Beat Sens.", "##MilkBeatSens", &milkParams.beatSensitivity, 0.1f, 2.0f, 1.0f, "%.2f", milkOpt);

                        if (milkCount > 0 && !projectMLayer.activePresetName().empty()) {
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            std::string pName = projectMLayer.activePresetName();
                            if (pName.size() > 46) pName = pName.substr(0, 43) + "...";
                            const float tw = ImGui::CalcTextSize(pName.c_str()).x;
                            if (cardAvailW > tw) {
                                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cardAvailW - tw) * 0.5f);
                            }
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "%s", pName.c_str());
                            ImGui::PopFont();
                        }
                    }
                    FatakdaTheme::EndCard();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();

                ImGui::SameLine(0.0f, kGap);

                // =========================================================
                // RIGHT COLUMN (Audio/LPF/Beat | AD/LFO/RMS | Syphon/Preview)
                // =========================================================
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                if (ImGui::BeginChild("##RightColumn", ImVec2(rightColW, contentH), ImGuiChildFlags_None,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                    const float audioCardH = std::floor((contentH - kGap * 2.0f) * 0.422f);
                    const float modCardH = std::floor((contentH - kGap * 2.0f) * 0.276f);
                    const float syphonCardH = contentH - kGap * 2.0f - audioCardH - modCardH;

                    // 1. TOP CARD: Audio Input, LP Filter, Transient & Beat (#6D676E)
                    if (FatakdaTheme::BeginCard("##AudioCard", ImVec2(rightColW, audioCardH))) {
                        const float availW = ImGui::GetContentRegionAvail().x;
                        const float availH = ImGui::GetContentRegionAvail().y;
                        constexpr float kSubGap = 6.0f;
                        const float row1H = 72.0f;
                        const float row2H = 82.0f;
                        const float row3H = std::max(72.0f, availH - row1H - row2H - kSubGap * 2.0f);

                        // Row 1: Device + Sample Rate/Buffer/Refresh | RMS Meter | Oscillator
                        if (FatakdaTheme::BeginInsetPanel("##AudioTopInset", ImVec2(availW, row1H))) {
                            const float inW = ImGui::GetContentRegionAvail().x;
                            const float inH = ImGui::GetContentRegionAvail().y;
                            const float devGroupW = std::floor(inW * 0.62f);
                            constexpr float kMeterW = 14.0f;

                            ImGui::BeginGroup();
                            std::string previewText = "No devices detected";
                            if (selectedDeviceIdx >= 0 && selectedDeviceIdx < static_cast<int>(devices.size())) {
                                previewText = devices[selectedDeviceIdx].name;
                            }
                            ImGui::SetNextItemWidth(devGroupW);
                            if (ImGui::BeginCombo("##InputDevice", previewText.c_str())) {
                                for (size_t i = 0; i < devices.size(); ++i) {
                                    bool isSelected = (selectedDeviceIdx == static_cast<int>(i));
                                    std::string label = devices[i].name + " [" +
                                                        std::to_string(devices[i].maxInputChannels) + " ch]" +
                                                        (devices[i].isDefault ? " (Default)" : "");
                                    if (ImGui::Selectable(label.c_str(), isSelected)) {
                                        selectedDeviceIdx = static_cast<int>(i);
                                        audioEngine.startStream(devices[selectedDeviceIdx].id);
                                        audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                    }
                                    if (isSelected) ImGui::SetItemDefaultFocus();
                                }
                                ImGui::EndCombo();
                            }

                            const double sampleRates[] = { 48000.0, 44100.0, 88200.0, 96000.0, 192000.0 };
                            const char* sampleRateLabels[] = {
                                "48,000 Hz (Studio)", "44,100 Hz (CD)", "88,200 Hz", "96,000 Hz (Hi-Res)", "192,000 Hz"
                            };
                            const unsigned long bufferSizes[] = { 64, 128, 256, 512, 1024, 2048 };
                            const char* bufferSizeLabels[] = {
                                "64 frames", "128 frames", "256 frames", "512 frames", "1024 frames", "2048 frames"
                            };

                            double currentSR = audioEngine.getSampleRate();
                            char srPreview[32];
                            snprintf(srPreview, sizeof(srPreview), "%.0fkHz", currentSR / 1000.0);
                            const float srW = 68.0f;
                            const float bufW = 68.0f;
                            const float statusBtnW = 30.0f;
                            const float refW = std::max(56.0f, devGroupW - srW - bufW - statusBtnW - 12.0f);

                            ImGui::SetNextItemWidth(srW);
                            if (ImGui::BeginCombo("##SampleRate", srPreview)) {
                                for (int i = 0; i < 5; ++i) {
                                    bool isSelected = (currentSR == sampleRates[i]);
                                    if (ImGui::Selectable(sampleRateLabels[i], isSelected)) {
                                        audioEngine.setSampleRate(sampleRates[i]);
                                        audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                    }
                                    if (isSelected) ImGui::SetItemDefaultFocus();
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine(0.0f, 4.0f);
                            unsigned long currentBuf = audioEngine.getBufferSize();
                            char bufPreview[32];
                            snprintf(bufPreview, sizeof(bufPreview), "%lu fr", currentBuf);
                            ImGui::SetNextItemWidth(bufW);
                            if (ImGui::BeginCombo("##BufferSize", bufPreview)) {
                                for (int i = 0; i < 6; ++i) {
                                    bool isSelected = (currentBuf == bufferSizes[i]);
                                    if (ImGui::Selectable(bufferSizeLabels[i], isSelected)) {
                                        audioEngine.setBufferSize(bufferSizes[i]);
                                        audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                    }
                                    if (isSelected) ImGui::SetItemDefaultFocus();
                                }
                                ImGui::EndCombo();
                            }
                            if (ImGui::IsItemHovered()) {
                                double latencyMs = (static_cast<double>(currentBuf) / currentSR) * 1000.0;
                                ImGui::SetTooltip("Buffer: %lu frames (~%.1f ms latency)", currentBuf, latencyMs);
                            }
                            ImGui::SameLine(0.0f, 4.0f);
                            if (FatakdaTheme::DrawColoredButton("Refresh", FatakdaTheme::kCobaltBlue, refW, 21.0f)) {
                                const std::string curDevName = (audioEngine.getCurrentDeviceId() >= 0)
                                    ? audioEngine.getCurrentDeviceName()
                                    : "";
                                devices = audioEngine.refreshInputDevices();
                                selectedDeviceIdx = AudioSettingsManager::findDeviceIndex(devices, curDevName);
                            }
                            ImGui::SameLine(0.0f, 4.0f);
                            const bool isAudioRunning = audioEngine.isRunning();
                            if (FatakdaTheme::DrawColoredButton(isAudioRunning ? "On###AudioRun" : "Off###AudioRun",
                                                                isAudioRunning ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCrimsonRed,
                                                                statusBtnW, 21.0f)) {
                                if (isAudioRunning) {
                                    audioEngine.stopStream();
                                } else if (selectedDeviceIdx >= 0 && selectedDeviceIdx < static_cast<int>(devices.size())) {
                                    audioEngine.startStream(devices[selectedDeviceIdx].id);
                                }
                            }
                            ImGui::EndGroup();

                            ImGui::SameLine(0.0f, 6.0f);
                            FatakdaTheme::DrawVerticalRmsMeter(smoothedRms, peakHold, kMeterW, inH);
                            ImGui::SameLine(0.0f, 6.0f);
                            const float oscW = std::max(60.0f, ImGui::GetContentRegionAvail().x);
                            FatakdaTheme::DrawOscilloscopeBox(waveformData.data(),
                                                              static_cast<int>(waveformData.size()),
                                                              oscW, inH);
                        }
                        FatakdaTheme::EndInsetPanel();

                        // Row 2: LP Filter + Cutoff | Onset SD + Min Flux + Noise dB
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kSubGap);
                        const float lpfInsetW = std::floor((availW - kSubGap) * 0.39f);
                        const float onsetInsetW = availW - kSubGap - lpfInsetW;

                        if (FatakdaTheme::BeginInsetPanel("##LPFInset", ImVec2(lpfInsetW, row2H))) {
                            bool filterEnabled = audioEngine.isFilterEnabled();
                            const float lpfAvailW = ImGui::GetContentRegionAvail().x;
                            const float lpfBtnW = 74.0f;
                            const float cutCellW = std::max(58.0f, lpfAvailW - lpfBtnW - 6.0f);

                            const float savedY = ImGui::GetCursorPosY();
                            ImGui::SetCursorPosY(savedY + 20.0f);
                            if (FatakdaTheme::DrawColoredButton("LP Filter###LPFToggle",
                                                                filterEnabled ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                                lpfBtnW, 24.0f)) {
                                filterEnabled = !filterEnabled;
                                audioEngine.setFilterEnabled(filterEnabled);
                                audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip(filterEnabled
                                                      ? "Pre-detection Low-Pass Filter: ON (24 dB/Oct kick & bass isolation)"
                                                      : "Pre-detection Low-Pass Filter: OFF (Full spectrum input)");
                            }

                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::SetCursorPosY(savedY);
                            ImGui::BeginDisabled(!filterEnabled);
                            float cutoff = audioEngine.getFilterCutoff();
                            FatakdaUI::KnobStyle lpfKnobOpt;
                            lpfKnobOpt.diameter = 32.0f;
                            lpfKnobOpt.cellWidth = cutCellW;
                            lpfKnobOpt.logarithmic = true;
                            lpfKnobOpt.accentColor = FatakdaTheme::kColTealU32;
                            lpfKnobOpt.tooltip = "Low-pass cutoff frequency (40 - 800 Hz; double-click resets)";
                            if (FatakdaUI::KnobFloat("Cutoff", "##FilterCutoff", &cutoff, 40.0f, 800.0f, 180.0f, "%.0fHz", lpfKnobOpt)) {
                                audioEngine.setFilterCutoff(cutoff);
                                audioSettingsMgr.markDirty(nowTime);
                            }
                            ImGui::EndDisabled();
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kSubGap);

                        if (FatakdaTheme::BeginInsetPanel("##OnsetInset", ImVec2(onsetInsetW, row2H))) {
                            const float onsetAvailW = ImGui::GetContentRegionAvail().x;
                            const float cellW = std::floor((onsetAvailW - 8.0f) / 3.0f);
                            FatakdaUI::KnobStyle sensOpt;
                            sensOpt.diameter = 32.0f;
                            sensOpt.cellWidth = cellW;
                            sensOpt.accentColor = FatakdaTheme::kColAmberU32;

                            sensOpt.tooltip = "Onset Sensitivity (Std Devs above mean; double-click resets)";
                            if (FatakdaUI::KnobFloat("Onset SD", "##OnsetThreshold", &onsetThreshold, 0.01f, 1.5f, 0.10f, "%.2f", sensOpt)) {
                                audioEngine.setOnsetThreshold(static_cast<double>(onsetThreshold));
                                audioSettingsMgr.markDirty(nowTime);
                            }
                            ImGui::SameLine(0.0f, 4.0f);
                            sensOpt.tooltip = "Minimum Spectral Flux Gate (double-click resets)";
                            if (FatakdaUI::KnobFloat("Min Flux", "##MinFluxThreshold", &onsetThresholdMin, 0.1f, 20.0f, 5.0f, "%.1f", sensOpt)) {
                                audioEngine.setOnsetThresholdMin(static_cast<double>(onsetThresholdMin));
                                audioSettingsMgr.markDirty(nowTime);
                            }
                            ImGui::SameLine(0.0f, 4.0f);
                            sensOpt.tooltip = "Noise Cancellation Floor in dB (double-click resets)";
                            if (FatakdaUI::KnobFloat("Noise dB", "##NoiseCancellation", &noiseCancellation, -90.0f, -30.0f, -74.0f, "%.0fdB", sensOpt)) {
                                audioEngine.setNoiseCancellationThreshold(static_cast<double>(noiseCancellation));
                                audioSettingsMgr.markDirty(nowTime);
                            }
                        }
                        FatakdaTheme::EndInsetPanel();

                        // Row 3: T badge + Beat pill + Tempo Source | Dynamic Mode Controls | Rate & Reset/Align
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kSubGap);
                        if (FatakdaTheme::BeginInsetPanel("##BeatInset", ImVec2(availW, row3H))) {
                            const float beatAvailW = ImGui::GetContentRegionAvail().x;
                            const float topY = ImGui::GetCursorPosY();
                            constexpr float kCol1W = 124.0f;
                            constexpr float kCol3W = 58.0f;
                            const float col2W = std::max(120.0f, beatAvailW - kCol1W - kCol3W - 12.0f);

                            // Column 1: [T] + [Beat/Bar Pill] above [Tempo Source]
                            ImGui::BeginGroup();
                            ImGui::SetCursorPosY(topY + 2.0f);
                            FatakdaTheme::DrawTransientBadge(visualTransientIntensity, 16.0f,
                                                             modSystem.adEnvelope.lockoutRemaining * 1000.0f,
                                                             acceptedTransientCount,
                                                             audioEngine.getOnsetCount());

                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::SetCursorPosY(topY + 2.0f);
                            char beatSubBuf[32] = "";
                            char beatTipBuf[192] = "";
                            if (tempoState.musicalClockActive) {
                                std::snprintf(beatSubBuf, sizeof(beatSubBuf), "Bar %d.%d",
                                              tempoState.currentBar, tempoState.beatInBar);
                                const char* modeLabel = (tempoState.mode == TempoSourceMode::Manual) ? "Manual" :
                                                        (tempoState.mode == TempoSourceMode::Link) ? "Ableton Link" : "MIDI Clock";
                                const char* statusWord = (tempoState.mode == TempoSourceMode::Manual) ? "Running" :
                                                         (tempoState.locked ? (tempoState.dawPlaying ? "Synced" : "Freewheel")
                                                                            : "Freewheel");
                                std::snprintf(beatTipBuf, sizeof(beatTipBuf),
                                              "%s (%s) | %.1f BPM (%d/%d) | Bar %d.%d",
                                              modeLabel, statusWord,
                                              tempoState.displayQuarterBpm,
                                              tempoState.timeSig.numerator, tempoState.timeSig.denominator,
                                              tempoState.currentBar, tempoState.beatInBar);
                            } else {
                                const int twoBarBeats = NoiseLayerRandomizer::twoBarBeatCount(activeBeatsPerBar);
                                std::snprintf(beatTipBuf, sizeof(beatTipBuf),
                                              "Auto (BTT) | BPM: %.1f (Raw: %.1f, Cert: %.0f%%) | 2-Bar Step: %d/%d",
                                              tempoState.displayQuarterBpm, tempoState.rawBpm,
                                              tempoState.tempoCertainty * 100.0f,
                                              tempoClock.displayStepForInterval(twoBarBeats), twoBarBeats);
                            }
                            FatakdaTheme::DrawBeatIndicatorBox(visualBeatIntensity,
                                                               tempoState.displayQuarterBpm,
                                                               tempoState.isDoubleTime,
                                                               tempoState.isHalved,
                                                               82.0f, 36.0f,
                                                               tempoState.musicalClockActive ? beatSubBuf : nullptr,
                                                               beatTipBuf);

                            ImGui::SetCursorPosY(topY + 42.0f);
                            int modeIdx = static_cast<int>(tempoClock.mode());
                            const char* tempoModeLabels[] = { "Auto (BTT)", "Manual", "Link", "MIDI Clock" };
                            ImGui::SetNextItemWidth(kCol1W);
                            if (ImGui::Combo("##TempoSource", &modeIdx, tempoModeLabels, 4)) {
                                tempoClock.setMode(static_cast<TempoSourceMode>(modeIdx), audioEngine, linkSync);
                                audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Tempo Source (Auto BTT, Manual, Ableton Link, or MIDI Clock)\nNon-Auto modes bypass BTT beat tracking while keeping transient detection active.");
                            }
                            ImGui::EndGroup();

                            ImGui::SameLine(0.0f, 6.0f);

                            // Column 2: Dynamic controls per Tempo Source
                            ImGui::SetCursorPosY(topY);
                            if (ImGui::BeginChild("##TempoCol2", ImVec2(col2W, 0.0f), ImGuiChildFlags_None,
                                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                                auto drawTimeSignatureControls = [&](bool showBadge, const char* badgeText, ImVec4 badgeCol) {
                                    TimeSignature ts = tempoClock.timeSignature();
                                    static constexpr const char* kNumLabels[] = {
                                        "1", "2", "3", "4", "5", "6", "7", "8",
                                        "9", "10", "11", "12", "13", "14", "15", "16"
                                    };
                                    static constexpr int kDens[] = { 2, 4, 8, 16 };
                                    static constexpr const char* kDenLabels[] = { "2", "4", "8", "16" };
                                    int numIdx = std::clamp(ts.numerator - 1, 0, 15);
                                    int denIdx = 1;
                                    for (int d = 0; d < 4; ++d) {
                                        if (kDens[d] == ts.denominator) {
                                            denIdx = d;
                                            break;
                                        }
                                    }

                                    if (col2W >= 188.0f) {
                                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.85f);
                                        ImGui::AlignTextToFramePadding();
                                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Sig");
                                        ImGui::PopFont();
                                        ImGui::SameLine(0.0f, 4.0f);
                                    }
                                    ImGui::SetNextItemWidth(42.0f);
                                    if (ImGui::Combo("##TimeSigNum", &numIdx, kNumLabels, 16)) {
                                        tempoClock.setTimeSignature(numIdx + 1, kDens[denIdx]);
                                        audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                    }
                                    ImGui::SameLine(0.0f, 3.0f);
                                    ImGui::AlignTextToFramePadding();
                                    ImGui::TextColored(FatakdaTheme::kTextMuted, "/");
                                    ImGui::SameLine(0.0f, 3.0f);
                                    ImGui::SetNextItemWidth(42.0f);
                                    if (ImGui::Combo("##TimeSigDen", &denIdx, kDenLabels, 4)) {
                                        tempoClock.setTimeSignature(numIdx + 1, kDens[denIdx]);
                                        audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                    }
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Time signature (%d/%d): drives bars, 2-bar switches, Link quantum & MIDI ticks",
                                                          numIdx + 1, kDens[denIdx]);
                                    }
                                    if (showBadge && ImGui::GetContentRegionAvail().x >= 36.0f) {
                                        ImGui::SameLine(0.0f, 6.0f);
                                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                                        ImGui::AlignTextToFramePadding();
                                        ImGui::TextColored(badgeCol, "%s", badgeText);
                                        ImGui::PopFont();
                                    }
                                };

                                if (tempoClock.mode() == TempoSourceMode::AutoBtt) {
                                    FatakdaUI::KnobStyle bpmOpt;
                                    bpmOpt.diameter = 29.0f;
                                    bpmOpt.cellWidth = std::max(54.0f, std::floor((col2W - 6.0f) * 0.5f));
                                    bpmOpt.accentColor = FatakdaTheme::kColTealU32;
                                    bpmOpt.tooltip = "Minimum tempo tracker search BPM (double-click resets to 50)";
                                    if (FatakdaUI::KnobFloat("Min BPM", "##MinBPM", &minBpmVal, 40.0f, 260.0f, 50.0f, "%.0f", bpmOpt)) {
                                        if (minBpmVal > maxBpmVal - 5.0f) minBpmVal = maxBpmVal - 5.0f;
                                        audioEngine.setTempoRange(static_cast<double>(minBpmVal), static_cast<double>(maxBpmVal));
                                    }
                                    ImGui::SameLine(0.0f, 6.0f);
                                    bpmOpt.tooltip = "Maximum tempo tracker search BPM (double-click resets to 200)";
                                    if (FatakdaUI::KnobFloat("Max BPM", "##MaxBPM", &maxBpmVal, 40.0f, 260.0f, 200.0f, "%.0f", bpmOpt)) {
                                        if (maxBpmVal < minBpmVal + 5.0f) maxBpmVal = minBpmVal + 5.0f;
                                        audioEngine.setTempoRange(static_cast<double>(minBpmVal), static_cast<double>(maxBpmVal));
                                    }
                                } else if (tempoClock.mode() == TempoSourceMode::Manual) {
                                    ImGui::SetCursorPosY(8.0f);
                                    float manualBpmVal = tempoClock.manualBpm();
                                    constexpr float kTapW = 46.0f;
                                    ImGui::SetNextItemWidth(std::max(72.0f, col2W - kTapW - 4.0f));
                                    if (ImGui::DragFloat("##ManualBpm", &manualBpmVal, 0.25f, kMinManualBpm, kMaxManualBpm, "%.1f BPM")) {
                                        tempoClock.setManualBpm(manualBpmVal);
                                        audioSettingsMgr.markDirty(nowTime);
                                    }
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Drag horizontally or double-click / Cmd+click to type exact BPM (20 - 300)");
                                    }
                                    ImGui::SameLine(0.0f, 4.0f);
                                    if (FatakdaTheme::DrawColoredButton("Tap##TapTempo", FatakdaTheme::kCobaltBlue, kTapW, 21.0f)) {
                                        tempoClock.tapTempo();
                                        audioSettingsMgr.markDirty(nowTime);
                                    }
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Tap repeatedly to set manual tempo and align beat");
                                    }

                                    ImGui::SetCursorPosY(40.0f);
                                    drawTimeSignatureControls(true, "BYPASS", FatakdaTheme::kTealAccent);
                                } else if (tempoClock.mode() == TempoSourceMode::Link) {
                                    ImGui::SetCursorPosY(8.0f);
                                    char linkStatus[48];
                                    ImVec4 linkCol = FatakdaTheme::kAmberGold;
                                    if (tempoState.linkPeers > 0) {
                                        if (tempoState.dawPlaying) {
                                            std::snprintf(linkStatus, sizeof(linkStatus), "LINK (%zu) PLAY", tempoState.linkPeers);
                                            linkCol = FatakdaTheme::kEmeraldGreen;
                                        } else {
                                            std::snprintf(linkStatus, sizeof(linkStatus), "LINK (%zu) FREE", tempoState.linkPeers);
                                            linkCol = FatakdaTheme::kTealAccent;
                                        }
                                    } else {
                                        std::snprintf(linkStatus, sizeof(linkStatus), "WAIT (FREE)");
                                    }
                                    ImGui::AlignTextToFramePadding();
                                    ImGui::TextColored(linkCol, "%s", linkStatus);
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip(tempoState.linkPeers > 0
                                                              ? "Ableton Link active (%zu peer%s); continues freewheeling if transport stops"
                                                              : "Waiting for Ableton Link peers (freewheeling at last known BPM)",
                                                          tempoState.linkPeers,
                                                          tempoState.linkPeers == 1 ? "" : "s");
                                    }

                                    ImGui::SetCursorPosY(40.0f);
                                    drawTimeSignatureControls(false, "", FatakdaTheme::kTextMuted);
                                } else { // MidiClock
                                    ImGui::SetCursorPosY(8.0f);
                                    std::string midiPreview = midiClockInput.selectedSourceName();
                                    if (midiPreview.empty()) {
                                        midiPreview = MidiClockInput::supportsVirtualPort()
                                            ? "Fatakda v2 Clock In"
                                            : (midiSources.empty() ? "No MIDI In" : "Select MIDI");
                                    }
                                    static bool midiComboWasOpen = false;
                                    ImGui::SetNextItemWidth(col2W);
                                    const bool comboOpen = ImGui::BeginCombo("##MidiClockSource", midiPreview.c_str());
                                    if (comboOpen && !midiComboWasOpen) {
                                        midiSources = midiClockInput.refreshSources();
                                    }
                                    midiComboWasOpen = comboOpen;
                                    if (comboOpen) {
                                        for (size_t i = 0; i < midiSources.size(); ++i) {
                                            const bool isSel = (midiSources[i].name == midiClockInput.selectedSourceName());
                                            std::string lbl = midiSources[i].isVirtual
                                                ? (midiSources[i].name + " (Virtual)")
                                                : midiSources[i].name;
                                            if (ImGui::Selectable(lbl.c_str(), isSel)) {
                                                midiClockInput.selectSourceByName(midiSources[i].name);
                                                audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                            }
                                            if (isSel) ImGui::SetItemDefaultFocus();
                                        }
                                        if (midiSources.empty()) {
                                            ImGui::TextDisabled("(No MIDI inputs found)");
                                        }
                                        ImGui::EndCombo();
                                    }
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Select MIDI Clock input source (0xF8 / Start / Stop / SPP)");
                                    }

                                    ImGui::SetCursorPosY(40.0f);
                                    const char* midiBadge = tempoState.locked ? "LOCK" : "FREE";
                                    ImVec4 midiBadgeCol = tempoState.locked ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kAmberGold;
                                    drawTimeSignatureControls(true, midiBadge, midiBadgeCol);
                                }
                            }
                            ImGui::EndChild();

                            ImGui::SameLine(0.0f, 6.0f);

                            // Column 3: Rate multiplier + Reset / Align Beat 1
                            ImGui::SetCursorPosY(topY + 8.0f);
                            ImGui::BeginGroup();
                            const float beatBtnW = std::max(54.0f, ImGui::GetContentRegionAvail().x);
                            if (tempoClock.mode() == TempoSourceMode::AutoBtt) {
                                const bool isDbl = audioEngine.isDoubleTimeEnabled();
                                if (FatakdaTheme::DrawColoredButton("2x###DoubleTime",
                                                                    isDbl ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                                    beatBtnW, 21.0f)) {
                                    audioEngine.setDoubleTimeEnabled(!isDbl);
                                }
                                if (FatakdaTheme::DrawColoredButton("Reset##ResetTracker", FatakdaTheme::kCobaltBlue, beatBtnW, 21.0f)) {
                                    tempoClock.resetAll(audioEngine);
                                    mediaLayer.resetCycleCounters();
                                    projectMLayer.resetCycleCounters();
                                }
                            } else {
                                const int rc = tempoClock.rateChoice();
                                const char* rateLabel = (rc == 0) ? "1/2x###TempoRate" :
                                                        (rc == 2) ? "2x###TempoRate" : "1x###TempoRate";
                                const ImVec4 rateCol = (rc == 1) ? FatakdaTheme::kCobaltBlue : FatakdaTheme::kEmeraldGreen;
                                if (FatakdaTheme::DrawColoredButton(rateLabel, rateCol, beatBtnW, 21.0f)) {
                                    int nextRc = (rc == 1) ? 2 : (rc == 2 ? 0 : 1);
                                    tempoClock.setRateChoice(nextRc, audioEngine);
                                    audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                }
                                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                                    tempoClock.setRateChoice(1, audioEngine);
                                    audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                                }
                                if (ImGui::IsItemHovered()) {
                                    ImGui::SetTooltip("Beat rate multiplier (click to cycle 1x / 2x / 1/2x; right-click resets to 1x)");
                                }

                                if (FatakdaTheme::DrawColoredButton("Align##ResetTracker", FatakdaTheme::kCobaltBlue, beatBtnW, 21.0f)) {
                                    tempoClock.resetAll(audioEngine);
                                    mediaLayer.resetCycleCounters();
                                    projectMLayer.resetCycleCounters();
                                }
                                if (ImGui::IsItemHovered()) {
                                    ImGui::SetTooltip("Snap Bar 1, Beat 1 to right now and reset cycle counters");
                                }
                            }
                            ImGui::EndGroup();
                        }
                        FatakdaTheme::EndInsetPanel();
                    }
                    FatakdaTheme::EndCard();

                    // 2. MIDDLE CARD: Modulators (AD Envelope | LFO | Audio RMS) (#6D676E)
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kGap);
                    if (FatakdaTheme::BeginCard("##ModCard", ImVec2(rightColW, modCardH))) {
                        const float availW = ImGui::GetContentRegionAvail().x;
                        const float availH = ImGui::GetContentRegionAvail().y;
                        constexpr float kSubGap = 6.0f;
                        const float adW = std::floor((availW - kSubGap * 2.0f) * 0.375f);
                        const float lfoW = std::floor((availW - kSubGap * 2.0f) * 0.285f);
                        const float rmsW = availW - kSubGap * 2.0f - adW - lfoW;

                        // Box 1: AD Envelope
                        if (FatakdaTheme::BeginInsetPanel("##ADInset", ImVec2(adW, availH))) {
                            const float boxStartY = ImGui::GetCursorPosY();
                            const float boxW = ImGui::GetContentRegionAvail().x;
                            const float boxH = ImGui::GetContentRegionAvail().y;
                            ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
                            const float hW = ImGui::CalcTextSize("AD Envelope").x;
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (boxW - hW) * 0.5f));
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "AD Envelope");
                            ImGui::PopFont();

                            FatakdaUI::KnobStyle adOpt;
                            adOpt.diameter = 30.0f;
                            adOpt.cellWidth = 58.0f;
                            adOpt.accentColor = FatakdaTheme::kColAmberU32;
                            adOpt.tooltip = "AD Envelope Attack Time (1 - 80 ms; double-click resets)";
                            FatakdaUI::KnobFloat("Attack", "##ADAttack", &modSystem.adEnvelope.attackTime, 0.001f, 0.080f, 0.012f, "%.3fs", adOpt);

                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::BeginGroup();
                            const float decayComboW = std::max(64.0f, ImGui::GetContentRegionAvail().x);
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.85f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Decay");
                            ImGui::PopFont();
                            const char* decayBeatsOptions[] = { "1/4 Beat", "1/2 Beat", "1 Beat", "2 Beats", "1 Bar" };
                            ImGui::SetNextItemWidth(decayComboW);
                            ImGui::Combo("##ADDecayBeats", &modSystem.adEnvelope.decayBeatsChoice, decayBeatsOptions, 5);
                            const char* decayCurveOptions[] = { "Exp", "Linear" };
                            ImGui::SetNextItemWidth(decayComboW);
                            ImGui::Combo("##ADCurve", &modSystem.adEnvelope.decayCurveMode, decayCurveOptions, 2);
                            ImGui::EndGroup();

                            constexpr float envBarH = 8.0f;
                            ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), boxStartY + boxH - envBarH));
                            const float envOut = std::clamp(modSystem.adEnvelope.getValue(), 0.0f, 1.0f);
                            ImVec2 envPos = ImGui::GetCursorScreenPos();
                            const float envBarW = boxW;
                            ImDrawList* adDl = ImGui::GetWindowDrawList();
                            adDl->AddRectFilled(envPos, ImVec2(envPos.x + envBarW, envPos.y + envBarH), FatakdaTheme::kColOnyxU32, 3.0f);
                            if (envOut > 0.005f) {
                                adDl->AddRectFilled(ImVec2(envPos.x + 1.0f, envPos.y + 1.0f),
                                                    ImVec2(envPos.x + 1.0f + (envBarW - 2.0f) * envOut, envPos.y + envBarH - 1.0f),
                                                    FatakdaTheme::kColAmberU32, 2.0f);
                            }
                            ImGui::Dummy(ImVec2(envBarW, envBarH));
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kSubGap);

                        // Box 2: LFO
                        if (FatakdaTheme::BeginInsetPanel("##LFOInset", ImVec2(lfoW, availH))) {
                            const float boxStartY = ImGui::GetCursorPosY();
                            const float boxW = ImGui::GetContentRegionAvail().x;
                            const float boxH = ImGui::GetContentRegionAvail().y;
                            ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
                            const float hW = ImGui::CalcTextSize("LFO").x;
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (boxW - hW) * 0.5f));
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "LFO");
                            ImGui::PopFont();

                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.85f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Rate @ %.0f BPM", modSystem.tempoLFO.displayQuarterBpm);
                            ImGui::PopFont();

                            const char* lfoWaveforms[] = { "Sine", "Triangle", "Saw Up", "Saw Down", "Square" };
                            ImGui::SetNextItemWidth(-1.0f);
                            ImGui::Combo("##LFOWave", &modSystem.tempoLFO.waveform, lfoWaveforms, 5);

                            const char* lfoRates[] = { "1/4 Beat", "1/2 Beat", "1 Beat", "2 Beats", "1 Bar" };
                            ImGui::SetNextItemWidth(-1.0f);
                            ImGui::Combo("##LFORate", &modSystem.tempoLFO.rateDivision, lfoRates, 5);

                            constexpr float meterH = 8.0f;
                            ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), boxStartY + boxH - meterH));
                            ImVec2 meterPos = ImGui::GetCursorScreenPos();
                            const float meterW = boxW;
                            ImDrawList* dl = ImGui::GetWindowDrawList();
                            dl->AddRectFilled(meterPos, ImVec2(meterPos.x + meterW, meterPos.y + meterH), FatakdaTheme::kColOnyxU32, 3.0f);
                            float centerX = meterPos.x + meterW * 0.5f;
                            dl->AddLine(ImVec2(centerX, meterPos.y), ImVec2(centerX, meterPos.y + meterH), FatakdaTheme::kColWhiteU32, 1.0f);
                            float lfoVal = modSystem.tempoLFO.getValue();
                            float barX = centerX + (lfoVal * (meterW * 0.5f));
                            ImU32 lfoColor = (lfoVal >= 0.0f) ? FatakdaTheme::kColTealU32 : FatakdaTheme::kColAmberU32;
                            dl->AddRectFilled(ImVec2(std::min(centerX, barX), meterPos.y + 1.0f),
                                              ImVec2(std::max(centerX, barX), meterPos.y + meterH - 1.0f), lfoColor, 2.0f);
                            ImGui::Dummy(ImVec2(meterW, meterH));
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kSubGap);

                        // Box 3: Audio RMS
                        if (FatakdaTheme::BeginInsetPanel("##AudioRMSInset", ImVec2(rmsW, availH))) {
                            const float boxStartY = ImGui::GetCursorPosY();
                            const float boxW = ImGui::GetContentRegionAvail().x;
                            const float boxH = ImGui::GetContentRegionAvail().y;
                            ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
                            const float hW = ImGui::CalcTextSize("Audio RMS").x;
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (boxW - hW) * 0.5f));
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Audio RMS");
                            ImGui::PopFont();

                            FatakdaUI::KnobStyle rmsOpt;
                            rmsOpt.diameter = 30.0f;
                            rmsOpt.cellWidth = std::max(56.0f, (boxW - 4.0f) * 0.5f);
                            rmsOpt.accentColor = FatakdaTheme::kColEmeraldU32;
                            rmsOpt.tooltip = "RMS Input Gain Multiplier (double-click resets)";
                            FatakdaUI::KnobFloat("Gain", "##RMSSens", &modSystem.rmsMod.sensitivity, 0.5f, 4.0f, 1.8f, "%.1fx", rmsOpt);
                            ImGui::SameLine(0.0f, 4.0f);
                            rmsOpt.tooltip = "Dual-stage RMS Smoothing (double-click resets)";
                            FatakdaUI::KnobFloat("Smooth", "##ModRMSSmooth", &modSystem.rmsMod.smoothing, 0.0f, 1.0f, 0.55f, "%.2f", rmsOpt);

                            constexpr float rmsBarH = 8.0f;
                            ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), boxStartY + boxH - rmsBarH));
                            const float rmsOut = std::clamp(modSystem.rmsMod.getValue(), 0.0f, 1.0f);
                            ImVec2 rmsPos = ImGui::GetCursorScreenPos();
                            const float rmsBarW = boxW;
                            ImDrawList* rmsDl = ImGui::GetWindowDrawList();
                            rmsDl->AddRectFilled(rmsPos, ImVec2(rmsPos.x + rmsBarW, rmsPos.y + rmsBarH), FatakdaTheme::kColOnyxU32, 3.0f);
                            if (rmsOut > 0.005f) {
                                rmsDl->AddRectFilled(ImVec2(rmsPos.x + 1.0f, rmsPos.y + 1.0f),
                                                     ImVec2(rmsPos.x + 1.0f + (rmsBarW - 2.0f) * rmsOut, rmsPos.y + rmsBarH - 1.0f),
                                                     FatakdaTheme::kColEmeraldU32, 2.0f);
                            }
                            ImGui::Dummy(ImVec2(rmsBarW, rmsBarH));
                        }
                        FatakdaTheme::EndInsetPanel();
                    }
                    FatakdaTheme::EndCard();

                    // 3. BOTTOM CARD: Syphon + Live Preview (#6D676E)
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kGap);
                    if (FatakdaTheme::BeginCard("##SyphonPreviewCard", ImVec2(rightColW, syphonCardH))) {
                        const float availW = ImGui::GetContentRegionAvail().x;
                        const float availH = ImGui::GetContentRegionAvail().y;
                        constexpr float kSubGap = 6.0f;
                        const float syphW = std::floor((availW - kSubGap) * 0.405f);
                        const float prevW = availW - kSubGap - syphW;

                        if (FatakdaTheme::BeginInsetPanel("##SyphonInset", ImVec2(syphW, availH))) {
                            char videoBtnLabel[64];
                            std::snprintf(videoBtnLabel, sizeof(videoBtnLabel), "%s###VideoOutEnable", VideoOutput::backendName());
                            if (FatakdaTheme::DrawColoredButton(videoBtnLabel,
                                                                videoOutParams.enabled ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                                82.0f, 23.0f)) {
                                videoOutParams.enabled = !videoOutParams.enabled;
                            }
                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            ImGui::AlignTextToFramePadding();
                            if (videoOutput.isActive()) {
                                const bool connected = !VideoOutput::supportsClientTracking() || videoOutput.hasClients();
                                ImGui::TextColored(connected ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kTealAccent,
                                                   connected ? "LIVE" : "WAIT");
                            } else if (videoOutParams.enabled) {
                                ImGui::TextColored(FatakdaTheme::kAmberGold, "INIT");
                            } else {
                                ImGui::TextColored(FatakdaTheme::kTextMuted, "OFF");
                            }
                            ImGui::PopFont();

                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Resolution");
                            ImGui::SetNextItemWidth(-1.0f);
                            ImGui::Combo("##VideoOutRes", &videoOutParams.resolutionMode,
                                         VideoOutput::resolutionLabels(), VideoOutput::kResolutionModeCount);

                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Server");
                            ImGui::SetNextItemWidth(-1.0f);
                            if (ImGui::InputText("##VideoOutServerName", videoOutNameBuf, sizeof(videoOutNameBuf))) {
                                videoOutParams.serverName = videoOutNameBuf;
                            }

                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            if (videoOutput.isActive()) {
                                const bool connected = VideoOutput::supportsClientTracking() && videoOutput.hasClients();
                                const ImVec4 statusCol = (!VideoOutput::supportsClientTracking() || connected)
                                    ? FatakdaTheme::kEmeraldGreen
                                    : FatakdaTheme::kTealAccent;
                                const char* suffix = VideoOutput::supportsClientTracking()
                                    ? (connected ? "| Client" : "| Ready")
                                    : "| Spout";
                                ImGui::TextColored(statusCol,
                                                   "%dx%d %s",
                                                   videoOutput.captureWidth(),
                                                   videoOutput.captureHeight(),
                                                   suffix);
                            } else {
                                ImGui::TextColored(FatakdaTheme::kTextMuted, "Stream inactive");
                            }
                            ImGui::PopFont();
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kSubGap);

                        if (FatakdaTheme::BeginInsetPanel("##PreviewInset", ImVec2(prevW, availH))) {
                            const ImVec2 boxPos = ImGui::GetCursorScreenPos();
                            const ImVec2 boxSz = ImGui::GetContentRegionAvail();
                            ImDrawList* dl = ImGui::GetWindowDrawList();
                            dl->AddRectFilled(boxPos, ImVec2(boxPos.x + boxSz.x, boxPos.y + boxSz.y), FatakdaTheme::kColOnyxU32, 6.0f);

                            if (previewHasSignal && controlPreviewTex != 0 && controlPreviewW > 0 && controlPreviewH > 0) {
                                const float pad = 4.0f;
                                const float innerW = std::max(8.0f, boxSz.x - pad * 2.0f);
                                const float innerH = std::max(8.0f, boxSz.y - pad * 2.0f);
                                const float srcAspect = static_cast<float>(controlPreviewW) / static_cast<float>(controlPreviewH);
                                float drawW = innerW;
                                float drawH = drawW / srcAspect;
                                if (drawH > innerH) {
                                    drawH = innerH;
                                    drawW = drawH * srcAspect;
                                }
                                ImVec2 imgMin(boxPos.x + (boxSz.x - drawW) * 0.5f, boxPos.y + (boxSz.y - drawH) * 0.5f);
                                ImVec2 imgMax(imgMin.x + drawW, imgMin.y + drawH);
                                dl->AddImageRounded(static_cast<ImTextureID>(controlPreviewTex),
                                                    imgMin, imgMax, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                                                    IM_COL32_WHITE, 4.0f);
                            } else {
                                const char* lbl = "Preview";
                                ImGui::PushFont(nullptr, style.FontSizeBase * 1.15f);
                                ImVec2 tSz = ImGui::CalcTextSize(lbl);
                                dl->AddText(ImVec2(boxPos.x + (boxSz.x - tSz.x) * 0.5f, boxPos.y + (boxSz.y - tSz.y) * 0.5f),
                                            IM_COL32(235, 240, 238, 175), lbl);
                                ImGui::PopFont();
                            }
                            ImGui::Dummy(boxSz);
                            if (ImGui::IsItemHovered() && previewHasSignal && controlPreviewW > 0) {
                                ImGui::SetTooltip("Live Visual Preview (%dx%d)", controlPreviewW, controlPreviewH);
                            }
                        }
                        FatakdaTheme::EndInsetPanel();
                    }
                    FatakdaTheme::EndCard();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
            }
            ImGui::EndChild();
        } else if (activeMainTab == 1) {
            // Preset Playlist Tab: Styled to match the Fatakda card & color system
            const auto& savedPlaylists = presetPlaylist.getPlaylists();
            const auto& allPresets = presetManager.getPresets();
            const auto& queueItems = presetPlaylist.items();
            const int validQueueCount = presetPlaylist.countValidItems(presetManager);
            const int activeCueIdx = presetPlaylist.activeItemIndex();

            const ImVec2 tabAvail = ImGui::GetContentRegionAvail();
            constexpr float kPlGap = 8.0f;

            // Top Card: Setlist Selector & Transport / Timer Bar (#6D676E)
            if (FatakdaTheme::BeginCard("##PlaylistControlCard", ImVec2(tabAvail.x, 134.0f))) {
                const float cardW = ImGui::GetContentRegionAvail().x;

                // Row 1: Saved Playlist picker + Save As + Delete + Live Cue / Duration Status
                ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(FatakdaTheme::kTextPrimary, "Playlist");
                ImGui::PopFont();

                ImGui::SameLine(0.0f, 8.0f);
                if (FatakdaTheme::BeginTealCombo("##PlaylistSelect", presetPlaylist.activePlaylistName().c_str(), 195.0f)) {
                    for (size_t i = 0; i < savedPlaylists.size(); ++i) {
                        bool isSel = (presetPlaylist.selectedPlaylistIndex() == static_cast<int>(i));
                        if (ImGui::Selectable(savedPlaylists[i].name.c_str(), isSel)) {
                            if (presetPlaylist.selectPlaylist(static_cast<int>(i))) {
                                presetStatusMsg = "Playlist '" + savedPlaylists[i].name + "' loaded";
                            } else {
                                presetStatusMsg = "Failed to load playlist";
                            }
                            presetStatusUntil = nowTime + 3.0;
                        }
                        if (isSel) ImGui::SetItemDefaultFocus();
                    }
                    if (savedPlaylists.empty()) {
                        ImGui::TextDisabled("(No saved playlists yet)");
                    }
                    ImGui::EndCombo();
                }

                ImGui::SameLine();
                if (FatakdaTheme::DrawColoredButton("Save as...##PlaylistSaveAs", FatakdaTheme::kCobaltBlue, 80.0f, 22.0f)) {
                    if (presetPlaylist.selectedPlaylistIndex() >= 0) {
                        std::snprintf(playlistNameBuf, sizeof(playlistNameBuf), "%s", presetPlaylist.activePlaylistName().c_str());
                    } else {
                        std::snprintf(playlistNameBuf, sizeof(playlistNameBuf), "Setlist %zu", savedPlaylists.size() + 1);
                    }
                    openSavePlaylistModal = true;
                }

                ImGui::SameLine();
                ImGui::BeginDisabled(presetPlaylist.selectedPlaylistIndex() < 0);
                if (FatakdaTheme::DrawColoredButton("Delete##PlaylistDelete", FatakdaTheme::kCrimsonRed, 60.0f, 22.0f)) {
                    std::string delName = presetPlaylist.activePlaylistName();
                    if (presetPlaylist.deleteActivePlaylist()) {
                        presetStatusMsg = "Deleted playlist '" + delName + "'";
                    } else {
                        presetStatusMsg = "Delete playlist failed";
                    }
                    presetStatusUntil = nowTime + 3.0;
                }
                ImGui::EndDisabled();

                ImGui::SameLine(0.0f, 14.0f);
                ImGui::AlignTextToFramePadding();
                if (activeCueIdx >= 0 && activeCueIdx < static_cast<int>(queueItems.size())) {
                    const auto& activeCue = queueItems[static_cast<size_t>(activeCueIdx)];
                    std::string activeDurStr = useMusicalPlaylist
                        ? (PresetPlaylist::formatBarsBeats(activeCue.durationBars, activeCue.durationBeats, activeBeatsPerBar) + " bars")
                        : PresetPlaylist::formatDurationMMSS(static_cast<double>(activeCue.durationSeconds), true);
                    ImGui::TextColored(FatakdaTheme::kEmeraldGreen,
                                       "Now Playing: Cue %d/%zu (%s | %s)",
                                       activeCueIdx + 1,
                                       queueItems.size(),
                                       activeCue.presetName.c_str(),
                                       activeDurStr.c_str());
                } else {
                    std::string totalStr;
                    if (useMusicalPlaylist) {
                        const int totalB = presetPlaylist.totalDurationBeats(activeBeatsPerBar);
                        totalStr = std::to_string(totalB / activeBeatsPerBar) + "." +
                                   std::to_string(totalB % activeBeatsPerBar) + " bars";
                    } else {
                        totalStr = PresetPlaylist::formatDurationMMSS(presetPlaylist.totalDurationSeconds(), false);
                    }
                    ImGui::TextColored(FatakdaTheme::kTextMuted, "%zu cue%s (%d ready | Total: %s)",
                                       queueItems.size(),
                                       queueItems.size() == 1 ? "" : "s",
                                       validQueueCount,
                                       totalStr.c_str());
                }

                // Row 2: Inset Transport + Timing Mode + Default Timer + Quick Presets + Countdown Progress
                if (FatakdaTheme::BeginInsetPanel("##PlaylistTransportInset", ImVec2(cardW, 82.0f))) {
                    ImGui::BeginDisabled(validQueueCount == 0);
                    if (FatakdaTheme::DrawArrowStepButton("##PlaylistPrev", "Prev", false, false, -1, FatakdaTheme::kCobaltBlue, 52.0f, 22.0f)) {
                        std::string targetName;
                        if (presetPlaylist.stepPrev(presetManager, targetName)) {
                            applyPresetByName(targetName, nowTime, "Cue:");
                        }
                    }
                    ImGui::SameLine(0.0f, 5.0f);
                    if (FatakdaTheme::DrawArrowStepButton("##PlaylistNext", "Next", true, false, 1, FatakdaTheme::kCobaltBlue, 52.0f, 22.0f)) {
                        std::string targetName;
                        if (presetPlaylist.stepNext(presetManager, targetName)) {
                            applyPresetByName(targetName, nowTime, "Cue:");
                        }
                    }
                    ImGui::EndDisabled();

                    ImGui::SameLine(0.0f, 6.0f);
                    const bool autoOn = presetPlaylist.isAutoCycleEnabled();
                    ImGui::BeginDisabled(validQueueCount == 0 && !autoOn);
                    if (FatakdaTheme::DrawColoredButton(autoOn ? "Auto Cycle: ON###PlaylistAuto" : "Auto Cycle: OFF###PlaylistAuto",
                                                        autoOn ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                        114.0f, 22.0f)) {
                        std::string initialName;
                        bool hasValid = false;
                        presetPlaylist.setAutoCycleEnabled(!autoOn, presetManager, initialName, hasValid);
                        if (!initialName.empty()) {
                            applyPresetByName(initialName, nowTime, "Playlist:");
                        }
                    }
                    ImGui::EndDisabled();
                    if (validQueueCount == 0 && !autoOn && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        ImGui::SetTooltip("Add at least one existing preset to the cue queue first");
                    }

                    ImGui::SameLine(0.0f, 5.0f);
                    const bool shuffleOn = presetPlaylist.state().shuffle;
                    if (FatakdaTheme::DrawColoredButton(shuffleOn ? "Shuffle###PlaylistShuffle" : "In Order###PlaylistShuffle",
                                                        shuffleOn ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                        72.0f, 22.0f)) {
                        presetPlaylist.setShuffle(!shuffleOn);
                    }

                    ImGui::SameLine(0.0f, 5.0f);
                    const bool loopOn = presetPlaylist.state().loop;
                    if (FatakdaTheme::DrawColoredButton(loopOn ? "Loop: ON###PlaylistLoop" : "Loop: OFF###PlaylistLoop",
                                                        loopOn ? FatakdaTheme::kTealAccent : FatakdaTheme::kCobaltBlue,
                                                        74.0f, 22.0f)) {
                        presetPlaylist.setLoop(!loopOn);
                    }

                    ImGui::SameLine(0.0f, 6.0f);
                    ImGui::BeginDisabled(!tempoState.musicalClockActive);
                    if (FatakdaTheme::DrawColoredButton(useMusicalPlaylist ? "Bars.Beats###PlaylistUnit" : "MM:SS###PlaylistUnit",
                                                        useMusicalPlaylist ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                                        84.0f, 22.0f)) {
                        PlaylistTimingMode nextMode = (presetPlaylist.timingMode() == PlaylistTimingMode::BarsBeats)
                            ? PlaylistTimingMode::Seconds
                            : PlaylistTimingMode::BarsBeats;
                        presetPlaylist.setTimingMode(nextMode, true);
                    }
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        if (!tempoState.musicalClockActive) {
                            ImGui::SetTooltip("Switch Tempo Source to Manual, Link, or MIDI Clock to use Bars.Beats timing");
                        } else {
                            ImGui::SetTooltip(useMusicalPlaylist
                                                  ? "Playlist timing: Bars.Beats (synced to %d/%d; click for MM:SS)"
                                                  : "Playlist timing: MM:SS (click to switch to Bars.Beats)",
                                              tempoState.timeSig.numerator, tempoState.timeSig.denominator);
                        }
                    }

                    ImGui::SameLine(0.0f, 10.0f);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(FatakdaTheme::kTextMuted, "Default");
                    ImGui::SameLine(0.0f, 5.0f);
                    if (useMusicalPlaylist) {
                        int defBars = presetPlaylist.state().defaultIntervalBars;
                        int defBeats = presetPlaylist.state().defaultIntervalBeats;
                        if (DrawDurationInputBarsBeats("##PlaylistIntervalBars", 60.0f, activeBeatsPerBar, defBars, defBeats, false)) {
                            presetPlaylist.setDefaultIntervalBarsBeats(defBars, defBeats, activeBeatsPerBar, true);
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Default duration in Bars.Beats (e.g. 4.0 = 4 bars, 2.2 = 2 bars + 2 beats)");
                        }

                        static constexpr int kQuickBars[] = { 1, 2, 4, 8, 16, 32 };
                        static constexpr const char* kQuickBarLabels[] = { "1.0", "2.0", "4.0", "8.0", "16.0", "32.0" };
                        int curBars = defBars;
                        int curBeats = defBeats;
                        PresetPlaylist::normalizeBarsBeats(curBars, curBeats, activeBeatsPerBar);
                        for (int q = 0; q < 6; ++q) {
                            ImGui::SameLine(0.0f, 4.0f);
                            ImGui::PushID(q);
                            bool isMatch = (curBars == kQuickBars[q] && curBeats == 0);
                            if (FatakdaTheme::DrawColoredButton(kQuickBarLabels[q],
                                                                isMatch ? FatakdaTheme::kTealAccent : FatakdaTheme::kCanvasOnyx,
                                                                44.0f, 22.0f)) {
                                presetPlaylist.setDefaultIntervalBarsBeats(kQuickBars[q], 0, activeBeatsPerBar, true);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Set default cue duration to %d bar%s",
                                                  kQuickBars[q], kQuickBars[q] == 1 ? "" : "s");
                            }
                            ImGui::PopID();
                        }
                    } else {
                        float intervalVal = presetPlaylist.state().defaultIntervalSeconds;
                        if (DrawDurationInputMMSS("##PlaylistInterval", 60.0f, intervalVal, false)) {
                            presetPlaylist.setDefaultIntervalSeconds(intervalVal, true);
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Default timer in MM:SS (e.g. 01:30 or 45); Enter or click away to apply");
                        }

                        static constexpr float kQuickIntervals[] = { 5.0f, 10.0f, 15.0f, 30.0f, 60.0f, 120.0f };
                        static constexpr const char* kQuickLabels[] = { "00:05", "00:10", "00:15", "00:30", "01:00", "02:00" };
                        for (int q = 0; q < 6; ++q) {
                            ImGui::SameLine(0.0f, 4.0f);
                            ImGui::PushID(q);
                            bool isMatch = std::fabs(presetPlaylist.state().defaultIntervalSeconds - kQuickIntervals[q]) < 0.05f;
                            if (FatakdaTheme::DrawColoredButton(kQuickLabels[q],
                                                                isMatch ? FatakdaTheme::kTealAccent : FatakdaTheme::kCanvasOnyx,
                                                                44.0f, 22.0f)) {
                                presetPlaylist.setDefaultIntervalSeconds(kQuickIntervals[q], true);
                            }
                            ImGui::PopID();
                        }
                    }

                    ImGui::SameLine(0.0f, 6.0f);
                    ImGui::BeginDisabled(queueItems.empty());
                    if (FatakdaTheme::DrawColoredButton("Apply All##PlaylistApplyAll", FatakdaTheme::kCobaltBlue, 70.0f, 22.0f)) {
                        presetPlaylist.applyDefaultDurationToAll(useMusicalPlaylist, activeBeatsPerBar);
                        if (useMusicalPlaylist) {
                            presetStatusMsg = "Set all cue lengths to " +
                                PresetPlaylist::formatBarsBeats(presetPlaylist.state().defaultIntervalBars,
                                                                presetPlaylist.state().defaultIntervalBeats,
                                                                activeBeatsPerBar) + " bars";
                        } else {
                            presetStatusMsg = "Set all cue timers to " +
                                PresetPlaylist::formatDurationMMSS(static_cast<double>(presetPlaylist.state().defaultIntervalSeconds), true);
                        }
                        presetStatusUntil = nowTime + 3.0;
                    }
                    ImGui::EndDisabled();

                    // Progress bar along bottom of Transport Inset
                    if (presetPlaylist.isAutoCycleEnabled()) {
                        char progBuf[128];
                        if (useMusicalPlaylist) {
                            int durBars = 4, durBeats = 0;
                            presetPlaylist.activeDurationBarsBeats(activeBeatsPerBar, durBars, durBeats);
                            std::string remStr = PresetPlaylist::formatCountdownBarsBeats(
                                presetPlaylist.remainingBeats(activeBeatsPerBar), activeBeatsPerBar);
                            std::string durStr = PresetPlaylist::formatBarsBeats(durBars, durBeats, activeBeatsPerBar);
                            if (activeCueIdx >= 0 && activeCueIdx < static_cast<int>(queueItems.size())) {
                                std::snprintf(progBuf, sizeof(progBuf), "%s  -  %s / %s bars remaining",
                                              queueItems[static_cast<size_t>(activeCueIdx)].presetName.c_str(),
                                              remStr.c_str(),
                                              durStr.c_str());
                            } else {
                                std::snprintf(progBuf, sizeof(progBuf), "Next preset in %s / %s bars",
                                              remStr.c_str(), durStr.c_str());
                            }
                        } else {
                            std::string remStr = PresetPlaylist::formatCountdownMMSS(presetPlaylist.remainingSeconds());
                            std::string durStr = PresetPlaylist::formatDurationMMSS(presetPlaylist.activeDurationSeconds(), true);
                            if (activeCueIdx >= 0 && activeCueIdx < static_cast<int>(queueItems.size())) {
                                std::snprintf(progBuf, sizeof(progBuf), "%s  -  %s / %s remaining",
                                              queueItems[static_cast<size_t>(activeCueIdx)].presetName.c_str(),
                                              remStr.c_str(),
                                              durStr.c_str());
                            } else {
                                std::snprintf(progBuf, sizeof(progBuf), "Next preset in %s / %s", remStr.c_str(), durStr.c_str());
                            }
                        }
                        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, FatakdaTheme::kEmeraldGreen);
                        ImGui::ProgressBar(presetPlaylist.progressNormalized(useMusicalPlaylist, activeBeatsPerBar),
                                           ImVec2(-1.0f, 18.0f), progBuf);
                        ImGui::PopStyleColor();
                    } else {
                        ImGui::ProgressBar(0.0f, ImVec2(-1.0f, 18.0f),
                                           "Auto Cycle OFF - click any cue in the queue to switch immediately");
                    }
                }
                FatakdaTheme::EndInsetPanel();
            }
            FatakdaTheme::EndCard();

            // Bottom Split: Saved Presets Library Card (40%) | Cue Queue Card (60%)
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kPlGap);
            const float bottomPlH = std::max(180.0f, ImGui::GetContentRegionAvail().y - 2.0f);
            const float libCardW = std::floor((tabAvail.x - kPlGap) * 0.40f);
            const float queueCardW = tabAvail.x - kPlGap - libCardW;

            // Left Card: Saved Presets Library
            if (FatakdaTheme::BeginCard("##PlaylistLibraryCard", ImVec2(libCardW, bottomPlH))) {
                const float availW = ImGui::GetContentRegionAvail().x;
                ImGui::PushFont(nullptr, style.FontSizeBase * 1.15f);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(FatakdaTheme::kTextPrimary, "Saved Presets (%zu)", allPresets.size());
                ImGui::PopFont();

                ImGui::SameLine();
                const float btnsW = 66.0f + 78.0f + 6.0f;
                const float rightTargetX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - btnsW;
                if (rightTargetX > ImGui::GetCursorPosX()) {
                    ImGui::SetCursorPosX(rightTargetX);
                }
                if (FatakdaTheme::DrawColoredButton("Refresh##PlaylistLibRefresh", FatakdaTheme::kCobaltBlue, 66.0f, 21.0f)) {
                    RefreshPresetsPreservingSelection(presetManager, selectedPresetIdx);
                }
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::BeginDisabled(allPresets.empty());
                if (FatakdaTheme::DrawColoredButton("+ Add All", FatakdaTheme::kTealAccent, 78.0f, 21.0f)) {
                    presetPlaylist.addAllPresets(allPresets);
                }
                ImGui::EndDisabled();

                ImGui::SetNextItemWidth(availW);
                ImGui::InputTextWithHint("##PlaylistLibFilter", "Filter saved presets...",
                                         playlistFilterBuf, sizeof(playlistFilterBuf));

                const float scrollH = std::max(80.0f, ImGui::GetContentRegionAvail().y);
                if (FatakdaTheme::BeginInsetPanel("##PlaylistLibraryScroll", ImVec2(availW, scrollH),
                                                  ImGuiChildFlags_None, ImVec2(8.0f, 6.0f), 8.0f,
                                                  ImGuiWindowFlags_None)) {
                    if (allPresets.empty()) {
                        ImGui::TextColored(FatakdaTheme::kTextMuted,
                                           "No saved presets yet. Save presets from the top bar first.");
                    } else {
                        int shownCount = 0;
                        bool needsLibRefresh = false;
                        for (size_t i = 0; i < allPresets.size(); ++i) {
                            if (!ContainsCaseInsensitive(allPresets[i].name, playlistFilterBuf)) {
                                continue;
                            }
                            ++shownCount;
                            ImGui::PushID(static_cast<int>(i));
                            if (FatakdaTheme::DrawColoredButton("+###LibAdd", FatakdaTheme::kTealAccent, 26.0f, 21.0f)) {
                                presetPlaylist.addItem(allPresets[i].name);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Add '%s' to playlist queue", allPresets[i].name.c_str());
                            }
                            ImGui::SameLine(0.0f, 8.0f);

                            const float rowRemainingW = ImGui::GetContentRegionAvail().x;
#ifdef _WIN32
                            constexpr float kLibRevealBtnW = 64.0f;
#else
                            constexpr float kLibRevealBtnW = 54.0f;
#endif
                            const float nameW = std::max(40.0f, rowRemainingW - kLibRevealBtnW - 6.0f);
                            const ImVec2 namePos = ImGui::GetCursorScreenPos();
                            ImGui::InvisibleButton("##LibRowHit", ImVec2(nameW, 21.0f));
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s\nRight-click for options", allPresets[i].path.c_str());
                            }
                            bool revealRequested = false;
                            if (ImGui::BeginPopupContextItem("##LibPresetCtx")) {
                                if (ImGui::MenuItem("Add to Playlist Queue")) {
                                    presetPlaylist.addItem(allPresets[i].name);
                                }
                                char ctxLabel[48];
                                std::snprintf(ctxLabel, sizeof(ctxLabel), "Show in %s", kFileViewerName);
                                if (ImGui::MenuItem(ctxLabel)) {
                                    revealRequested = true;
                                }
                                ImGui::EndPopup();
                            }
                            const ImVec4 nameCol = (selectedPresetIdx == static_cast<int>(i))
                                ? FatakdaTheme::kEmeraldGreen
                                : FatakdaTheme::kTextPrimary;
                            const float textY = namePos.y + std::max(0.0f, (21.0f - ImGui::GetTextLineHeight()) * 0.5f);
                            const ImVec4 clipRect(namePos.x, namePos.y, namePos.x + nameW, namePos.y + 21.0f);
                            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),
                                                                ImGui::GetFontSize(),
                                                                ImVec2(namePos.x, textY),
                                                                ImGui::GetColorU32(nameCol),
                                                                allPresets[i].name.c_str(),
                                                                nullptr,
                                                                0.0f,
                                                                &clipRect);

                            ImGui::SameLine(0.0f, 6.0f);
                            char rowRevealBtn[48];
                            std::snprintf(rowRevealBtn, sizeof(rowRevealBtn), "%s###LibReveal", kFileViewerName);
                            if (FatakdaTheme::DrawColoredButton(rowRevealBtn, FatakdaTheme::kCobaltBlue, kLibRevealBtnW, 21.0f)) {
                                revealRequested = true;
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Show in %s: %s", kFileViewerName, allPresets[i].path.c_str());
                            }
                            if (revealRequested) {
                                RevealPresetInFileViewer(presetManager,
                                                         selectedPresetIdx,
                                                         static_cast<int>(i),
                                                         presetStatusMsg,
                                                         presetStatusUntil,
                                                         nowTime,
                                                         true,
                                                         &needsLibRefresh);
                            }
                            ImGui::PopID();
                        }
                        if (needsLibRefresh) {
                            RefreshPresetsPreservingSelection(presetManager, selectedPresetIdx);
                        }
                        if (shownCount == 0) {
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "No presets match '%s'", playlistFilterBuf);
                        }
                    }
                }
                FatakdaTheme::EndInsetPanel();
            }
            FatakdaTheme::EndCard();

            ImGui::SameLine(0.0f, kPlGap);

            // Right Card: Playlist Cues Queue
            if (FatakdaTheme::BeginCard("##PlaylistQueueCard", ImVec2(queueCardW, bottomPlH))) {
                const float availW = ImGui::GetContentRegionAvail().x;
                std::string queueTotal;
                if (useMusicalPlaylist) {
                    const int totalB = presetPlaylist.totalDurationBeats(activeBeatsPerBar);
                    queueTotal = std::to_string(totalB / activeBeatsPerBar) + "." +
                                 std::to_string(totalB % activeBeatsPerBar) + " bars";
                } else {
                    queueTotal = PresetPlaylist::formatDurationMMSS(presetPlaylist.totalDurationSeconds(), false);
                }

                ImGui::PushFont(nullptr, style.FontSizeBase * 1.15f);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(FatakdaTheme::kTextPrimary, "Playlist Cues (%zu | %s)", queueItems.size(), queueTotal.c_str());
                ImGui::PopFont();

                const bool hasActiveSavedPreset = (selectedPresetIdx >= 0 && selectedPresetIdx < static_cast<int>(allPresets.size()));
                ImGui::SameLine();
                const float qBtnsW = 82.0f + 56.0f + 6.0f;
                const float qRightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - qBtnsW;
                if (qRightX > ImGui::GetCursorPosX()) {
                    ImGui::SetCursorPosX(qRightX);
                }
                ImGui::BeginDisabled(!hasActiveSavedPreset);
                if (FatakdaTheme::DrawColoredButton("+ Current", FatakdaTheme::kCobaltBlue, 82.0f, 21.0f)) {
                    presetPlaylist.addItem(allPresets[static_cast<size_t>(selectedPresetIdx)].name);
                }
                ImGui::EndDisabled();
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::BeginDisabled(queueItems.empty());
                if (FatakdaTheme::DrawColoredButton("Clear##PlaylistClear", FatakdaTheme::kCrimsonRed, 56.0f, 21.0f)) {
                    presetPlaylist.clearItems();
                }
                ImGui::EndDisabled();

                const float scrollH = std::max(80.0f, ImGui::GetContentRegionAvail().y);
                if (FatakdaTheme::BeginInsetPanel("##PlaylistQueueScroll", ImVec2(availW, scrollH),
                                                  ImGuiChildFlags_None, ImVec2(8.0f, 6.0f), 8.0f,
                                                  ImGuiWindowFlags_None)) {
                    if (queueItems.empty()) {
                        ImGui::TextColored(FatakdaTheme::kTextMuted,
                                           useMusicalPlaylist
                                               ? "Queue is empty.\n\nClick '+' next to any preset on the left (or '+ Current') to add cues.\nEach cue has an editable Bars.Beats timer."
                                               : "Queue is empty.\n\nClick '+' next to any preset on the left (or '+ Current') to add cues.\nEach cue has an editable MM:SS timer.");
                    } else {
                        int pendingMoveIdx = -1;
                        int pendingMoveDelta = 0;
                        int pendingRemoveIdx = -1;

                        for (size_t i = 0; i < queueItems.size(); ++i) {
                            ImGui::PushID(static_cast<int>(i));
                            const auto& cue = queueItems[i];
                            const bool valid = presetPlaylist.isItemValid(static_cast<int>(i), presetManager);
                            const bool isCueActive = (activeCueIdx == static_cast<int>(i));

                            const float rowAvailW = ImGui::GetContentRegionAvail().x;
                            constexpr float kCueDurW = 64.0f;
                            constexpr float kRowBtnW = 24.0f;
                            const float actionW = kCueDurW + kRowBtnW * 3.0f + 4.0f * 4.0f;
                            const float cueBtnW = std::max(100.0f, rowAvailW - actionW);

                            std::string cueLabel = std::to_string(i + 1) + ". " + cue.presetName;
                            if (!valid) {
                                cueLabel += " [MISSING]";
                            } else if (isCueActive) {
                                cueLabel += " [LIVE]";
                            }
                            cueLabel += "###CueTrigger";

                            ImGui::BeginDisabled(!valid);
                            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.02f, 0.5f));
                            const ImVec4 cueCol = !valid
                                ? FatakdaTheme::kDarkRedCore
                                : (isCueActive ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCanvasOnyx);
                            if (FatakdaTheme::DrawColoredButton(cueLabel.c_str(), cueCol, cueBtnW, 23.0f, 5.0f, isCueActive)) {
                                std::string targetName;
                                if (presetPlaylist.activateItem(static_cast<int>(i), presetManager, targetName)) {
                                    applyPresetByName(targetName, nowTime, "Cue:");
                                }
                            }
                            ImGui::PopStyleVar();
                            ImGui::EndDisabled();

                            std::string cueDurFormatted = useMusicalPlaylist
                                ? (PresetPlaylist::formatBarsBeats(cue.durationBars, cue.durationBeats, activeBeatsPerBar) + " bars")
                                : PresetPlaylist::formatDurationMMSS(static_cast<double>(cue.durationSeconds), true);
                            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                                if (valid) {
                                    ImGui::SetTooltip("Click to load preset '%s' (timer: %s)",
                                                      cue.presetName.c_str(), cueDurFormatted.c_str());
                                } else {
                                    ImGui::SetTooltip("Preset '%s' not found in Presets folder", cue.presetName.c_str());
                                }
                            }

                            ImGui::SameLine(0.0f, 4.0f);
                            if (useMusicalPlaylist) {
                                int cueBars = cue.durationBars;
                                int cueBeats = cue.durationBeats;
                                if (DrawDurationInputBarsBeats("##CueDurBars", kCueDurW, activeBeatsPerBar, cueBars, cueBeats, isCueActive)) {
                                    presetPlaylist.setItemBarsBeats(static_cast<int>(i), cueBars, cueBeats, activeBeatsPerBar, true);
                                }
                                if (ImGui::IsItemHovered()) {
                                    ImGui::SetTooltip("Length for '%s': %s (Bars.Beats + Enter)",
                                                      cue.presetName.c_str(), cueDurFormatted.c_str());
                                }
                            } else {
                                float cueDurVal = cue.durationSeconds;
                                if (DrawDurationInputMMSS("##CueDur", kCueDurW, cueDurVal, isCueActive)) {
                                    presetPlaylist.setItemDuration(static_cast<int>(i), cueDurVal, true);
                                }
                                if (ImGui::IsItemHovered()) {
                                    ImGui::SetTooltip("Timer for '%s': %s (MM:SS + Enter)",
                                                      cue.presetName.c_str(), cueDurFormatted.c_str());
                                }
                            }

                            ImGui::SameLine(0.0f, 4.0f);
                            ImGui::BeginDisabled(i == 0);
                            if (FatakdaTheme::DrawArrowStepButton("##CueUp", "", false, true, -1, FatakdaTheme::kCobaltBlue, kRowBtnW, 23.0f)) {
                                pendingMoveIdx = static_cast<int>(i);
                                pendingMoveDelta = -1;
                            }
                            ImGui::EndDisabled();

                            ImGui::SameLine(0.0f, 4.0f);
                            ImGui::BeginDisabled(i + 1 >= queueItems.size());
                            if (FatakdaTheme::DrawArrowStepButton("##CueDown", "", false, true, 1, FatakdaTheme::kCobaltBlue, kRowBtnW, 23.0f)) {
                                pendingMoveIdx = static_cast<int>(i);
                                pendingMoveDelta = 1;
                            }
                            ImGui::EndDisabled();

                            ImGui::SameLine(0.0f, 4.0f);
                            if (FatakdaTheme::DrawColoredButton("X##CueDel", FatakdaTheme::kCrimsonRed, kRowBtnW, 23.0f)) {
                                pendingRemoveIdx = static_cast<int>(i);
                            }

                            ImGui::PopID();
                        }

                        if (pendingMoveIdx >= 0) {
                            presetPlaylist.moveItem(pendingMoveIdx, pendingMoveDelta);
                        } else if (pendingRemoveIdx >= 0) {
                            presetPlaylist.removeItem(pendingRemoveIdx);
                        }
                    }
                }
                FatakdaTheme::EndInsetPanel();
            }
            FatakdaTheme::EndCard();

            if (openSavePlaylistModal) {
                ImGui::OpenPopup("Save Playlist");
                openSavePlaylistModal = false;
                focusPlaylistNameInput = true;
            }

            ImVec2 plModalCenter = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(plModalCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            if (ImGui::BeginPopupModal("Save Playlist", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Playlist Name:");
                if (focusPlaylistNameInput) {
                    ImGui::SetKeyboardFocusHere();
                    focusPlaylistNameInput = false;
                }
                ImGui::SetNextItemWidth(260.0f);
                bool enterPressed = ImGui::InputText("##PlaylistNameInput",
                                                     playlistNameBuf,
                                                     sizeof(playlistNameBuf),
                                                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                std::string cleanPlName = PresetManager::sanitizeName(playlistNameBuf);
                if (cleanPlName.empty()) {
                    ImGui::TextColored(FatakdaTheme::kCrimsonRed, "Enter a valid playlist name.");
                } else {
                    ImGui::TextDisabled("File: %s.playlist (%zu cues)", cleanPlName.c_str(), queueItems.size());
                }

                ImGui::Spacing();
                ImGui::BeginDisabled(cleanPlName.empty());
                if (FatakdaTheme::DrawColoredButton("Save Playlist", FatakdaTheme::kEmeraldGreen, 125.0f, 24.0f) ||
                    (enterPressed && !cleanPlName.empty())) {
                    if (presetPlaylist.savePlaylistAs(cleanPlName)) {
                        presetStatusMsg = "Saved playlist '" + cleanPlName + "'";
                    } else {
                        presetStatusMsg = "Save playlist failed";
                    }
                    presetStatusUntil = nowTime + 3.0;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (FatakdaTheme::DrawColoredButton("Cancel##PlaylistCancel", FatakdaTheme::kInsetDark, 125.0f, 24.0f) ||
                    ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        } else {
            // Record Tab (activeMainTab == 2): H.264 + AAC .mp4 Recorder
            const ImVec2 tabAvail = ImGui::GetContentRegionAvail();
            constexpr float kMinRecW = 960.0f;
            constexpr float kMinRecH = 626.0f;
            const bool needRecScroll = (tabAvail.x < kMinRecW - 1.0f || tabAvail.y < kMinRecH - 1.0f);
            ImGuiWindowFlags recBodyFlags = needRecScroll
                ? ImGuiWindowFlags_HorizontalScrollbar
                : (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

            if (ImGui::BeginChild("##RecordTabBody", tabAvail, ImGuiChildFlags_None, recBodyFlags)) {
                const float contentW = std::max(kMinRecW, tabAvail.x);
                const float contentH = std::max(kMinRecH, tabAvail.y);
                constexpr float kGap = 8.0f;
                const float leftColW = std::floor((contentW - kGap) * 0.56f);
                const float rightColW = contentW - kGap - leftColW;

                int curVisW = 0, curVisH = 0;
                glfwGetFramebufferSize(visualWindow, &curVisW, &curVisH);
                int plannedRecW = 0, plannedRecH = 0;
                MediaRecorder::resolveRecordingSize(recParams.resolutionMode,
                                                    curVisW, curVisH,
                                                    lastValidVisualW, lastValidVisualH,
                                                    plannedRecW, plannedRecH);
                const int targetFps = recStats.isRecording
                    ? recStats.targetFps
                    : MediaRecorder::targetFpsForMode(recParams.fpsMode);
                const int displayW = recStats.isRecording ? recStats.width : plannedRecW;
                const int displayH = recStats.isRecording ? recStats.height : plannedRecH;
                const double nativeSR = audioEngine.getSampleRate();
                const int aacTargetSR = (std::fabs(nativeSR - 44100.0) < 100.0 ||
                                         std::fabs(nativeSR - 88200.0) < 200.0)
                    ? 44100
                    : 48000;
                const bool audioRunning = audioEngine.isRunning();
                const std::string defaultDirStr = PlatformPaths::pathToUtf8(PlatformPaths::defaultRecordingsDir());
                const std::string resolvedOutDir = recParams.outputDir.empty() ? defaultDirStr : recParams.outputDir;
                const bool recLocked = recStats.isRecording || recStats.isFinalizing;

                // =========================================================
                // LEFT COLUMN: Program Monitor & Audio Meter + Transport
                // =========================================================
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                if (ImGui::BeginChild("##RecLeftColumn", ImVec2(leftColW, contentH), ImGuiChildFlags_None,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                    const float previewCardH = std::floor((contentH - kGap) * 0.655f);
                    const float transportCardH = contentH - kGap - previewCardH;

                    // 1. Program Monitor & Full-Spectrum Audio Level Strip
                    if (FatakdaTheme::BeginCard("##RecPreviewCard", ImVec2(leftColW, previewCardH))) {
                        const float cardAvailW = ImGui::GetContentRegionAvail().x;

                        ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Program Monitor");
                        ImGui::PopFont();

                        char specSummary[128];
                        std::snprintf(specSummary, sizeof(specSummary), "%dx%d @ %dfps | .mp4 (H.264 + %s)",
                                      displayW, displayH, targetFps,
                                      (recStats.isRecording ? recStats.audioActive : recParams.recordAudio) ? "AAC" : "Video Only");
                        const float specW = ImGui::CalcTextSize(specSummary).x;
                        if (cardAvailW > specW + 150.0f) {
                            ImGui::SameLine(cardAvailW - specW);
                        } else {
                            ImGui::SameLine(0.0f, 10.0f);
                        }
                        ImGui::TextColored(recStats.isRecording ? FatakdaTheme::kCrimsonRed : FatakdaTheme::kTealAccent,
                                           "%s", specSummary);

                        constexpr float kAudioStripH = 74.0f;
                        const float monitorH = std::max(140.0f, ImGui::GetContentRegionAvail().y - kAudioStripH - 4.0f);
                        if (FatakdaTheme::BeginInsetPanel("##RecMonitorInset", ImVec2(cardAvailW, monitorH))) {
                            const ImVec2 boxPos = ImGui::GetCursorScreenPos();
                            const ImVec2 boxSz = ImGui::GetContentRegionAvail();
                            ImDrawList* dl = ImGui::GetWindowDrawList();
                            dl->AddRectFilled(boxPos, ImVec2(boxPos.x + boxSz.x, boxPos.y + boxSz.y),
                                              FatakdaTheme::kColOnyxU32, 6.0f);

                            if (previewHasSignal && controlPreviewTex != 0 && controlPreviewW > 0 && controlPreviewH > 0) {
                                const float pad = 6.0f;
                                const float innerW = std::max(8.0f, boxSz.x - pad * 2.0f);
                                const float innerH = std::max(8.0f, boxSz.y - pad * 2.0f);
                                const float srcAspect = static_cast<float>(controlPreviewW) / static_cast<float>(controlPreviewH);
                                float drawW = innerW;
                                float drawH = drawW / srcAspect;
                                if (drawH > innerH) {
                                    drawH = innerH;
                                    drawW = drawH * srcAspect;
                                }
                                ImVec2 imgMin(boxPos.x + (boxSz.x - drawW) * 0.5f, boxPos.y + (boxSz.y - drawH) * 0.5f);
                                ImVec2 imgMax(imgMin.x + drawW, imgMin.y + drawH);
                                dl->AddImageRounded(static_cast<ImTextureID>(controlPreviewTex),
                                                    imgMin, imgMax, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                                                    IM_COL32_WHITE, 4.0f);
                            } else {
                                const char* lbl = "Visualizer Preview";
                                ImGui::PushFont(nullptr, style.FontSizeBase * 1.15f);
                                ImVec2 tSz = ImGui::CalcTextSize(lbl);
                                dl->AddText(ImVec2(boxPos.x + (boxSz.x - tSz.x) * 0.5f, boxPos.y + (boxSz.y - tSz.y) * 0.5f),
                                            IM_COL32(235, 240, 238, 175), lbl);
                                ImGui::PopFont();
                            }

                            if (recStats.isRecording) {
                                const ImVec2 badgeMin(boxPos.x + 10.0f, boxPos.y + 10.0f);
                                const ImVec2 badgeMax(boxPos.x + 68.0f, boxPos.y + 30.0f);
                                dl->AddRectFilled(badgeMin, badgeMax,
                                                  ImGui::ColorConvertFloat4ToU32(FatakdaTheme::kCrimsonRed), 4.0f);
                                dl->AddCircleFilled(ImVec2(badgeMin.x + 11.0f, badgeMin.y + 10.0f), 4.0f, FatakdaTheme::kColWhiteU32);
                                dl->AddText(ImVec2(badgeMin.x + 20.0f, badgeMin.y + 3.0f), FatakdaTheme::kColWhiteU32, "REC");
                            }
                            ImGui::Dummy(boxSz);
                        }
                        FatakdaTheme::EndInsetPanel();

                        // Full-Spectrum Audio Level Strip (Pre-LPF)
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                        if (FatakdaTheme::BeginInsetPanel("##RecAudioMeterInset", ImVec2(cardAvailW, 0.0f))) {
                            const float meterAvailW = ImGui::GetContentRegionAvail().x;
                            const char* meterHeader = "Full-Spectrum Live Input";
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "%s", meterHeader);

                            const char* statusTag = !recParams.recordAudio
                                ? "Audio Disabled (Video Only)"
                                : (!audioRunning ? "Audio Device Stopped" : (audioEngine.isFilterEnabled() ? "Pre-LPF Bypassed (Full Range)" : "Full Range Active"));
                            const ImVec4 statusCol = !recParams.recordAudio
                                ? FatakdaTheme::kTextMuted
                                : (!audioRunning ? FatakdaTheme::kAmberGold : FatakdaTheme::kEmeraldGreen);
                            const float tagW = ImGui::CalcTextSize(statusTag).x;
                            if (meterAvailW > tagW + 170.0f) {
                                ImGui::SameLine(meterAvailW - tagW);
                            } else {
                                ImGui::SameLine(0.0f, 8.0f);
                            }
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.85f);
                            ImGui::TextColored(statusCol, "%s", statusTag);
                            ImGui::PopFont();

                            // Horizontal RMS + Peak bar
                            constexpr float barH = 12.0f;
                            ImVec2 barPos = ImGui::GetCursorScreenPos();
                            ImDrawList* dl = ImGui::GetWindowDrawList();
                            dl->AddRectFilled(barPos, ImVec2(barPos.x + meterAvailW, barPos.y + barH),
                                              FatakdaTheme::kColOnyxU32, 3.0f);
                            const float normRms = std::clamp(smoothedRawRms * 1.4f, 0.0f, 1.0f);
                            const float normPeak = std::clamp(rawPeakHold, 0.0f, 1.0f);
                            if (recParams.recordAudio && audioRunning && normRms > 0.004f) {
                                const float fillW = (meterAvailW - 2.0f) * normRms;
                                const ImU32 fillCol = (normRms > 0.88f)
                                    ? ImGui::ColorConvertFloat4ToU32(FatakdaTheme::kCrimsonRed)
                                    : (normRms > 0.65f ? FatakdaTheme::kColAmberU32 : FatakdaTheme::kColEmeraldU32);
                                dl->AddRectFilled(ImVec2(barPos.x + 1.0f, barPos.y + 1.0f),
                                                  ImVec2(barPos.x + 1.0f + fillW, barPos.y + barH - 1.0f),
                                                  fillCol, 2.0f);
                            }
                            if (recParams.recordAudio && audioRunning && normPeak > 0.01f) {
                                const float px = barPos.x + 1.0f + (meterAvailW - 3.0f) * normPeak;
                                dl->AddLine(ImVec2(px, barPos.y + 1.0f), ImVec2(px, barPos.y + barH - 1.0f),
                                            FatakdaTheme::kColWhiteU32, 2.0f);
                            }
                            ImGui::Dummy(ImVec2(meterAvailW, barH));

                            const std::string devName = audioRunning ? audioEngine.getCurrentDeviceName() : "No active input stream";
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                            if (std::fabs(nativeSR - static_cast<double>(aacTargetSR)) >= 1.0) {
                                ImGui::TextColored(FatakdaTheme::kTextMuted, "%s | %.0f Hz -> %d Hz AAC",
                                                   devName.c_str(), nativeSR, aacTargetSR);
                            } else {
                                ImGui::TextColored(FatakdaTheme::kTextMuted, "%s | %d Hz AAC Stereo",
                                                   devName.c_str(), aacTargetSR);
                            }
                            ImGui::PopFont();
                        }
                        FatakdaTheme::EndInsetPanel();
                    }
                    FatakdaTheme::EndCard();

                    // 2. Transport & Live Recording Telemetry
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kGap);
                    if (FatakdaTheme::BeginCard("##RecTransportCard", ImVec2(leftColW, transportCardH))) {
                        const float transW = ImGui::GetContentRegionAvail().x;
                        const bool hasCompleted = !recStats.lastCompletedPath.empty();

                        ImGui::BeginDisabled(recStats.isFinalizing);
                        if (!recStats.isRecording) {
                            if (FatakdaTheme::DrawColoredButton("Start Recording###RecStartStop",
                                                                FatakdaTheme::kEmeraldGreen, 176.0f, 30.0f)) {
                                pendingRecStart = true;
                            }
                        } else {
                            if (FatakdaTheme::DrawColoredButton("Stop Recording###RecStartStop",
                                                                FatakdaTheme::kCrimsonRed, 176.0f, 30.0f)) {
                                pendingRecStop = true;
                            }
                        }
                        ImGui::EndDisabled();

                        ImGui::SameLine(0.0f, 8.0f);
                        ImGui::BeginDisabled(!hasCompleted || recStats.isRecording);
                        if (FatakdaTheme::DrawColoredButton("Reveal File###RecReveal",
                                                            FatakdaTheme::kCobaltBlue, 128.0f, 30.0f)) {
                            WindowMonitor::revealFileInFinder(recStats.lastCompletedPath);
                        }
                        ImGui::EndDisabled();
                        if (hasCompleted && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
#ifdef _WIN32
                            ImGui::SetTooltip("Show in Explorer: %s", recStats.lastCompletedPath.c_str());
#else
                            ImGui::SetTooltip("Show in Finder: %s", recStats.lastCompletedPath.c_str());
#endif
                        }

                        const char* recBadgeTxt = recStats.isFinalizing
                            ? "FINALIZING..."
                            : (recStats.isRecording ? "RECORDING" : "STANDBY");
                        const ImVec4 recBadgeCol = recStats.isFinalizing
                            ? FatakdaTheme::kAmberGold
                            : (recStats.isRecording ? FatakdaTheme::kCrimsonRed : FatakdaTheme::kTextMuted);
                        const float rbW = ImGui::CalcTextSize(recBadgeTxt).x;
                        if (transW > rbW + 330.0f) {
                            ImGui::SameLine(transW - rbW);
                        } else {
                            ImGui::SameLine(0.0f, 10.0f);
                        }
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6.0f);
                        ImGui::TextColored(recBadgeCol, "%s", recBadgeTxt);

                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6.0f);
                        constexpr float kTileGap = 6.0f;
                        const float tileW = std::floor((transW - kTileGap * 3.0f) / 4.0f);
                        constexpr float kTileH = 68.0f;

                        // Tile 1: Elapsed Timecode
                        if (FatakdaTheme::BeginInsetPanel("##RecTileTime", ImVec2(tileW, kTileH))) {
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Duration");
                            ImGui::PopFont();
                            const int totalSec = static_cast<int>(std::floor(std::max(0.0, recStats.elapsedSeconds)));
                            const int hrs = totalSec / 3600;
                            const int mins = (totalSec % 3600) / 60;
                            const int secs = totalSec % 60;
                            ImGui::PushFont(nullptr, style.FontSizeBase * 1.28f);
                            ImGui::TextColored(recStats.isRecording ? FatakdaTheme::kTextPrimary : FatakdaTheme::kTextMuted,
                                               "%02d:%02d:%02d", hrs, mins, secs);
                            ImGui::PopFont();
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kTileGap);
                        // Tile 2: Video Frames
                        if (FatakdaTheme::BeginInsetPanel("##RecTileFrames", ImVec2(tileW, kTileH))) {
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Video Frames");
                            ImGui::PopFont();
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "%llu",
                                               static_cast<unsigned long long>(recStats.writtenFrames));
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            ImGui::TextColored(recStats.droppedFrames > 0 ? FatakdaTheme::kAmberGold : FatakdaTheme::kTextMuted,
                                               "Dropped: %llu", static_cast<unsigned long long>(recStats.droppedFrames));
                            ImGui::PopFont();
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kTileGap);
                        // Tile 3: Audio Stream
                        if (FatakdaTheme::BeginInsetPanel("##RecTileAudio", ImVec2(tileW, kTileH))) {
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Audio (AAC)");
                            ImGui::PopFont();
                            const bool aOn = recStats.isRecording ? recStats.audioActive : recParams.recordAudio;
                            ImGui::TextColored(aOn ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kTextMuted,
                                               aOn ? "%d Hz" : "Muted", aacTargetSR);
                            const uint64_t aDrop = audioEngine.getRecordingAudioDroppedFrames();
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            ImGui::TextColored(aDrop > 0 ? FatakdaTheme::kAmberGold : FatakdaTheme::kTextMuted,
                                               "A-Drop: %llu", static_cast<unsigned long long>(aDrop));
                            ImGui::PopFont();
                        }
                        FatakdaTheme::EndInsetPanel();

                        ImGui::SameLine(0.0f, kTileGap);
                        // Tile 4: File Size
                        if (FatakdaTheme::BeginInsetPanel("##RecTileSize", ImVec2(tileW, kTileH))) {
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.82f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "File Size");
                            ImGui::PopFont();
                            const double mb = static_cast<double>(recStats.fileBytes) / (1024.0 * 1024.0);
                            if (mb >= 1.0 || recStats.fileBytes == 0) {
                                ImGui::TextColored(FatakdaTheme::kTextPrimary, "%.1f MB", mb);
                            } else {
                                const double kb = static_cast<double>(recStats.fileBytes) / 1024.0;
                                ImGui::TextColored(FatakdaTheme::kTextPrimary, "%.0f KB", kb);
                            }
                            ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "MP4 Container");
                            ImGui::PopFont();
                        }
                        FatakdaTheme::EndInsetPanel();

                        // Status / File Path line
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                        if (recStats.isRecording && !recStats.currentFilePath.empty()) {
                            std::string fname = PlatformPaths::pathToUtf8(PlatformPaths::pathFromUtf8(recStats.currentFilePath).filename());
                            ImGui::TextColored(FatakdaTheme::kTextPrimary, "Writing: %s", fname.c_str());
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s", recStats.currentFilePath.c_str());
                            }
                        } else if (!recStats.lastError.empty()) {
                            ImGui::TextColored(FatakdaTheme::kCrimsonRed, "Error: %s", recStats.lastError.c_str());
                        } else if (!recStats.lastCompletedPath.empty()) {
                            std::string fname = PlatformPaths::pathToUtf8(PlatformPaths::pathFromUtf8(recStats.lastCompletedPath).filename());
                            ImGui::TextColored(FatakdaTheme::kEmeraldGreen, "Saved: %s", fname.c_str());
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s", recStats.lastCompletedPath.c_str());
                            }
                        } else {
                            ImGui::TextColored(FatakdaTheme::kTextMuted, "Ready to record .mp4 (H.264 video + AAC audio)");
                        }
                    }
                    FatakdaTheme::EndCard();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();

                ImGui::SameLine(0.0f, kGap);

                // =========================================================
                // RIGHT COLUMN: Recording Preferences (Persisted Globally)
                // =========================================================
                if (FatakdaTheme::BeginCard("##RecSettingsCard", ImVec2(rightColW, contentH))) {
                    const float setW = ImGui::GetContentRegionAvail().x;

                    ImGui::PushFont(nullptr, style.FontSizeBase * 1.12f);
                    ImGui::TextColored(FatakdaTheme::kTextPrimary, "Capture Settings");
                    ImGui::PopFont();
                    if (recLocked) {
                        const char* lockTxt = "Locked during take";
                        const float lw = ImGui::CalcTextSize(lockTxt).x;
                        if (setW > lw + 150.0f) {
                            ImGui::SameLine(setW - lw);
                        } else {
                            ImGui::SameLine(0.0f, 8.0f);
                        }
                        ImGui::TextColored(FatakdaTheme::kAmberGold, "%s", lockTxt);
                    }

                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                    ImGui::BeginDisabled(recLocked);

                    const float setRemH = std::max(480.0f, ImGui::GetContentRegionAvail().y - 22.0f);
                    const float videoInsetH = std::max(216.0f, std::floor(setRemH * 0.405f));
                    const float audioInsetH = std::max(132.0f, std::floor(setRemH * 0.245f));
                    const float destInsetH = std::max(140.0f, setRemH - videoInsetH - audioInsetH - 12.0f);

                    // Section 1: Format & Video
                    if (FatakdaTheme::BeginInsetPanel("##RecVideoSetInset", ImVec2(setW, videoInsetH))) {
                        ImGui::PushFont(nullptr, style.FontSizeBase * 1.04f);
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Format & Video");
                        ImGui::PopFont();

                        ImGui::TextColored(FatakdaTheme::kTealAccent, "Container: .mp4 (H.264 + AAC)");
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);

                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Resolution");
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::Combo("##RecResMode", &recParams.resolutionMode,
                                         MediaRecorder::resolutionLabels(), RecordingParams::kResolutionModeCount)) {
                            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                        }
                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Output size: %d x %d px", plannedRecW, plannedRecH);
                        ImGui::PopFont();

                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 3.0f);
                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Frame Rate");
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::Combo("##RecFpsMode", &recParams.fpsMode,
                                         MediaRecorder::fpsLabels(), RecordingParams::kFpsModeCount)) {
                            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                        }

                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 3.0f);
                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Bitrate Quality");
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::Combo("##RecQualityMode", &recParams.qualityMode,
                                         MediaRecorder::qualityLabels(), RecordingParams::kQualityModeCount)) {
                            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                        }
                    }
                    FatakdaTheme::EndInsetPanel();

                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6.0f);

                    // Section 2: Audio Capture
                    if (FatakdaTheme::BeginInsetPanel("##RecAudioSetInset", ImVec2(setW, audioInsetH))) {
                        ImGui::PushFont(nullptr, style.FontSizeBase * 1.04f);
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Audio Capture (Full Spectrum)");
                        ImGui::PopFont();

                        if (FatakdaTheme::DrawColoredButton(
                                recParams.recordAudio ? "Record Live Audio: ON###RecAudioToggle" : "Record Live Audio: OFF###RecAudioToggle",
                                recParams.recordAudio ? FatakdaTheme::kEmeraldGreen : FatakdaTheme::kCobaltBlue,
                                196.0f, 24.0f)) {
                            recParams.recordAudio = !recParams.recordAudio;
                            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                        }

                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.84f);
                        ImGui::TextWrapped("Captures stereo audio directly from your PortAudio input before the Low-Pass beat filter.");
                        if (recParams.recordAudio && !audioRunning) {
                            ImGui::TextColored(FatakdaTheme::kAmberGold,
                                               "No active audio stream: select an input device in Controls tab.");
                        } else if (recParams.recordAudio) {
                            ImGui::TextColored(FatakdaTheme::kTextMuted,
                                               "Encoder: AAC-LC Stereo @ %d Hz (256 kbps)", aacTargetSR);
                        }
                        ImGui::PopFont();
                    }
                    FatakdaTheme::EndInsetPanel();

                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6.0f);

                    // Section 3: Destination & Filename
                    if (FatakdaTheme::BeginInsetPanel("##RecDestInset", ImVec2(setW, destInsetH))) {
                        ImGui::PushFont(nullptr, style.FontSizeBase * 1.04f);
                        ImGui::TextColored(FatakdaTheme::kTextPrimary, "Output File & Folder");
                        ImGui::PopFont();

                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Filename Prefix");
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputText("##RecPrefixInput", recPrefixBuf, sizeof(recPrefixBuf))) {
                            recParams.filePrefix = recPrefixBuf;
                            audioSettingsMgr.markDirty(nowTime);
                        }
                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                            std::string trimmed = recPrefixBuf;
                            while (!trimmed.empty() && trimmed.front() == ' ') trimmed.erase(trimmed.begin());
                            while (!trimmed.empty() && trimmed.back() == ' ') trimmed.pop_back();
                            if (trimmed.empty()) trimmed = "Fatakda";
                            recParams.filePrefix = trimmed;
                            snprintf(recPrefixBuf, sizeof(recPrefixBuf), "%s", trimmed.c_str());
                            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                        }

                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                        const std::string exPrefix = recParams.filePrefix.empty() ? "Fatakda" : recParams.filePrefix;
                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Example: %s_YYYY-MM-DD_HH-MM-SS.mp4", exPrefix.c_str());
                        ImGui::PopFont();

                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                        ImGui::TextColored(FatakdaTheme::kTextMuted, "Save Folder");
                        ImGui::PushFont(nullptr, style.FontSizeBase * 0.84f);
                        ImGui::TextWrapped("%s", resolvedOutDir.c_str());
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("%s", resolvedOutDir.c_str());
                        }
                        ImGui::PopFont();

                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                        if (FatakdaTheme::DrawColoredButton("Choose Folder...##RecPickDir",
                                                            FatakdaTheme::kCobaltBlue, 140.0f, 23.0f)) {
                            std::string picked = WindowMonitor::pickFolderDialog(resolvedOutDir);
                            if (!picked.empty()) {
                                recParams.outputDir = picked;
                                audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                            }
                        }
                        ImGui::SameLine(0.0f, 6.0f);
                        ImGui::BeginDisabled(recParams.outputDir.empty());
                        if (FatakdaTheme::DrawColoredButton("Use Default##RecResetDir",
                                                            FatakdaTheme::kInsetDark, 108.0f, 23.0f)) {
                            recParams.outputDir.clear();
                            audioSettingsMgr.saveNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
                        }
                        ImGui::EndDisabled();
                    }
                    FatakdaTheme::EndInsetPanel();

                    ImGui::EndDisabled();

                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
                    ImGui::PushFont(nullptr, style.FontSizeBase * 0.80f);
                    ImGui::TextColored(FatakdaTheme::kTextMuted, "Preferences saved globally across restarts.");
                    ImGui::PopFont();
                }
                FatakdaTheme::EndCard();
            }
            ImGui::EndChild();
        }

        ImGui::End();

        // Render Dear ImGui to Control Window
        ImGui::Render();
        glViewport(0, 0, cw, ch);
        glClearColor(FatakdaTheme::kCanvasOnyx.x, FatakdaTheme::kCanvasOnyx.y, FatakdaTheme::kCanvasOnyx.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(controlWindow);
        if (desiredControlSwap == 1) {
            didVSync = true;
        }
        } // end if (renderControl)

        if (toggleVisualizerRequested) {
            SetVisualizerWindowOpen(visualWindow,
                                    controlWindow,
                                    !isVisualizerOpen,
                                    lastValidVisualW,
                                    lastValidVisualH,
                                    visualRenderer,
                                    effectiveParams,
                                    time1,
                                    time2,
                                    effectiveFlash,
                                    projectMLayer,
                                    milkParams,
                                    mediaLayer,
                                    effectiveMediaScale,
                                    mediaOffsetX,
                                    mediaOffsetY,
                                    mediaParams.opacity,
                                    videoOutput,
                                    videoOutParams);
        }

        // Pump Cocoa's runloop cleanly instead of sleeping Thread 0 when neither window
        // waited on VSync (e.g. during fullscreen transitions or window minimization).
        if (!didVSync) {
            double frameElapsed = glfwGetTime() - nowTime;
            double waitSec = std::clamp((1.0 / 60.0) - frameElapsed, 0.002, 0.016);
            glfwWaitEventsTimeout(waitSec);
        }
    }

    // Cleanup
    mediaRecorder.stop(audioEngine);
    audioSettingsMgr.flushNow(audioEngine, &tempoClock, &midiClockInput, &recParams);
    midiClockInput.cleanup();
    linkSync.cleanup();
    audioEngine.cleanup();
    windowMonitor.detach();
    if (visualWindow) {
        glfwMakeContextCurrent(visualWindow);
    }
    mediaRecorder.cleanup();
    previewCapturer.cleanup();
    videoOutput.cleanup();
    projectMLayer.cleanup();
    mediaLayer.cleanup();
    visualRenderer.cleanup();
    if (controlWindow) {
        glfwMakeContextCurrent(controlWindow);
        if (wordmarkTex != 0) {
            glDeleteTextures(1, &wordmarkTex);
            wordmarkTex = 0;
        }
        if (controlPreviewTex != 0) {
            glDeleteTextures(1, &controlPreviewTex);
            controlPreviewTex = 0;
        }
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    if (visualWindow) glfwDestroyWindow(visualWindow);
    if (controlWindow) glfwDestroyWindow(controlWindow);
    glfwTerminate();

    return 0;
}
