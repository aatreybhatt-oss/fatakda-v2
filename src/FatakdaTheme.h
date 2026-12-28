#pragma once

#include "GLHeaders.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace FatakdaTheme {

// Master Palette (Coolors + Dark UI Extrapolation)
inline constexpr ImVec4 kCanvasOnyx     = ImVec4(0.106f, 0.106f, 0.118f, 1.00f); // #1B1B1E
inline constexpr ImVec4 kCardGrey       = ImVec4(0.427f, 0.404f, 0.431f, 1.00f); // #6D676E
inline constexpr ImVec4 kInsetDark      = ImVec4(0.224f, 0.212f, 0.227f, 1.00f); // #39363A
inline constexpr ImVec4 kWellBlack      = ImVec4(0.095f, 0.095f, 0.108f, 1.00f); // #18181B
inline constexpr ImVec4 kTextPrimary    = ImVec4(0.984f, 1.000f, 0.996f, 1.00f); // #FBFFFE
inline constexpr ImVec4 kTextMuted      = ImVec4(0.910f, 0.905f, 0.920f, 0.78f); // Legible muted white on #6D676E / #39363A
inline constexpr ImVec4 kCobaltBlue     = ImVec4(0.067f, 0.278f, 0.643f, 1.00f); // #1147A4
inline constexpr ImVec4 kTealAccent     = ImVec4(0.067f, 0.616f, 0.643f, 1.00f); // #119DA4
inline constexpr ImVec4 kEmeraldGreen   = ImVec4(0.047f, 0.808f, 0.420f, 1.00f); // #0CCE6B
inline constexpr ImVec4 kCrimsonRed     = ImVec4(0.808f, 0.133f, 0.047f, 1.00f); // #CE220C
inline constexpr ImVec4 kAmberGold      = ImVec4(0.808f, 0.643f, 0.047f, 1.00f); // #CEA40C
inline constexpr ImVec4 kDarkRedCore    = ImVec4(0.396f, 0.067f, 0.024f, 1.00f); // #651106
inline constexpr ImVec4 kSubtleBorder   = ImVec4(0.540f, 0.520f, 0.550f, 0.40f);
inline constexpr ImVec4 kTabInactive    = ImVec4(0.200f, 0.215f, 0.255f, 1.00f);

inline constexpr ImU32 kColTealU32      = IM_COL32(17, 157, 164, 255);
inline constexpr ImU32 kColCobaltU32    = IM_COL32(17, 71, 164, 255);
inline constexpr ImU32 kColEmeraldU32   = IM_COL32(12, 206, 107, 255);
inline constexpr ImU32 kColCrimsonU32   = IM_COL32(206, 34, 12, 255);
inline constexpr ImU32 kColAmberU32     = IM_COL32(206, 164, 12, 255);
inline constexpr ImU32 kColWhiteU32     = IM_COL32(251, 255, 254, 255);
inline constexpr ImU32 kColOnyxU32      = IM_COL32(27, 27, 30, 255);

inline void ApplyTheme(ImGuiStyle& style) {
    ImGui::StyleColorsDark(&style);

    style.WindowRounding    = 8.0f;
    style.ChildRounding     = 9.0f;
    style.FrameRounding     = 5.0f;
    style.PopupRounding     = 7.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding      = 5.0f;
    style.TabRounding       = 6.0f;

    style.WindowBorderSize  = 0.0f;
    style.ChildBorderSize   = 0.0f;
    style.FrameBorderSize   = 0.0f;
    style.PopupBorderSize   = 1.0f;

    style.WindowPadding     = ImVec2(10.0f, 8.0f);
    style.FramePadding      = ImVec2(7.0f, 3.0f);
    style.ItemSpacing       = ImVec2(6.0f, 5.0f);
    style.ItemInnerSpacing  = ImVec2(5.0f, 4.0f);
    style.ScrollbarSize     = 10.0f;

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text]                   = kTextPrimary;
    colors[ImGuiCol_TextDisabled]           = kTextMuted;
    colors[ImGuiCol_WindowBg]               = kCanvasOnyx;
    colors[ImGuiCol_ChildBg]                = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_PopupBg]                = ImVec4(0.145f, 0.145f, 0.160f, 0.98f);
    colors[ImGuiCol_Border]                 = kSubtleBorder;
    colors[ImGuiCol_BorderShadow]           = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

    colors[ImGuiCol_FrameBg]                = kCanvasOnyx;
    colors[ImGuiCol_FrameBgHovered]         = ImVec4(0.18f, 0.18f, 0.21f, 1.00f);
    colors[ImGuiCol_FrameBgActive]          = ImVec4(0.22f, 0.22f, 0.26f, 1.00f);

    colors[ImGuiCol_TitleBg]                = kCanvasOnyx;
    colors[ImGuiCol_TitleBgActive]          = kInsetDark;
    colors[ImGuiCol_TitleBgCollapsed]       = kCanvasOnyx;

    colors[ImGuiCol_ScrollbarBg]            = ImVec4(0.08f, 0.08f, 0.09f, 0.65f);
    colors[ImGuiCol_ScrollbarGrab]          = ImVec4(0.32f, 0.30f, 0.34f, 0.90f);
    colors[ImGuiCol_ScrollbarGrabHovered]   = kTealAccent;
    colors[ImGuiCol_ScrollbarGrabActive]    = kEmeraldGreen;

    colors[ImGuiCol_CheckMark]              = kEmeraldGreen;
    colors[ImGuiCol_SliderGrab]             = kTealAccent;
    colors[ImGuiCol_SliderGrabActive]       = kEmeraldGreen;

    colors[ImGuiCol_Button]                 = kCanvasOnyx;
    colors[ImGuiCol_ButtonHovered]          = ImVec4(0.18f, 0.18f, 0.21f, 1.00f);
    colors[ImGuiCol_ButtonActive]           = ImVec4(0.24f, 0.24f, 0.28f, 1.00f);

    colors[ImGuiCol_Header]                 = ImVec4(0.067f, 0.616f, 0.643f, 0.55f);
    colors[ImGuiCol_HeaderHovered]          = ImVec4(0.067f, 0.616f, 0.643f, 0.80f);
    colors[ImGuiCol_HeaderActive]           = kTealAccent;

    colors[ImGuiCol_Separator]              = ImVec4(0.45f, 0.43f, 0.47f, 0.45f);
    colors[ImGuiCol_PlotHistogram]          = kEmeraldGreen;
    colors[ImGuiCol_PlotHistogramHovered]   = kAmberGold;
    colors[ImGuiCol_PlotLines]              = kTealAccent;
    colors[ImGuiCol_TextSelectedBg]         = ImVec4(0.067f, 0.616f, 0.643f, 0.45f);
    colors[ImGuiCol_ModalWindowDimBg]       = ImVec4(0.05f, 0.05f, 0.06f, 0.68f);
}

inline ImVec4 ContrastTextForBg(const ImVec4& bg) {
    const float luminance = 0.299f * bg.x + 0.587f * bg.y + 0.114f * bg.z;
    return (luminance > 0.50f) ? kCanvasOnyx : kTextPrimary;
}

inline bool DrawColoredButton(const char* label,
                              const ImVec4& baseColor,
                              float width = 0.0f,
                              float height = 0.0f,
                              float rounding = 5.0f,
                              bool activeBorder = false) {
    ImVec4 hovered(std::min(1.0f, baseColor.x + 0.10f),
                   std::min(1.0f, baseColor.y + 0.09f),
                   std::min(1.0f, baseColor.z + 0.10f),
                   baseColor.w);
    ImVec4 active(std::max(0.0f, baseColor.x - 0.06f),
                  std::max(0.0f, baseColor.y - 0.05f),
                  std::max(0.0f, baseColor.z - 0.05f),
                  baseColor.w);

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, rounding);
    if (activeBorder) {
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
        ImGui::PushStyleColor(ImGuiCol_Border, kTealAccent);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, baseColor);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
    ImGui::PushStyleColor(ImGuiCol_Text, ContrastTextForBg(baseColor));
    bool clicked = ImGui::Button(label, ImVec2(width, height));
    ImGui::PopStyleColor(4 + (activeBorder ? 1 : 0));
    ImGui::PopStyleVar(activeBorder ? 2 : 1);
    return clicked;
}

// Draws a Cobalt pill button with a crisp ImDrawList triangle arrow so we never depend on missing Unicode arrow glyphs.
inline bool DrawArrowStepButton(const char* id,
                                const char* text,
                                bool arrowOnRight,
                                bool pointUpDown,
                                int dirSign, // -1 left/up, +1 right/down
                                const ImVec4& baseColor,
                                float width,
                                float height = 0.0f) {
    ImVec4 hovered(std::min(1.0f, baseColor.x + 0.10f),
                   std::min(1.0f, baseColor.y + 0.09f),
                   std::min(1.0f, baseColor.z + 0.10f),
                   baseColor.w);
    ImVec4 active(std::max(0.0f, baseColor.x - 0.06f),
                  std::max(0.0f, baseColor.y - 0.05f),
                  std::max(0.0f, baseColor.z - 0.05f),
                  baseColor.w);

    ImGui::PushStyleColor(ImGuiCol_Button, baseColor);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
    bool clicked = ImGui::Button(id, ImVec2(width, height));
    ImGui::PopStyleColor(3);

    ImVec2 bMin = ImGui::GetItemRectMin();
    ImVec2 bMax = ImGui::GetItemRectMax();
    ImVec2 bSize(bMax.x - bMin.x, bMax.y - bMin.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 fgCol = ImGui::GetColorU32(ContrastTextForBg(baseColor));

    const float cy = (bMin.y + bMax.y) * 0.5f;
    const float triR = 4.0f;
    if (text && text[0] != '\0') {
        ImVec2 txtSz = ImGui::CalcTextSize(text);
        const float gap = 3.5f;
        const float totalW = txtSz.x + gap + triR * 1.6f;
        const float startX = bMin.x + (bSize.x - totalW) * 0.5f;
        if (arrowOnRight) {
            dl->AddText(ImVec2(startX, cy - txtSz.y * 0.5f), fgCol, text);
            float tx = startX + txtSz.x + gap + triR * 0.8f;
            dl->AddTriangleFilled(ImVec2(tx + triR * 0.8f, cy),
                                  ImVec2(tx - triR * 0.7f, cy - triR),
                                  ImVec2(tx - triR * 0.7f, cy + triR),
                                  fgCol);
        } else {
            float tx = startX + triR * 0.8f;
            dl->AddTriangleFilled(ImVec2(tx - triR * 0.8f, cy),
                                  ImVec2(tx + triR * 0.7f, cy - triR),
                                  ImVec2(tx + triR * 0.7f, cy + triR),
                                  fgCol);
            dl->AddText(ImVec2(startX + triR * 1.6f + gap, cy - txtSz.y * 0.5f), fgCol, text);
        }
    } else if (pointUpDown) {
        const float cx = (bMin.x + bMax.x) * 0.5f;
        if (dirSign < 0) {
            dl->AddTriangleFilled(ImVec2(cx, cy - triR * 0.85f),
                                  ImVec2(cx - triR, cy + triR * 0.65f),
                                  ImVec2(cx + triR, cy + triR * 0.65f),
                                  fgCol);
        } else {
            dl->AddTriangleFilled(ImVec2(cx, cy + triR * 0.85f),
                                  ImVec2(cx - triR, cy - triR * 0.65f),
                                  ImVec2(cx + triR, cy - triR * 0.65f),
                                  fgCol);
        }
    }
    return clicked;
}

inline bool BeginCard(const char* id,
                      const ImVec2& size = ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags extraFlags = ImGuiChildFlags_None,
                      const ImVec2& padding = ImVec2(8.0f, 7.0f),
                      float rounding = 10.0f) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kCardGrey);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    return ImGui::BeginChild(id, size, extraFlags | ImGuiChildFlags_AlwaysUseWindowPadding,
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}

inline void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

inline bool BeginInsetPanel(const char* id,
                            const ImVec2& size = ImVec2(0.0f, 0.0f),
                            ImGuiChildFlags extraFlags = ImGuiChildFlags_None,
                            const ImVec2& padding = ImVec2(8.0f, 6.0f),
                            float rounding = 8.0f,
                            ImGuiWindowFlags winFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kInsetDark);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    return ImGui::BeginChild(id, size, extraFlags | ImGuiChildFlags_AlwaysUseWindowPadding, winFlags);
}

inline void EndInsetPanel() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

inline void DrawTransientBadge(float intensity,
                               float radius = 18.0f,
                               float lockoutRemainingMs = 0.0f,
                               uint64_t triggeredCount = 0,
                               uint64_t rawOnsets = 0) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float clamped = std::clamp(intensity, 0.0f, 1.0f);
    ImVec2 center(p.x + radius + 2.0f, p.y + radius + 2.0f);

    dl->AddCircleFilled(center, radius, IM_COL32(101, 17, 6, 255), 32);
    if (clamped > 0.01f) {
        ImU32 flareCol = IM_COL32(255,
                                  static_cast<int>(100 + 80 * clamped),
                                  24,
                                  static_cast<int>(60 + 195 * clamped));
        dl->AddCircleFilled(center, radius + 2.0f * clamped, flareCol, 32);
    }
    dl->AddCircle(center, radius, kColAmberU32, 32, 2.0f);

    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);
    ImVec2 tSz = ImGui::CalcTextSize("T");
    dl->AddText(ImVec2(center.x - tSz.x * 0.5f, center.y - tSz.y * 0.5f), kColWhiteU32, "T");
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(radius * 2.0f + 4.0f, radius * 2.0f + 4.0f));
    if (ImGui::IsItemHovered()) {
        if (lockoutRemainingMs > 0.5f) {
            ImGui::SetTooltip("Transient Onset Detector (AD lockout %.0f ms)\nTriggered: %llu | Raw Onsets: %llu",
                              lockoutRemainingMs,
                              static_cast<unsigned long long>(triggeredCount),
                              static_cast<unsigned long long>(rawOnsets));
        } else {
            ImGui::SetTooltip("Transient Onset Detector\nTriggered: %llu | Raw Onsets: %llu",
                              static_cast<unsigned long long>(triggeredCount),
                              static_cast<unsigned long long>(rawOnsets));
        }
    }
}

inline void DrawBeatIndicatorBox(float intensity,
                                 float bpm,
                                 bool isDoubleTime,
                                 bool isHalved,
                                 float width,
                                 float height,
                                 const char* subLabel = nullptr,
                                 const char* customTooltip = nullptr) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float c = std::clamp(intensity, 0.0f, 1.0f);

    ImU32 fillCol = IM_COL32(static_cast<int>(17 + 16 * c),
                             static_cast<int>(140 + 68 * c),
                             static_cast<int>(148 + 52 * c),
                             255);
    ImU32 borderCol = (c > 0.25f) ? kColEmeraldU32 : IM_COL32(36, 198, 206, 255);
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), fillCol, 5.0f);
    dl->AddRect(p, ImVec2(p.x + width, p.y + height), borderCol, 5.0f, 0, 1.5f);

    char label[48];
    if (bpm > 0.0f) {
        if (subLabel && subLabel[0] != '\0') {
            std::snprintf(label, sizeof(label), "%.1f BPM", bpm);
        } else {
            std::snprintf(label, sizeof(label), "Beat %.0f", bpm);
        }
    } else {
        std::snprintf(label, sizeof(label), "Beat");
    }

    if (subLabel && subLabel[0] != '\0') {
        ImVec2 tSz = ImGui::CalcTextSize(label);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.80f);
        ImVec2 sSz = ImGui::CalcTextSize(subLabel);
        const float totalH = tSz.y + sSz.y + 1.0f;
        const float topY = p.y + (height - totalH) * 0.5f;
        ImGui::PopFont();

        dl->AddText(ImVec2(p.x + (width - tSz.x) * 0.5f, topY), kColWhiteU32, label);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.80f);
        dl->AddText(ImVec2(p.x + (width - sSz.x) * 0.5f, topY + tSz.y + 1.0f),
                    IM_COL32(235, 255, 250, 225),
                    subLabel);
        ImGui::PopFont();
    } else {
        ImVec2 tSz = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(p.x + (width - tSz.x) * 0.5f, p.y + (height - tSz.y) * 0.5f), kColWhiteU32, label);
    }

    ImGui::Dummy(ImVec2(width, height));
    if (ImGui::IsItemHovered()) {
        if (customTooltip && customTooltip[0] != '\0') {
            ImGui::SetTooltip("%s", customTooltip);
        } else if (bpm > 0.0f) {
            ImGui::SetTooltip("Tempo: %.1f BPM%s",
                              bpm,
                              isDoubleTime ? " (2x Double-Time)" : (isHalved ? " (Halved)" : ""));
        } else {
            ImGui::SetTooltip("Synchronizing BPM tempo tracker...");
        }
    }
}

inline void DrawVerticalRmsMeter(float rms, float peakHold, float width, float height) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float clampedRms = std::clamp(rms, 0.0f, 1.0f);
    const float clampedPeak = std::clamp(peakHold, 0.0f, 1.0f);

    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), kColOnyxU32, 3.0f);
    if (clampedRms > 0.005f) {
        float fillTop = p.y + height * (1.0f - clampedRms);
        ImU32 barCol = kColEmeraldU32;
        if (clampedRms > 0.85f) {
            barCol = kColCrimsonU32;
        } else if (clampedRms > 0.65f) {
            barCol = kColAmberU32;
        }
        dl->AddRectFilled(ImVec2(p.x + 1.0f, fillTop), ImVec2(p.x + width - 1.0f, p.y + height - 1.0f), barCol, 2.0f);
    }
    if (clampedPeak > 0.01f) {
        float peakY = p.y + height * (1.0f - clampedPeak);
        dl->AddLine(ImVec2(p.x + 1.0f, peakY), ImVec2(p.x + width - 1.0f, peakY), kColWhiteU32, 1.5f);
    }
    ImGui::Dummy(ImVec2(width, height));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Audio RMS: %.2f | Peak Hold: %.2f", rms, peakHold);
    }
}

inline bool BeginTealCombo(const char* label, const char* previewValue, float width) {
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kTealAccent);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.095f, 0.70f, 0.73f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.055f, 0.52f, 0.55f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Button, kTealAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.095f, 0.70f, 0.73f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.055f, 0.52f, 0.55f, 1.00f));
    bool open = ImGui::BeginCombo(label, previewValue);
    ImGui::PopStyleColor(6);
    return open;
}

inline void DrawOscilloscopeBox(const float* samples, int count, float width, float height) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), IM_COL32(22, 22, 25, 255), 5.0f);

    const float midY = p.y + height * 0.5f;
    dl->AddLine(ImVec2(p.x + 4.0f, midY), ImVec2(p.x + width - 4.0f, midY), IM_COL32(60, 58, 64, 150), 1.0f);

    if (samples && count > 1) {
        constexpr int kPoints = 72;
        ImVec2 pts[kPoints];
        for (int i = 0; i < kPoints; ++i) {
            int srcIdx = (i * (count - 1)) / (kPoints - 1);
            float v = std::clamp(samples[srcIdx], -1.0f, 1.0f);
            pts[i] = ImVec2(p.x + 3.0f + (width - 6.0f) * (static_cast<float>(i) / (kPoints - 1)),
                            midY - v * (height * 0.42f));
        }
        dl->AddPolyline(pts, kPoints, kColTealU32, ImDrawFlags_None, 1.6f);
    }

    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.78f);
    ImVec2 lblSz = ImGui::CalcTextSize("Oscillator");
    dl->AddText(ImVec2(p.x + (width - lblSz.x) * 0.5f, p.y + height - lblSz.y - 3.0f),
                IM_COL32(235, 240, 238, 170), "Oscillator");
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(width, height));
}

// Asynchronous double-PBO OpenGL thumbnail capturer (runs inside visualWindow GL context)
class VisualPreviewCapturer {
public:
    bool init() {
        if (initialized_) return true;
        glGenFramebuffers(1, &fbo_);
        glGenRenderbuffers(1, &rbo_);
        glGenBuffers(2, pbos_);
        initialized_ = (fbo_ != 0 && rbo_ != 0 && pbos_[0] != 0 && pbos_[1] != 0);
        return initialized_;
    }

    void cleanup() {
        if (pbos_[0] != 0 || pbos_[1] != 0) {
            glDeleteBuffers(2, pbos_);
            pbos_[0] = pbos_[1] = 0;
        }
        if (rbo_ != 0) {
            glDeleteRenderbuffers(1, &rbo_);
            rbo_ = 0;
        }
        if (fbo_ != 0) {
            glDeleteFramebuffers(1, &fbo_);
            fbo_ = 0;
        }
        initialized_ = false;
        fboW_ = fboH_ = 0;
        pboCapW_ = pboCapH_ = 0;
        slotValid_[0] = slotValid_[1] = false;
        std::lock_guard<std::mutex> lock(mutex_);
        latestPixels_.clear();
        latestW_ = latestH_ = 0;
        hasSignal_ = false;
    }

    void markNoSignal() {
        std::lock_guard<std::mutex> lock(mutex_);
        hasSignal_ = false;
    }

    void captureFromFramebuffer(GLint srcFbo, int srcW, int srcH) {
        if (!initialized_ || srcW <= 0 || srcH <= 0) return;

        GLint prevReadFbo = 0;
        GLint prevDrawFbo = 0;
        GLint prevReadBuf = GL_BACK;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
        glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);

        int capW = 0, capH = 0;
        if (!ensureStorage(srcW, srcH, capW, capH)) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
            return;
        }

        const GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);
        if (prevScissor) glDisable(GL_SCISSOR_TEST);

        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(srcFbo));
        glReadBuffer(srcFbo == 0 ? GL_BACK : GL_COLOR_ATTACHMENT0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
        glBlitFramebuffer(0, 0, srcW, srcH, 0, 0, capW, capH, GL_COLOR_BUFFER_BIT, GL_LINEAR);

        readbackFromInternalFbo();

        if (prevScissor) glEnable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
        glReadBuffer(static_cast<GLenum>(prevReadBuf));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
    }

    bool beginOffscreenRender(int refW, int refH, int& outCapW, int& outCapH) {
        if (!initialized_ || refW <= 0 || refH <= 0) return false;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &offscreenPrevReadFbo_);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &offscreenPrevDrawFbo_);
        glGetIntegerv(GL_READ_BUFFER, &offscreenPrevReadBuf_);

        if (!ensureStorage(refW, refH, outCapW, outCapH)) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(offscreenPrevReadFbo_));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(offscreenPrevDrawFbo_));
            return false;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        return true;
    }

    void endOffscreenRender() {
        readbackFromInternalFbo();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(offscreenPrevReadFbo_));
        glReadBuffer(static_cast<GLenum>(offscreenPrevReadBuf_));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(offscreenPrevDrawFbo_));
    }

    bool copyLatestIfChanged(uint64_t& inOutSeq,
                             std::vector<uint8_t>& outPixels,
                             int& outW,
                             int& outH,
                             bool& outHasSignal) const {
        std::lock_guard<std::mutex> lock(mutex_);
        outHasSignal = hasSignal_;
        if (!hasSignal_ || latestPixels_.empty() || latestW_ <= 0 || latestH_ <= 0) {
            return false;
        }
        if (frameSeq_ == inOutSeq) {
            return false;
        }
        inOutSeq = frameSeq_;
        outPixels = latestPixels_;
        outW = latestW_;
        outH = latestH_;
        return true;
    }

private:
    bool ensureStorage(int srcW, int srcH, int& outCapW, int& outCapH) {
        const float scale = std::min(260.0f / static_cast<float>(srcW),
                                     180.0f / static_cast<float>(srcH));
        const int capW = std::max(64, static_cast<int>(std::lround(srcW * scale)) & ~1);
        const int capH = std::max(64, static_cast<int>(std::lround(srcH * scale)) & ~1);

        if (capW != fboW_ || capH != fboH_) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
            glBindRenderbuffer(GL_RENDERBUFFER, rbo_);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, capW, capH);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo_);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                return false;
            }
            fboW_ = capW;
            fboH_ = capH;
        }

        if (capW != pboCapW_ || capH != pboCapH_) {
            GLint prevPackBuf = 0;
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackBuf);
            const GLsizeiptr bytes = static_cast<GLsizeiptr>(capW) * static_cast<GLsizeiptr>(capH) * 4;
            for (int i = 0; i < 2; ++i) {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos_[i]);
                glBufferData(GL_PIXEL_PACK_BUFFER, bytes, nullptr, GL_STREAM_READ);
                slotValid_[i] = false;
                slotW_[i] = slotH_[i] = 0;
            }
            glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPackBuf));
            pboCapW_ = capW;
            pboCapH_ = capH;
        }

        outCapW = fboW_;
        outCapH = fboH_;
        return true;
    }

    void readbackFromInternalFbo() {
        GLint prevPackBuf = 0;
        GLint prevPackAlign = 4;
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackBuf);
        glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlign);

        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos_[writeIdx_]);
        glReadPixels(0, 0, fboW_, fboH_, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        slotValid_[writeIdx_] = true;
        slotW_[writeIdx_] = fboW_;
        slotH_[writeIdx_] = fboH_;

        const int readIdx = 1 - writeIdx_;
        if (slotValid_[readIdx]) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos_[readIdx]);
            const void* mapped = glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
            if (mapped) {
                const size_t bytes = static_cast<size_t>(slotW_[readIdx]) * static_cast<size_t>(slotH_[readIdx]) * 4u;
                std::lock_guard<std::mutex> lock(mutex_);
                latestPixels_.resize(bytes);
                std::memcpy(latestPixels_.data(), mapped, bytes);
                latestW_ = slotW_[readIdx];
                latestH_ = slotH_[readIdx];
                hasSignal_ = true;
                ++frameSeq_;
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            }
        }

        glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlign);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPackBuf));
        writeIdx_ = readIdx;
    }

    bool initialized_ = false;
    GLuint fbo_ = 0;
    GLuint rbo_ = 0;
    GLuint pbos_[2] = {0, 0};
    int fboW_ = 0;
    int fboH_ = 0;
    int pboCapW_ = 0;
    int pboCapH_ = 0;
    int writeIdx_ = 0;
    bool slotValid_[2] = {false, false};
    int slotW_[2] = {0, 0};
    int slotH_[2] = {0, 0};
    GLint offscreenPrevReadFbo_ = 0;
    GLint offscreenPrevDrawFbo_ = 0;
    GLint offscreenPrevReadBuf_ = GL_BACK;

    mutable std::mutex mutex_;
    std::vector<uint8_t> latestPixels_;
    int latestW_ = 0;
    int latestH_ = 0;
    bool hasSignal_ = false;
    uint64_t frameSeq_ = 0;
};

} // namespace FatakdaTheme
