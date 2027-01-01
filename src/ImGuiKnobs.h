#pragma once

#include "imgui.h"
#include "ModulationEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace FatakdaUI {

struct KnobStyle {
    float diameter = 36.0f;
    float cellWidth = 66.0f;
    float dragPixels = 150.0f;
    bool bipolar = false;
    bool logarithmic = false;
    bool showModIndicator = false;
    float modulatedValue = 0.0f;
    ImU32 accentColor = IM_COL32(17, 157, 164, 255); // #119DA4 Teal
    ImU32 modColor = IM_COL32(206, 164, 12, 240);    // #CEA40C Gold
    const char* tooltip = nullptr;
};

namespace detail {

inline float valueToNorm(float value, float minVal, float maxVal, bool logarithmic) {
    if (maxVal <= minVal) return 0.0f;
    float clamped = std::clamp(value, minVal, maxVal);
    if (logarithmic && minVal > 0.0f) {
        return std::log(clamped / minVal) / std::log(maxVal / minVal);
    }
    return (clamped - minVal) / (maxVal - minVal);
}

inline float normToValue(float norm, float minVal, float maxVal, bool logarithmic) {
    float t = std::clamp(norm, 0.0f, 1.0f);
    if (logarithmic && minVal > 0.0f && maxVal > minVal) {
        return minVal * std::pow(maxVal / minVal, t);
    }
    return minVal + t * (maxVal - minVal);
}

inline bool handleKnobInteraction(ImGuiID id,
                                  const KnobStyle& opt,
                                  float minVal,
                                  float maxVal,
                                  float defaultVal,
                                  float* value) {
    static ImGuiID s_dragId = 0;
    static float s_dragNorm = 0.0f;

    bool changed = false;
    ImGuiIO& io = ImGui::GetIO();

    bool justActivated = ImGui::IsItemActivated();
    if (justActivated) {
        s_dragId = id;
        s_dragNorm = valueToNorm(*value, minVal, maxVal, opt.logarithmic);
    }

    if (!justActivated && ImGui::IsItemActive() && s_dragId == id) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) && io.MouseDelta.y != 0.0f) {
            float sweepPx = (opt.dragPixels > 0.0f) ? opt.dragPixels : 150.0f;
            float fineScale = io.KeyShift ? 0.25f : 1.0f;
            s_dragNorm = std::clamp(s_dragNorm - (io.MouseDelta.y / sweepPx) * fineScale, 0.0f, 1.0f);
            float nextVal = normToValue(s_dragNorm, minVal, maxVal, opt.logarithmic);
            if (nextVal != *value) {
                *value = nextVal;
                changed = true;
            }
        }
    } else if (s_dragId == id && !ImGui::IsItemActive()) {
        s_dragId = 0;
    }

    const bool resetMod = io.ConfigMacOSXBehaviors ? io.KeySuper : io.KeyCtrl;
    if (ImGui::IsItemHovered() &&
        (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
         (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && resetMod))) {
        float resetVal = std::clamp(defaultVal, minVal, maxVal);
        s_dragNorm = valueToNorm(resetVal, minVal, maxVal, opt.logarithmic);
        if (*value != resetVal) {
            *value = resetVal;
            changed = true;
        }
    }

    return changed;
}

inline void drawKnobVisual(ImDrawList* dl,
                           const ImVec2& center,
                           float radius,
                           float norm,
                           float zeroNorm,
                           float modNorm,
                           bool hovered,
                           bool active,
                           const KnobStyle& opt) {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kAngleMin = 0.75f * kPi;   // 7:30 o'clock (Y-down screen coords)
    constexpr float kAngleMax = 2.25f * kPi;   // 4:30 o'clock
    constexpr float kAngleSpan = kAngleMax - kAngleMin;

    const float valAngle = kAngleMin + std::clamp(norm, 0.0f, 1.0f) * kAngleSpan;
    const float trackRadius = radius;
    const float bodyRadius = std::max(4.0f, radius - 2.6f);
    const float arcThickness = std::max(1.8f, radius * 0.12f);

    const float alphaMul = ImGui::GetStyle().Alpha;
    auto applyAlpha = [alphaMul](ImU32 col) -> ImU32 {
        ImU32 a = (col >> IM_COL32_A_SHIFT) & 0xFFu;
        ImU32 scaled = static_cast<ImU32>(std::clamp(static_cast<float>(a) * alphaMul, 0.0f, 255.0f));
        return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (scaled << IM_COL32_A_SHIFT);
    };

    // Subtle background 270-degree track arc
    dl->PathArcTo(center, trackRadius, kAngleMin, kAngleMax, 36);
    dl->PathStroke(applyAlpha(IM_COL32(38, 36, 40, 180)), arcThickness);

    // Active value arc (subtle palette accent around rim)
    float arcStart = opt.bipolar ? (kAngleMin + std::clamp(zeroNorm, 0.0f, 1.0f) * kAngleSpan) : kAngleMin;
    float a0 = std::min(arcStart, valAngle);
    float a1 = std::max(arcStart, valAngle);
    if (a1 - a0 > 0.005f) {
        dl->PathArcTo(center, trackRadius, a0, a1, 32);
        dl->PathStroke(applyAlpha(opt.accentColor), arcThickness);
    }

    // Bipolar 12-o'clock reference tick
    if (opt.bipolar) {
        float aZero = kAngleMin + std::clamp(zeroNorm, 0.0f, 1.0f) * kAngleSpan;
        ImVec2 t0(center.x + std::cos(aZero) * (trackRadius - 1.5f),
                  center.y + std::sin(aZero) * (trackRadius - 1.5f));
        ImVec2 t1(center.x + std::cos(aZero) * (trackRadius + 2.2f),
                  center.y + std::sin(aZero) * (trackRadius + 2.2f));
        dl->AddLine(t0, t1, applyAlpha(IM_COL32(215, 215, 220, 200)), 1.2f);
    }

    // Live modulation outer ring & marker dot
    if (opt.showModIndicator) {
        float modAngle = kAngleMin + std::clamp(modNorm, 0.0f, 1.0f) * kAngleSpan;
        float m0 = std::min(valAngle, modAngle);
        float m1 = std::max(valAngle, modAngle);
        if (m1 - m0 > 0.005f) {
            dl->PathArcTo(center, trackRadius + 2.3f, m0, m1, 24);
            dl->PathStroke(applyAlpha(opt.modColor), 1.8f);
        }
        ImVec2 modDot(center.x + std::cos(modAngle) * (trackRadius + 2.3f),
                      center.y + std::sin(modAngle) * (trackRadius + 2.3f));
        dl->AddCircleFilled(modDot, 2.2f, applyAlpha(opt.modColor), 12);
    }

    // Solid #1B1B1E matte dark rotary cap with subtle hover elevation
    ImU32 bodyCol = active  ? IM_COL32(46, 44, 50, 255)
                  : hovered ? IM_COL32(36, 35, 40, 255)
                            : IM_COL32(27, 27, 30, 255);
    ImU32 rimCol = (hovered || active) ? opt.accentColor : IM_COL32(52, 50, 56, 200);

    dl->AddCircleFilled(center, bodyRadius, applyAlpha(bodyCol), 32);
    dl->AddCircle(center, bodyRadius, applyAlpha(rimCol), 32, (hovered || active) ? 1.4f : 1.0f);

    // Bold crisp #FBFFFE white wiper needle
    ImVec2 pInner(center.x + std::cos(valAngle) * (bodyRadius * 0.22f),
                  center.y + std::sin(valAngle) * (bodyRadius * 0.22f));
    ImVec2 pOuter(center.x + std::cos(valAngle) * (bodyRadius * 0.88f),
                  center.y + std::sin(valAngle) * (bodyRadius * 0.88f));
    dl->AddLine(pInner, pOuter, applyAlpha(IM_COL32(251, 255, 254, 255)), std::max(2.0f, radius * 0.16f));
}

} // namespace detail

inline bool KnobFloat(const char* label,
                      const char* id,
                      float* value,
                      float minVal,
                      float maxVal,
                      float defaultVal,
                      const char* format,
                      const KnobStyle& opt = {}) {
    bool changed = false;
    ImGui::BeginGroup();

    const bool hasLabel = (label && label[0] != '\0');
    const ImVec2 labelSize = hasLabel ? ImGui::CalcTextSize(label) : ImVec2(0.0f, 0.0f);

    char valBuf[64];
    std::snprintf(valBuf, sizeof(valBuf), format ? format : "%.2f", *value);
    ImGui::PushFont(nullptr, std::max(10.0f, ImGui::GetStyle().FontSizeBase * 0.78f));
    const ImVec2 valSize = ImGui::CalcTextSize(valBuf);
    ImGui::PopFont();

    const float dialSpan = opt.diameter + 4.0f;
    const float slotW = std::max({opt.cellWidth, dialSpan, labelSize.x + 2.0f, valSize.x + 2.0f});
    const float startX = ImGui::GetCursorPosX();

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 2.0f));
    if (hasLabel) {
        ImGui::SetCursorPosX(startX + (slotW - labelSize.x) * 0.5f);
        ImGui::TextColored(ImVec4(0.984f, 1.0f, 0.996f, 1.0f), "%s", label);
    }

    const float hitH = opt.diameter + 4.0f;
    ImGui::InvisibleButton(id, ImVec2(slotW, hitH));
    ImGuiID itemId = ImGui::GetItemID();
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    changed |= detail::handleKnobInteraction(itemId, opt, minVal, maxVal, defaultVal, value);

    // Optional right-click popup for exact keyboard entry or default reset
    if (ImGui::BeginPopupContextItem(nullptr, ImGuiPopupFlags_MouseButtonRight)) {
        ImGui::TextDisabled("%s", hasLabel ? label : "Value");
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::DragFloat("##ExactVal", value, (maxVal - minVal) * 0.005f, minVal, maxVal, format)) {
            *value = std::clamp(*value, minVal, maxVal);
            changed = true;
        }
        if (ImGui::Button("Reset", ImVec2(110.0f, 0.0f))) {
            *value = std::clamp(defaultVal, minVal, maxVal);
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (opt.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", opt.tooltip);
    }

    const ImVec2 rMin = ImGui::GetItemRectMin();
    const ImVec2 rMax = ImGui::GetItemRectMax();
    const ImVec2 center((rMin.x + rMax.x) * 0.5f, (rMin.y + rMax.y) * 0.5f);
    const float radius = opt.diameter * 0.5f;

    const float norm = detail::valueToNorm(*value, minVal, maxVal, opt.logarithmic);
    const float zeroNorm = detail::valueToNorm(std::clamp(0.0f, minVal, maxVal), minVal, maxVal, opt.logarithmic);
    const float modNorm = opt.showModIndicator
        ? detail::valueToNorm(opt.modulatedValue, minVal, maxVal, opt.logarithmic)
        : norm;

    detail::drawKnobVisual(ImGui::GetWindowDrawList(), center, radius, norm, zeroNorm, modNorm, hovered, active, opt);

    // Value text directly below dial
    std::snprintf(valBuf, sizeof(valBuf), format ? format : "%.2f", *value);
    ImGui::PushFont(nullptr, std::max(10.0f, ImGui::GetStyle().FontSizeBase * 0.78f));
    const ImVec2 curValSize = ImGui::CalcTextSize(valBuf);
    ImGui::SetCursorPosX(startX + (slotW - curValSize.x) * 0.5f);
    if (opt.showModIndicator) {
        ImGui::TextColored(ImVec4(0.808f, 0.643f, 0.047f, 1.0f), "%s", valBuf);
    } else {
        ImGui::TextColored(ImVec4(0.88f, 0.88f, 0.90f, 0.92f), "%s", valBuf);
    }
    ImGui::PopFont();

    ImGui::PopStyleVar();
    ImGui::EndGroup();
    return changed;
}

inline bool KnobInt(const char* label,
                    const char* id,
                    int* value,
                    int minVal,
                    int maxVal,
                    int defaultVal,
                    const char* format = "%d",
                    const KnobStyle& opt = {}) {
    static ImGuiID s_intDragId = 0;
    static float s_intDragNorm = 0.0f;

    bool changed = false;
    ImGui::BeginGroup();

    const bool hasLabel = (label && label[0] != '\0');
    const ImVec2 labelSize = hasLabel ? ImGui::CalcTextSize(label) : ImVec2(0.0f, 0.0f);

    char valBuf[64];
    std::snprintf(valBuf, sizeof(valBuf), format ? format : "%d", *value);
    ImGui::PushFont(nullptr, std::max(10.0f, ImGui::GetStyle().FontSizeBase * 0.78f));
    const ImVec2 valSize = ImGui::CalcTextSize(valBuf);
    ImGui::PopFont();

    const float dialSpan = opt.diameter + 4.0f;
    const float slotW = std::max({opt.cellWidth, dialSpan, labelSize.x + 2.0f, valSize.x + 2.0f});
    const float startX = ImGui::GetCursorPosX();

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 2.0f));
    if (hasLabel) {
        ImGui::SetCursorPosX(startX + (slotW - labelSize.x) * 0.5f);
        ImGui::TextColored(ImVec4(0.984f, 1.0f, 0.996f, 1.0f), "%s", label);
    }

    const float hitH = opt.diameter + 4.0f;
    ImGui::InvisibleButton(id, ImVec2(slotW, hitH));
    ImGuiID itemId = ImGui::GetItemID();
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();

    bool justActivated = ImGui::IsItemActivated();
    if (justActivated) {
        s_intDragId = itemId;
        s_intDragNorm = detail::valueToNorm(static_cast<float>(*value),
                                            static_cast<float>(minVal),
                                            static_cast<float>(maxVal),
                                            false);
    }
    if (!justActivated && active && s_intDragId == itemId) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) && io.MouseDelta.y != 0.0f) {
            float sweepPx = (opt.dragPixels > 0.0f) ? opt.dragPixels : 120.0f;
            float fineScale = io.KeyShift ? 0.35f : 1.0f;
            s_intDragNorm = std::clamp(s_intDragNorm - (io.MouseDelta.y / sweepPx) * fineScale, 0.0f, 1.0f);
            int nextVal = static_cast<int>(std::lround(
                static_cast<float>(minVal) + s_intDragNorm * static_cast<float>(maxVal - minVal)));
            nextVal = std::clamp(nextVal, minVal, maxVal);
            if (nextVal != *value) {
                *value = nextVal;
                changed = true;
            }
        }
    } else if (s_intDragId == itemId && !active) {
        s_intDragId = 0;
    }

    const bool resetMod = io.ConfigMacOSXBehaviors ? io.KeySuper : io.KeyCtrl;
    if (hovered &&
        (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
         (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && resetMod))) {
        int resetVal = std::clamp(defaultVal, minVal, maxVal);
        s_intDragNorm = detail::valueToNorm(static_cast<float>(resetVal),
                                            static_cast<float>(minVal),
                                            static_cast<float>(maxVal),
                                            false);
        if (*value != resetVal) {
            *value = resetVal;
            changed = true;
        }
    }

    if (ImGui::BeginPopupContextItem(nullptr, ImGuiPopupFlags_MouseButtonRight)) {
        ImGui::TextDisabled("%s", hasLabel ? label : "Value");
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::DragInt("##ExactIntVal", value, 0.25f, minVal, maxVal, format)) {
            *value = std::clamp(*value, minVal, maxVal);
            changed = true;
        }
        if (ImGui::Button("Reset", ImVec2(110.0f, 0.0f))) {
            *value = std::clamp(defaultVal, minVal, maxVal);
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (opt.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", opt.tooltip);
    }

    const ImVec2 rMin = ImGui::GetItemRectMin();
    const ImVec2 rMax = ImGui::GetItemRectMax();
    const ImVec2 center((rMin.x + rMax.x) * 0.5f, (rMin.y + rMax.y) * 0.5f);
    const float radius = opt.diameter * 0.5f;

    const float norm = detail::valueToNorm(static_cast<float>(*value),
                                           static_cast<float>(minVal),
                                           static_cast<float>(maxVal),
                                           false);
    detail::drawKnobVisual(ImGui::GetWindowDrawList(), center, radius, norm, 0.0f, norm, hovered, active, opt);

    std::snprintf(valBuf, sizeof(valBuf), format ? format : "%d", *value);
    ImGui::PushFont(nullptr, std::max(10.0f, ImGui::GetStyle().FontSizeBase * 0.78f));
    const ImVec2 curValSize = ImGui::CalcTextSize(valBuf);
    ImGui::SetCursorPosX(startX + (slotW - curValSize.x) * 0.5f);
    ImGui::TextColored(ImVec4(0.88f, 0.88f, 0.90f, 0.92f), "%s", valBuf);
    ImGui::PopFont();

    ImGui::PopStyleVar();
    ImGui::EndGroup();
    return changed;
}

// Compact parameter tile: main rotary knob (with live modulation rim indicator)
// paired side-by-side with Mod Source selector + mini bipolar Depth knob.
inline bool ModulatedKnobTile(const char* label,
                              const char* idTag,
                              float* value,
                              float minVal,
                              float maxVal,
                              float defaultVal,
                              const char* format,
                              ParamModulation& pm,
                              float modulatedVal,
                              float tileWidth = 148.0f,
                              bool bipolar = false,
                              ImU32 accentColor = IM_COL32(17, 157, 164, 255),
                              const char* tooltip = nullptr,
                              bool showBorder = false) {
    ImGui::PushID(idTag);
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 2.0f));
    if (showBorder) {
        ImGui::Dummy(ImVec2(tileWidth, 2.0f));
        ImGui::Indent(4.0f);
    }

    const float dialDiam = 32.0f;
    const float dialCell = std::clamp(tileWidth * 0.36f, 44.0f, 56.0f);
    const float rightW = std::max(64.0f, tileWidth - dialCell - 8.0f);

    // Left: main parameter dial
    KnobStyle mainOpt;
    mainOpt.diameter = dialDiam;
    mainOpt.cellWidth = dialCell;
    mainOpt.bipolar = bipolar;
    mainOpt.accentColor = accentColor;
    mainOpt.showModIndicator = (pm.source != 0);
    mainOpt.modulatedValue = modulatedVal;
    mainOpt.tooltip = tooltip;

    bool changed = KnobFloat(label, "##Main", value, minVal, maxVal, defaultVal, format, mainOpt);
    ImGui::SameLine(0.0f, 4.0f);

    // Right: Mod source combo stacked cleanly over compact bipolar Depth knob
    ImGui::BeginGroup();
    const float modTopPad = std::max(0.0f, (ImGui::GetFrameHeight() * 0.45f));
    ImGui::Dummy(ImVec2(1.0f, modTopPad));

    const char* modSources[] = { "No Mod", "AD Env", "LFO", "RMS" };
    ImGui::SetNextItemWidth(rightW);
    ImGui::Combo("##Src", &pm.source, modSources, 4);

    ImGui::BeginDisabled(pm.source == 0);
    KnobStyle depthOpt;
    depthOpt.diameter = 20.0f;
    depthOpt.cellWidth = rightW;
    depthOpt.dragPixels = 110.0f;
    depthOpt.bipolar = true;
    depthOpt.accentColor = IM_COL32(206, 164, 12, 255); // #CEA40C Gold
    depthOpt.tooltip = "Modulation Depth (-100% to +100%; double-click to reset)";
    KnobFloat(nullptr, "##Depth", &pm.depth, -1.0f, 1.0f, 0.5f, "%+.2f", depthOpt);
    ImGui::EndDisabled();

    ImGui::EndGroup();
    if (showBorder) {
        ImGui::Unindent(4.0f);
        ImGui::Dummy(ImVec2(tileWidth, 2.0f));
    }
    ImGui::PopStyleVar();
    ImGui::EndGroup();

    if (showBorder) {
        const ImVec2 rectMin = ImGui::GetItemRectMin();
        const ImVec2 rectMax(rectMin.x + tileWidth, ImGui::GetItemRectMax().y);
        ImGui::GetWindowDrawList()->AddRect(rectMin, rectMax, IM_COL32(95, 90, 96, 190), 8.0f);
    }

    ImGui::PopID();
    return changed;
}

} // namespace FatakdaUI
