#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "AudioEngine.h"
#include "PlatformPaths.h"
#include "MediaLayer.h"
#include "ModulationEngine.h"
#include "ProjectMLayer.h"
#include "VisualAutomation.h"
#include "VisualRenderer.h"

struct PresetState {
    // Beat-tracking range & 2x mode (input device, LP filter, and onset detection are global)
    float minBpm = 50.0f;
    float maxBpm = 200.0f;
    bool doubleTime = false;

    // Synthesis & duotone visuals
    VisualParams visual;
    bool autoShape1 = false;
    bool autoShape2 = false;
    bool moodEnabled = false;
    int moodMorphBeatsChoice = 2;
    bool autoColorEnabled = false;

    // Modulators & assignments
    TransientADEnvelope adEnvelope;
    TempoSyncedLFO tempoLFO;
    AudioRMSModulator rmsMod;
    ParamModulation modZoom1;
    ParamModulation modSpeed1;
    ParamModulation modZoom2;
    ParamModulation modSpeed2;
    ParamModulation modMixAmount;
    ParamModulation modMidpoint;
    ParamModulation modThreshold;
    ParamModulation modFlash;

    // Media overlay reactivity & dropped source paths (file or folder paths)
    MediaOverlayParams media;
    std::vector<std::string> mediaPaths;

    // MilkDrop (projectM) visualizer layer & active folder / .milk preset path
    MilkdropParams milk;
    std::string milkFolderPath;
    std::string milkPresetPath;
};

struct PresetEntry {
    std::string name;
    std::string path;
};

class PresetManager {
public:
    explicit PresetManager(std::string customDir = "")
        : m_dir(customDir.empty() ? defaultPresetsDirectory() : std::move(customDir)) {
        refresh();
    }

    const std::string& getDirectory() const { return m_dir; }
    const std::vector<PresetEntry>& getPresets() const { return m_presets; }

    std::string presetFilePathForName(const std::string& cleanName) const {
        if (cleanName.empty()) {
            return {};
        }
        const std::filesystem::path dirPath = PlatformPaths::pathFromUtf8(m_dir);
        return PlatformPaths::pathToUtf8(dirPath / PlatformPaths::pathFromUtf8(cleanName + ".preset"));
    }

    bool ensureDirectoryExists() const {
        std::error_code ec;
        const std::filesystem::path dirPath = PlatformPaths::pathFromUtf8(m_dir);
        if (std::filesystem::exists(dirPath, ec)) {
            return std::filesystem::is_directory(dirPath, ec) && !ec;
        }
        std::filesystem::create_directories(dirPath, ec);
        return !ec && std::filesystem::is_directory(dirPath, ec);
    }

    std::string resolveRevealPath(int index, bool& outIsFile, bool& outNeedsRefresh) const {
        outIsFile = false;
        outNeedsRefresh = false;
        auto toAbsUtf8 = [](const std::filesystem::path& p) -> std::string {
            std::error_code ec;
            std::filesystem::path absP = p.is_relative() ? std::filesystem::absolute(p, ec) : p;
            return PlatformPaths::pathToUtf8(ec ? p : absP);
        };

        if (index >= 0 && index < static_cast<int>(m_presets.size())) {
            std::error_code ec;
            const std::filesystem::path filePath = PlatformPaths::pathFromUtf8(m_presets[static_cast<size_t>(index)].path);
            if (std::filesystem::exists(filePath, ec) && std::filesystem::is_regular_file(filePath, ec)) {
                outIsFile = true;
                return toAbsUtf8(filePath);
            }
            outNeedsRefresh = true;
        }

        ensureDirectoryExists();
        return toAbsUtf8(PlatformPaths::pathFromUtf8(m_dir));
    }

    static std::string defaultPresetsDirectory() {
        return PlatformPaths::appSupportSubpath("presets", "presets");
    }

    static std::string sanitizeName(const std::string& rawName) {
        std::string out;
        out.reserve(rawName.size());
        for (unsigned char ch : rawName) {
            if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
                ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
                out.push_back('_');
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
        // Trim leading/trailing whitespace and dots so hidden/relative names are avoided
        auto isTrim = [](char c) { return c == ' ' || c == '\t' || c == '.'; };
        while (!out.empty() && isTrim(out.front())) out.erase(out.begin());
        while (!out.empty() && isTrim(out.back())) out.pop_back();
        if (out.size() > 80) out.resize(80);
        return out;
    }

    void refresh() {
        m_presets.clear();
        std::error_code ec;
        const std::filesystem::path dirPath = PlatformPaths::pathFromUtf8(m_dir);
        if (!std::filesystem::exists(dirPath, ec)) {
            return;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dirPath, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (entry.path().extension() == ".preset") {
                m_presets.push_back({PlatformPaths::pathToUtf8(entry.path().stem()), PlatformPaths::pathToUtf8(entry.path())});
            }
        }
        std::sort(m_presets.begin(), m_presets.end(), [](const PresetEntry& a, const PresetEntry& b) {
            return a.name < b.name;
        });
    }

    static PresetState capture(const AudioEngine& audio,
                               const VisualParams& visualParams,
                               const NoiseLayerRandomizer& rand1,
                               const NoiseLayerRandomizer& rand2,
                               const MoodMachine& moodMachine,
                               bool autoColorEnabled,
                               const ModulationSystem& modSystem,
                               const MediaOverlayParams& mediaParams,
                               const MediaLayer& mediaLayer,
                               const MilkdropParams& milkParams,
                               const ProjectMLayer& projectMLayer) {
        PresetState s;
        double minT = 50.0, maxT = 200.0;
        audio.getTempoRange(minT, maxT);
        s.minBpm = static_cast<float>(minT);
        s.maxBpm = static_cast<float>(maxT);
        s.doubleTime = audio.isDoubleTimeEnabled();

        s.visual = visualParams;
        s.autoShape1 = rand1.enabled;
        s.autoShape2 = rand2.enabled;
        s.moodEnabled = moodMachine.enabled;
        s.moodMorphBeatsChoice = moodMachine.morphBeatsChoice;
        s.autoColorEnabled = !s.moodEnabled && autoColorEnabled;

        s.adEnvelope.attackTime = modSystem.adEnvelope.attackTime;
        s.adEnvelope.decayBeatsChoice = modSystem.adEnvelope.decayBeatsChoice;
        s.adEnvelope.decayCurveMode = modSystem.adEnvelope.decayCurveMode;
        s.tempoLFO.waveform = modSystem.tempoLFO.waveform;
        s.tempoLFO.rateDivision = modSystem.tempoLFO.rateDivision;
        s.rmsMod.sensitivity = modSystem.rmsMod.sensitivity;
        s.rmsMod.smoothing = modSystem.rmsMod.smoothing;

        s.modZoom1 = modSystem.modZoom1;
        s.modSpeed1 = modSystem.modSpeed1;
        s.modZoom2 = modSystem.modZoom2;
        s.modSpeed2 = modSystem.modSpeed2;
        s.modMixAmount = modSystem.modMixAmount;
        s.modMidpoint = modSystem.modMidpoint;
        s.modThreshold = modSystem.modThreshold;
        s.modFlash = modSystem.modFlash;

        s.media = mediaParams;
        s.mediaPaths = mediaLayer.getSourcePaths();

        s.milk = milkParams;
        s.milkFolderPath = projectMLayer.folderPath();
        s.milkPresetPath = projectMLayer.activePresetPath();
        return s;
    }

    static void apply(const PresetState& rawState,
                      AudioEngine& audio,
                      float& uiMinBpmVal,
                      float& uiMaxBpmVal,
                      VisualParams& visualParams,
                      NoiseLayerRandomizer& rand1,
                      NoiseLayerRandomizer& rand2,
                      MoodMachine& moodMachine,
                      bool& autoColorEnabled,
                      ModulationSystem& modSystem,
                      MediaOverlayParams& mediaParams,
                      const MediaLayer& mediaLayer,
                      MilkdropParams& milkParams,
                      uint64_t& lastAppliedPaletteGen,
                      float& shaderFlash) {
        PresetState s = clamped(rawState);

        // Only tempo range & Auto-mode 2x apply per-preset; tempo source, manual BPM,
        // time signature, input device, LP filter & onset detection remain global.
        audio.setTempoRange(static_cast<double>(s.minBpm), static_cast<double>(s.maxBpm));
        if (!audio.isBeatTrackerBypassed()) {
            audio.setDoubleTimeEnabled(s.doubleTime);
        }

        uiMinBpmVal = s.minBpm;
        uiMaxBpmVal = s.maxBpm;

        visualParams = s.visual;
        if (!visualParams.transientFlashEnabled) {
            shaderFlash = 0.0f;
        }

        rand1.setEnabled(s.autoShape1);
        rand2.setEnabled(s.autoShape2);

        moodMachine.morphBeatsChoice = s.moodMorphBeatsChoice;
        if (s.moodEnabled) {
            autoColorEnabled = false;
            moodMachine.setEnabled(true, visualParams.twoTonr.color1);
        } else {
            moodMachine.setEnabled(false, visualParams.twoTonr.color1);
            autoColorEnabled = s.autoColorEnabled;
            if (autoColorEnabled && mediaLayer.hasExtractedPalette()) {
                mediaLayer.copyExtractedColors(visualParams.twoTonr.color1, visualParams.twoTonr.color2);
                lastAppliedPaletteGen = mediaLayer.getPaletteGeneration();
            }
        }

        modSystem.adEnvelope.attackTime = s.adEnvelope.attackTime;
        modSystem.adEnvelope.decayBeatsChoice = s.adEnvelope.decayBeatsChoice;
        modSystem.adEnvelope.decayCurveMode = s.adEnvelope.decayCurveMode;
        modSystem.tempoLFO.waveform = s.tempoLFO.waveform;
        modSystem.tempoLFO.rateDivision = s.tempoLFO.rateDivision;
        modSystem.rmsMod.sensitivity = s.rmsMod.sensitivity;
        modSystem.rmsMod.smoothing = s.rmsMod.smoothing;

        modSystem.modZoom1 = s.modZoom1;
        modSystem.modSpeed1 = s.modSpeed1;
        modSystem.modZoom2 = s.modZoom2;
        modSystem.modSpeed2 = s.modSpeed2;
        modSystem.modMixAmount = s.modMixAmount;
        modSystem.modMidpoint = s.modMidpoint;
        modSystem.modThreshold = s.modThreshold;
        modSystem.modFlash = s.modFlash;

        mediaParams = s.media;
        milkParams = s.milk;
    }

    bool savePreset(const std::string& rawName, const PresetState& state, int& outSelectedIdx) {
        std::string cleanName = sanitizeName(rawName);
        if (cleanName.empty()) {
            return false;
        }

        if (!ensureDirectoryExists()) {
            return false;
        }

        std::string filePath = presetFilePathForName(cleanName);
        if (filePath.empty() || !writeStateToFile(filePath, clamped(state))) {
            return false;
        }

        refresh();
        outSelectedIdx = findPresetIndex(cleanName);
        return true;
    }

    bool loadPreset(int index, PresetState& outState) const {
        if (index < 0 || index >= static_cast<int>(m_presets.size())) {
            return false;
        }
        return readStateFromFile(m_presets[static_cast<size_t>(index)].path, outState);
    }

    bool deletePreset(int index) {
        if (index < 0 || index >= static_cast<int>(m_presets.size())) {
            return false;
        }
        std::error_code ec;
        bool removed = std::filesystem::remove(PlatformPaths::pathFromUtf8(m_presets[static_cast<size_t>(index)].path), ec);
        refresh();
        return removed && !ec;
    }

    int findPresetIndex(const std::string& name) const {
        for (size_t i = 0; i < m_presets.size(); ++i) {
            if (m_presets[i].name == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    static bool writeStateToFile(const std::string& path, const PresetState& s) {
        std::ofstream out(PlatformPaths::pathFromUtf8(path), std::ios::trunc);
        if (!out.is_open()) {
            return false;
        }

        out << "# Fatakda v2 Preset v1\n";
        out << std::setprecision(7);

        auto writeBfg = [&](const char* prefix, const BFGener8rParams& b, bool autoShape) {
            out << prefix << ".basis=" << b.basis << "\n";
            out << prefix << ".zoom=" << b.zoom << "\n";
            out << prefix << ".speed=" << b.speed << "\n";
            out << prefix << ".octaves=" << b.octaves << "\n";
            out << prefix << ".lacunarity=" << b.lacunarity << "\n";
            out << prefix << ".gain=" << b.gain << "\n";
            out << prefix << ".seed=" << b.seed << "\n";
            out << prefix << ".autoShape=" << (autoShape ? 1 : 0) << "\n";
        };

        auto writeMod = [&](const char* key, const ParamModulation& pm) {
            out << key << ".source=" << pm.source << "\n";
            out << key << ".depth=" << pm.depth << "\n";
        };

        out << "audio.minBpm=" << s.minBpm << "\n";
        out << "audio.maxBpm=" << s.maxBpm << "\n";
        out << "audio.doubleTime=" << (s.doubleTime ? 1 : 0) << "\n";

        writeBfg("bfg1", s.visual.bfg1, s.autoShape1);
        writeBfg("bfg2", s.visual.bfg2, s.autoShape2);

        out << "mixer.mode=" << s.visual.modemixr.mode << "\n";
        out << "mixer.mixAmount=" << s.visual.modemixr.mixAmount << "\n";

        out << "toner.color1=" << s.visual.twoTonr.color1[0] << " "
                               << s.visual.twoTonr.color1[1] << " "
                               << s.visual.twoTonr.color1[2] << "\n";
        out << "toner.color2=" << s.visual.twoTonr.color2[0] << " "
                               << s.visual.twoTonr.color2[1] << " "
                               << s.visual.twoTonr.color2[2] << "\n";
        out << "toner.midpoint=" << s.visual.twoTonr.midpoint << "\n";
        out << "toner.threshold=" << s.visual.twoTonr.threshold << "\n";
        out << "toner.invert=" << (s.visual.twoTonr.invert ? 1 : 0) << "\n";
        out << "toner.moodEnabled=" << (s.moodEnabled ? 1 : 0) << "\n";
        out << "toner.moodMorphBeatsChoice=" << s.moodMorphBeatsChoice << "\n";
        out << "toner.autoColorEnabled=" << (s.autoColorEnabled ? 1 : 0) << "\n";

        out << "vis.baseDrift=" << s.visual.baseDrift << "\n";
        out << "vis.audioRmsMod=" << s.visual.audioRmsMod << "\n";
        out << "vis.transientFlashEnabled=" << (s.visual.transientFlashEnabled ? 1 : 0) << "\n";
        out << "vis.transientFlash=" << s.visual.transientFlash << "\n";

        out << "mod.ad.attackTime=" << s.adEnvelope.attackTime << "\n";
        out << "mod.ad.decayBeatsChoice=" << s.adEnvelope.decayBeatsChoice << "\n";
        out << "mod.ad.decayCurveMode=" << s.adEnvelope.decayCurveMode << "\n";
        out << "mod.lfo.waveform=" << s.tempoLFO.waveform << "\n";
        out << "mod.lfo.rateDivision=" << s.tempoLFO.rateDivision << "\n";
        out << "mod.rms.sensitivity=" << s.rmsMod.sensitivity << "\n";
        out << "mod.rms.smoothing=" << s.rmsMod.smoothing << "\n";

        writeMod("assign.zoom1", s.modZoom1);
        writeMod("assign.speed1", s.modSpeed1);
        writeMod("assign.zoom2", s.modZoom2);
        writeMod("assign.speed2", s.modSpeed2);
        writeMod("assign.mixAmount", s.modMixAmount);
        writeMod("assign.midpoint", s.modMidpoint);
        writeMod("assign.threshold", s.modThreshold);
        writeMod("assign.flash", s.modFlash);

        out << "media.baseScale=" << s.media.baseScale << "\n";
        out << "media.opacity=" << s.media.opacity << "\n";
        out << "media.lfoAxis=" << s.media.lfoAxis << "\n";
        out << "media.lfoMoveAmount=" << s.media.lfoMoveAmount << "\n";
        out << "media.bounceDepth=" << s.media.bounceDepth << "\n";
        out << "media.rmsZoomFactor=" << s.media.rmsZoomFactor << "\n";
        out << "media.rmsSmoothing=" << s.media.rmsSmoothing << "\n";
        out << "media.autoCycleMode=" << s.media.autoCycleMode << "\n";
        out << "media.shuffle=" << (s.media.shuffle ? 1 : 0) << "\n";
        out << "media.pathCount=" << s.mediaPaths.size() << "\n";
        for (size_t i = 0; i < s.mediaPaths.size(); ++i) {
            std::string cleanPath = s.mediaPaths[i];
            cleanPath.erase(std::remove(cleanPath.begin(), cleanPath.end(), '\n'), cleanPath.end());
            cleanPath.erase(std::remove(cleanPath.begin(), cleanPath.end(), '\r'), cleanPath.end());
            out << "media.path." << i << "=" << cleanPath << "\n";
        }

        auto stripNewlines = [](std::string str) {
            str.erase(std::remove(str.begin(), str.end(), '\n'), str.end());
            str.erase(std::remove(str.begin(), str.end(), '\r'), str.end());
            return str;
        };
        out << "milk.enabled=" << (s.milk.enabled ? 1 : 0) << "\n";
        out << "milk.layerOrder=" << s.milk.layerOrder << "\n";
        out << "milk.blendMode=" << s.milk.blendMode << "\n";
        out << "milk.opacity=" << s.milk.opacity << "\n";
        out << "milk.tintTwoTonr=" << (s.milk.tintTwoTonr ? 1 : 0) << "\n";
        out << "milk.shuffle=" << (s.milk.shuffle ? 1 : 0) << "\n";
        out << "milk.hardCut=" << (s.milk.hardCut ? 1 : 0) << "\n";
        out << "milk.autoCycleMode=" << s.milk.autoCycleMode << "\n";
        out << "milk.beatSensitivity=" << s.milk.beatSensitivity << "\n";
        out << "milk.softCutDuration=" << s.milk.softCutDuration << "\n";
        out << "milk.folderPath=" << stripNewlines(s.milkFolderPath) << "\n";
        out << "milk.presetPath=" << stripNewlines(s.milkPresetPath) << "\n";

        return out.good();
    }

    static bool readStateFromFile(const std::string& path, PresetState& outState) {
        std::ifstream in(PlatformPaths::pathFromUtf8(path));
        if (!in.is_open()) {
            return false;
        }

        std::unordered_map<std::string, std::string> kv;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line[start] == '#') continue;
            size_t eq = line.find('=', start);
            if (eq == std::string::npos) continue;
            std::string k = line.substr(start, eq - start);
            while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
            std::string v = line.substr(eq + 1);
            size_t vStart = v.find_first_not_of(" \t");
            v = (vStart == std::string::npos) ? "" : v.substr(vStart);
            kv[k] = v;
        }
        if (kv.empty()) {
            return false;
        }

        PresetState s;

        auto getFloat = [&](const char* key, float fallback) -> float {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            try {
                float v = std::stof(it->second);
                return std::isfinite(v) ? v : fallback;
            } catch (...) {
                return fallback;
            }
        };
        auto getInt = [&](const char* key, int fallback) -> int {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            try {
                return std::stoi(it->second);
            } catch (...) {
                return fallback;
            }
        };
        auto getBool = [&](const char* key, bool fallback) -> bool {
            auto it = kv.find(key);
            if (it == kv.end()) return fallback;
            if (it->second == "1" || it->second == "true") return true;
            if (it->second == "0" || it->second == "false") return false;
            return getInt(key, fallback ? 1 : 0) != 0;
        };
        auto getVec3 = [&](const char* key, float outRgb[3]) {
            auto it = kv.find(key);
            if (it == kv.end()) return;
            std::istringstream iss(it->second);
            float r = outRgb[0], g = outRgb[1], b = outRgb[2];
            if ((iss >> r >> g >> b) && std::isfinite(r) && std::isfinite(g) && std::isfinite(b)) {
                outRgb[0] = std::clamp(r, 0.0f, 1.0f);
                outRgb[1] = std::clamp(g, 0.0f, 1.0f);
                outRgb[2] = std::clamp(b, 0.0f, 1.0f);
            }
        };
        auto readBfg = [&](const std::string& pfx, BFGener8rParams& b, bool& autoShape) {
            b.basis = getInt((pfx + ".basis").c_str(), b.basis);
            b.zoom = getFloat((pfx + ".zoom").c_str(), b.zoom);
            b.speed = getFloat((pfx + ".speed").c_str(), b.speed);
            b.octaves = getInt((pfx + ".octaves").c_str(), b.octaves);
            b.lacunarity = getFloat((pfx + ".lacunarity").c_str(), b.lacunarity);
            b.gain = getFloat((pfx + ".gain").c_str(), b.gain);
            b.seed = getFloat((pfx + ".seed").c_str(), b.seed);
            autoShape = getBool((pfx + ".autoShape").c_str(), autoShape);
        };
        auto readMod = [&](const std::string& key, ParamModulation& pm) {
            pm.source = getInt((key + ".source").c_str(), pm.source);
            pm.depth = getFloat((key + ".depth").c_str(), pm.depth);
        };

        s.minBpm = getFloat("audio.minBpm", s.minBpm);
        s.maxBpm = getFloat("audio.maxBpm", s.maxBpm);
        s.doubleTime = getBool("audio.doubleTime", s.doubleTime);

        readBfg("bfg1", s.visual.bfg1, s.autoShape1);
        readBfg("bfg2", s.visual.bfg2, s.autoShape2);

        s.visual.modemixr.mode = getInt("mixer.mode", s.visual.modemixr.mode);
        s.visual.modemixr.mixAmount = getFloat("mixer.mixAmount", s.visual.modemixr.mixAmount);

        getVec3("toner.color1", s.visual.twoTonr.color1);
        getVec3("toner.color2", s.visual.twoTonr.color2);
        s.visual.twoTonr.midpoint = getFloat("toner.midpoint", s.visual.twoTonr.midpoint);
        s.visual.twoTonr.threshold = getFloat("toner.threshold", s.visual.twoTonr.threshold);
        s.visual.twoTonr.invert = getBool("toner.invert", s.visual.twoTonr.invert);
        s.moodEnabled = getBool("toner.moodEnabled", s.moodEnabled);
        s.moodMorphBeatsChoice = getInt("toner.moodMorphBeatsChoice", s.moodMorphBeatsChoice);
        s.autoColorEnabled = getBool("toner.autoColorEnabled", s.autoColorEnabled);

        s.visual.baseDrift = getFloat("vis.baseDrift", s.visual.baseDrift);
        s.visual.audioRmsMod = getFloat("vis.audioRmsMod", s.visual.audioRmsMod);
        s.visual.transientFlashEnabled = getBool("vis.transientFlashEnabled", s.visual.transientFlashEnabled);
        s.visual.transientFlash = getFloat("vis.transientFlash", s.visual.transientFlash);

        s.adEnvelope.attackTime = getFloat("mod.ad.attackTime", s.adEnvelope.attackTime);
        s.adEnvelope.decayBeatsChoice = getInt("mod.ad.decayBeatsChoice", s.adEnvelope.decayBeatsChoice);
        s.adEnvelope.decayCurveMode = getInt("mod.ad.decayCurveMode", s.adEnvelope.decayCurveMode);
        s.tempoLFO.waveform = getInt("mod.lfo.waveform", s.tempoLFO.waveform);
        s.tempoLFO.rateDivision = getInt("mod.lfo.rateDivision", s.tempoLFO.rateDivision);
        s.rmsMod.sensitivity = getFloat("mod.rms.sensitivity", s.rmsMod.sensitivity);
        s.rmsMod.smoothing = getFloat("mod.rms.smoothing", s.rmsMod.smoothing);

        readMod("assign.zoom1", s.modZoom1);
        readMod("assign.speed1", s.modSpeed1);
        readMod("assign.zoom2", s.modZoom2);
        readMod("assign.speed2", s.modSpeed2);
        readMod("assign.mixAmount", s.modMixAmount);
        readMod("assign.midpoint", s.modMidpoint);
        readMod("assign.threshold", s.modThreshold);
        readMod("assign.flash", s.modFlash);

        s.media.baseScale = getFloat("media.baseScale", s.media.baseScale);
        s.media.opacity = getFloat("media.opacity", s.media.opacity);
        s.media.lfoAxis = getInt("media.lfoAxis", s.media.lfoAxis);
        s.media.lfoMoveAmount = getFloat("media.lfoMoveAmount", s.media.lfoMoveAmount);
        s.media.bounceDepth = getFloat("media.bounceDepth", s.media.bounceDepth);
        s.media.rmsZoomFactor = getFloat("media.rmsZoomFactor", s.media.rmsZoomFactor);
        s.media.rmsSmoothing = getFloat("media.rmsSmoothing", s.media.rmsSmoothing);
        s.media.autoCycleMode = getInt("media.autoCycleMode", s.media.autoCycleMode);
        s.media.shuffle = getBool("media.shuffle", s.media.shuffle);

        int pathCount = std::clamp(getInt("media.pathCount", 0), 0, 256);
        for (int i = 0; i < pathCount; ++i) {
            auto it = kv.find("media.path." + std::to_string(i));
            if (it != kv.end() && !it->second.empty()) {
                s.mediaPaths.push_back(it->second);
            }
        }

        s.milk.enabled = getBool("milk.enabled", s.milk.enabled);
        s.milk.layerOrder = getInt("milk.layerOrder", s.milk.layerOrder);
        s.milk.blendMode = getInt("milk.blendMode", s.milk.blendMode);
        s.milk.opacity = getFloat("milk.opacity", s.milk.opacity);
        s.milk.tintTwoTonr = getBool("milk.tintTwoTonr", s.milk.tintTwoTonr);
        s.milk.shuffle = getBool("milk.shuffle", s.milk.shuffle);
        s.milk.hardCut = getBool("milk.hardCut", s.milk.hardCut);
        s.milk.autoCycleMode = getInt("milk.autoCycleMode", s.milk.autoCycleMode);
        s.milk.beatSensitivity = getFloat("milk.beatSensitivity", s.milk.beatSensitivity);
        s.milk.softCutDuration = getFloat("milk.softCutDuration", s.milk.softCutDuration);
        if (auto it = kv.find("milk.folderPath"); it != kv.end()) {
            s.milkFolderPath = it->second;
        }
        if (auto it = kv.find("milk.presetPath"); it != kv.end()) {
            s.milkPresetPath = it->second;
        }

        outState = clamped(s);
        return true;
    }

    static PresetState clamped(PresetState s) {
        s.minBpm = std::clamp(s.minBpm, 40.0f, 255.0f);
        s.maxBpm = std::clamp(s.maxBpm, std::min(260.0f, s.minBpm + 5.0f), 260.0f);

        auto clampBfg = [](BFGener8rParams& b) {
            b.basis = std::clamp(b.basis, 0, 7);
            b.zoom = std::clamp(b.zoom, 0.5f, 20.0f);
            b.speed = std::clamp(b.speed, 0.0f, 3.0f);
            b.octaves = std::clamp(b.octaves, 1, 6);
            b.lacunarity = std::clamp(b.lacunarity, 1.0f, 4.0f);
            b.gain = std::clamp(b.gain, 0.1f, 1.0f);
            b.seed = std::clamp(b.seed, 0.0f, 100.0f);
        };
        clampBfg(s.visual.bfg1);
        clampBfg(s.visual.bfg2);

        s.visual.modemixr.mode = std::clamp(s.visual.modemixr.mode, 0, 8);
        s.visual.modemixr.mixAmount = std::clamp(s.visual.modemixr.mixAmount, 0.0f, 1.0f);

        for (int i = 0; i < 3; ++i) {
            s.visual.twoTonr.color1[i] = std::clamp(s.visual.twoTonr.color1[i], 0.0f, 1.0f);
            s.visual.twoTonr.color2[i] = std::clamp(s.visual.twoTonr.color2[i], 0.0f, 1.0f);
        }
        s.visual.twoTonr.midpoint = std::clamp(s.visual.twoTonr.midpoint, 0.0f, 1.0f);
        s.visual.twoTonr.threshold = std::clamp(s.visual.twoTonr.threshold, 0.0f, 1.0f);
        s.moodMorphBeatsChoice = std::clamp(s.moodMorphBeatsChoice, 0, 3);
        if (s.moodEnabled) s.autoColorEnabled = false;

        s.visual.baseDrift = std::clamp(s.visual.baseDrift, 0.0f, 2.0f);
        s.visual.audioRmsMod = std::clamp(s.visual.audioRmsMod, 0.0f, 15.0f);
        s.visual.transientFlash = std::clamp(s.visual.transientFlash, 0.0f, 1.5f);

        s.adEnvelope.attackTime = std::clamp(s.adEnvelope.attackTime, 0.001f, 0.080f);
        s.adEnvelope.decayBeatsChoice = std::clamp(s.adEnvelope.decayBeatsChoice, 0, 4);
        s.adEnvelope.decayCurveMode = std::clamp(s.adEnvelope.decayCurveMode, 0, 1);
        s.tempoLFO.waveform = std::clamp(s.tempoLFO.waveform, 0, 4);
        s.tempoLFO.rateDivision = std::clamp(s.tempoLFO.rateDivision, 0, 4);
        s.rmsMod.sensitivity = std::clamp(s.rmsMod.sensitivity, 0.5f, 4.0f);
        s.rmsMod.smoothing = std::clamp(s.rmsMod.smoothing, 0.0f, 1.0f);

        auto clampMod = [](ParamModulation& pm) {
            pm.source = std::clamp(pm.source, 0, 3);
            pm.depth = std::clamp(pm.depth, -1.0f, 1.0f);
        };
        clampMod(s.modZoom1);
        clampMod(s.modSpeed1);
        clampMod(s.modZoom2);
        clampMod(s.modSpeed2);
        clampMod(s.modMixAmount);
        clampMod(s.modMidpoint);
        clampMod(s.modThreshold);
        clampMod(s.modFlash);

        s.media.baseScale = std::clamp(s.media.baseScale, 0.10f, 1.50f);
        s.media.opacity = std::clamp(s.media.opacity, 0.0f, 1.0f);
        s.media.lfoAxis = std::clamp(s.media.lfoAxis, 0, 3);
        s.media.lfoMoveAmount = std::clamp(s.media.lfoMoveAmount, 0.0f, 0.90f);
        s.media.bounceDepth = std::clamp(s.media.bounceDepth, 0.0f, 1.50f);
        s.media.rmsZoomFactor = std::clamp(s.media.rmsZoomFactor, 0.0f, 2.0f);
        s.media.rmsSmoothing = std::clamp(s.media.rmsSmoothing, 0.0f, 1.0f);
        s.media.autoCycleMode = std::clamp(s.media.autoCycleMode, 0, 5);

        s.milk.layerOrder = std::clamp(s.milk.layerOrder, 0, 3);
        s.milk.blendMode = std::clamp(s.milk.blendMode, 0, ProjectMLayer::kBlendModeCount - 1);
        s.milk.opacity = std::clamp(s.milk.opacity, 0.0f, 1.0f);
        s.milk.autoCycleMode = std::clamp(s.milk.autoCycleMode, 0, 5);
        s.milk.beatSensitivity = std::clamp(s.milk.beatSensitivity, 0.1f, 2.0f);
        s.milk.softCutDuration = std::clamp(s.milk.softCutDuration, 0.2f, 8.0f);
        return s;
    }

private:
    std::string m_dir;
    std::vector<PresetEntry> m_presets;
};
