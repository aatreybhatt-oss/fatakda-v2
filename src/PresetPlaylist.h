#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <string>
#include <vector>

#include "PlatformPaths.h"
#include "PresetManager.h"

enum class PlaylistTimingMode : int {
    Seconds = 0,
    BarsBeats = 1
};

struct PresetPlaylistCue {
    std::string presetName;
    float durationSeconds = 30.0f;
    int durationBars = 4;
    int durationBeats = 0;
};

struct PresetPlaylistState {
    std::vector<PresetPlaylistCue> items;
    float defaultIntervalSeconds = 30.0f;
    int defaultIntervalBars = 4;
    int defaultIntervalBeats = 0;
    PlaylistTimingMode timingMode = PlaylistTimingMode::Seconds;
    bool shuffle = false;
    bool loop = true;
};

struct PresetPlaylistEntry {
    std::string name;
    std::string path;
};

class PresetPlaylist {
public:
    static constexpr float kMinIntervalSeconds = 1.0f;
    static constexpr float kMaxIntervalSeconds = 5999.0f; // 99:59
    static constexpr float kDefaultIntervalSeconds = 30.0f;

    explicit PresetPlaylist(std::string customDir = "")
        : m_dir(customDir.empty() ? defaultPlaylistsDirectory() : std::move(customDir)),
          m_rng(std::random_device{}()) {
        refreshPlaylists();
        loadLastActivePlaylist();
    }

    static std::string defaultPlaylistsDirectory() {
        return PlatformPaths::appSupportSubpath("playlists", "playlists");
    }

    const std::string& getDirectory() const { return m_dir; }
    const std::vector<PresetPlaylistEntry>& getPlaylists() const { return m_playlists; }
    const std::string& activePlaylistName() const { return m_activeName; }
    int selectedPlaylistIndex() const { return m_selectedPlaylistIdx; }

    const PresetPlaylistState& state() const { return m_state; }
    const std::vector<PresetPlaylistCue>& items() const { return m_state.items; }
    int itemCount() const { return static_cast<int>(m_state.items.size()); }
    int activeItemIndex() const { return m_activeIndex; }
    bool isAutoCycleEnabled() const { return m_autoCycleEnabled; }
    double elapsedSeconds() const { return m_elapsedSeconds; }
    double elapsedBeats() const { return m_elapsedBeats; }
    PlaylistTimingMode timingMode() const { return m_state.timingMode; }
    bool isMusicalTimingActive(bool musicalClockAvailable) const {
        return musicalClockAvailable && m_state.timingMode == PlaylistTimingMode::BarsBeats;
    }

    double activeDurationSeconds() const {
        if (m_activeIndex >= 0 && m_activeIndex < static_cast<int>(m_state.items.size())) {
            return static_cast<double>(m_state.items[static_cast<size_t>(m_activeIndex)].durationSeconds);
        }
        return static_cast<double>(m_state.defaultIntervalSeconds);
    }

    int activeDurationTotalBeats(int beatsPerBar) const {
        if (m_activeIndex >= 0 && m_activeIndex < static_cast<int>(m_state.items.size())) {
            const auto& cue = m_state.items[static_cast<size_t>(m_activeIndex)];
            return toTotalBeats(cue.durationBars, cue.durationBeats, beatsPerBar);
        }
        return toTotalBeats(m_state.defaultIntervalBars, m_state.defaultIntervalBeats, beatsPerBar);
    }

    void activeDurationBarsBeats(int beatsPerBar, int& outBars, int& outBeats) const {
        if (m_activeIndex >= 0 && m_activeIndex < static_cast<int>(m_state.items.size())) {
            const auto& cue = m_state.items[static_cast<size_t>(m_activeIndex)];
            outBars = cue.durationBars;
            outBeats = cue.durationBeats;
        } else {
            outBars = m_state.defaultIntervalBars;
            outBeats = m_state.defaultIntervalBeats;
        }
        normalizeBarsBeats(outBars, outBeats, beatsPerBar);
    }

    double remainingSeconds() const {
        return std::max(0.0, activeDurationSeconds() - m_elapsedSeconds);
    }

    double remainingBeats(int beatsPerBar) const {
        return std::max(0.0, static_cast<double>(activeDurationTotalBeats(beatsPerBar)) - m_elapsedBeats);
    }

    double totalDurationSeconds() const {
        double total = 0.0;
        for (const auto& cue : m_state.items) {
            total += static_cast<double>(cue.durationSeconds);
        }
        return total;
    }

    int totalDurationBeats(int beatsPerBar) const {
        int total = 0;
        for (const auto& cue : m_state.items) {
            total += toTotalBeats(cue.durationBars, cue.durationBeats, beatsPerBar);
        }
        return total;
    }

    float progressNormalized(bool useMusical = false, int beatsPerBar = 4) const {
        if (useMusical) {
            double dur = static_cast<double>(activeDurationTotalBeats(beatsPerBar));
            if (dur <= 0.0) return 0.0f;
            return std::clamp(static_cast<float>(m_elapsedBeats / dur), 0.0f, 1.0f);
        }
        double dur = activeDurationSeconds();
        if (dur <= 0.0) return 0.0f;
        return std::clamp(static_cast<float>(m_elapsedSeconds / dur), 0.0f, 1.0f);
    }

    static void normalizeBarsBeats(int& bars, int& beats, int beatsPerBar) {
        const int bpb = std::clamp(beatsPerBar, 1, 16);
        bars = std::max(0, bars);
        beats = std::max(0, beats);
        if (beats >= bpb) {
            bars += beats / bpb;
            beats %= bpb;
        }
        if (bars > 999) {
            bars = 999;
            beats = 0;
        }
        if (bars == 0 && beats == 0) {
            if (bpb > 1) {
                beats = 1;
            } else {
                bars = 1;
            }
        }
    }

    static int toTotalBeats(int bars, int beats, int beatsPerBar) {
        const int bpb = std::clamp(beatsPerBar, 1, 16);
        int b = bars;
        int bt = std::clamp(beats, 0, std::max(0, bpb - 1));
        normalizeBarsBeats(b, bt, bpb);
        return std::max(1, b * bpb + bt);
    }

    static std::string formatBarsBeats(int bars, int beats, int beatsPerBar = 4) {
        normalizeBarsBeats(bars, beats, beatsPerBar);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d.%d", bars, beats);
        return std::string(buf);
    }

    static std::string formatCountdownBarsBeats(double remainingBeatsVal, int beatsPerBar) {
        const int bpb = std::clamp(beatsPerBar, 1, 16);
        if (!std::isfinite(remainingBeatsVal) || remainingBeatsVal <= 0.0) {
            return "0.0";
        }
        const long long total = std::max(0LL, static_cast<long long>(std::ceil(std::max(0.0, remainingBeatsVal - 0.001))));
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%lld.%lld", total / bpb, total % bpb);
        return std::string(buf);
    }

    static bool parseBarsBeats(const std::string& raw, int beatsPerBar, int& outBars, int& outBeats) {
        auto isSpace = [](char c) {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        };
        auto trim = [&](std::string s) {
            while (!s.empty() && isSpace(s.front())) s.erase(s.begin());
            while (!s.empty() && isSpace(s.back())) s.pop_back();
            return s;
        };
        auto parseUInt = [](const std::string& s, int& val) -> bool {
            if (s.empty()) return false;
            long long acc = 0;
            for (char c : s) {
                if (c < '0' || c > '9') return false;
                acc = acc * 10 + (c - '0');
                if (acc > 9999) acc = 9999;
            }
            val = static_cast<int>(acc);
            return true;
        };

        std::string trimmed = trim(raw);
        if (trimmed.empty()) return false;

        size_t sep = trimmed.find('.');
        if (sep == std::string::npos) {
            sep = trimmed.find(':');
        }

        int bars = 0;
        int beats = 0;
        if (sep == std::string::npos) {
            if (!parseUInt(trimmed, bars)) return false;
        } else {
            if (trimmed.find('.', sep + 1) != std::string::npos ||
                trimmed.find(':', sep + 1) != std::string::npos) {
                return false;
            }
            std::string left = trim(trimmed.substr(0, sep));
            std::string right = trim(trimmed.substr(sep + 1));
            if (left.empty() && right.empty()) return false;
            if (!left.empty() && !parseUInt(left, bars)) return false;
            if (!right.empty() && !parseUInt(right, beats)) return false;
        }

        normalizeBarsBeats(bars, beats, beatsPerBar);
        outBars = bars;
        outBeats = beats;
        return true;
    }

    static std::string formatDurationMMSS(double sec, bool clampCueRange = false) {
        if (!std::isfinite(sec) || sec < 0.0) {
            sec = 0.0;
        }
        if (clampCueRange) {
            sec = static_cast<double>(clampInterval(static_cast<float>(sec)));
        } else {
            sec = std::min(sec, 3599999.0);
        }

        const long long wholeTenths = std::max(0LL, std::llround(sec * 10.0));
        const long long mm = wholeTenths / 600;
        const long long remTenths = wholeTenths % 600;
        const long long ss = remTenths / 10;
        const long long tenth = remTenths % 10;

        char buf[32];
        if (tenth == 0) {
            std::snprintf(buf, sizeof(buf), "%02lld:%02lld", mm, ss);
        } else {
            std::snprintf(buf, sizeof(buf), "%02lld:%02lld.%lld", mm, ss, tenth);
        }
        return std::string(buf);
    }

    static std::string formatCountdownMMSS(double remainingSec) {
        if (!std::isfinite(remainingSec) || remainingSec <= 0.0) {
            return "00:00";
        }
        const double roundedUp = std::ceil(std::max(0.0, remainingSec - 0.001));
        const long long total = std::max(0LL, static_cast<long long>(roundedUp));
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%02lld:%02lld", total / 60, total % 60);
        return std::string(buf);
    }

    static bool parseTimeMMSS(const std::string& raw, float& outSeconds) {
        auto isSpace = [](char c) {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        };
        auto trim = [&](std::string s) {
            while (!s.empty() && isSpace(s.front())) s.erase(s.begin());
            while (!s.empty() && isSpace(s.back())) s.pop_back();
            return s;
        };
        auto parseDecimal = [](const std::string& s, double& val) -> bool {
            if (s.empty()) return false;
            bool seenDot = false;
            bool seenDigit = false;
            double intPart = 0.0;
            double fracPart = 0.0;
            double fracDiv = 1.0;
            for (char c : s) {
                if (c >= '0' && c <= '9') {
                    seenDigit = true;
                    int d = c - '0';
                    if (!seenDot) {
                        if (intPart < 1e7) {
                            intPart = intPart * 10.0 + d;
                        }
                    } else if (fracDiv < 1e5) {
                        fracDiv *= 10.0;
                        fracPart += static_cast<double>(d) / fracDiv;
                    }
                } else if (c == '.' && !seenDot) {
                    seenDot = true;
                } else {
                    return false;
                }
            }
            if (!seenDigit) return false;
            val = intPart + fracPart;
            return std::isfinite(val);
        };

        std::string trimmed = trim(raw);
        if (trimmed.empty()) return false;

        double totalSec = 0.0;
        size_t colonPos = trimmed.find(':');
        if (colonPos == std::string::npos) {
            if (!parseDecimal(trimmed, totalSec)) {
                return false;
            }
        } else {
            if (trimmed.find(':', colonPos + 1) != std::string::npos) {
                return false;
            }
            std::string minStr = trim(trimmed.substr(0, colonPos));
            std::string secStr = trim(trimmed.substr(colonPos + 1));
            if (minStr.empty() && secStr.empty()) {
                return false;
            }

            double mins = 0.0;
            if (!minStr.empty()) {
                for (char c : minStr) {
                    if (c < '0' || c > '9') return false;
                    if (mins < 1e5) {
                        mins = mins * 10.0 + static_cast<double>(c - '0');
                    }
                }
            }

            double secs = 0.0;
            if (!secStr.empty() && !parseDecimal(secStr, secs)) {
                return false;
            }
            totalSec = mins * 60.0 + secs;
        }

        if (!std::isfinite(totalSec)) return false;
        outSeconds = clampInterval(static_cast<float>(totalSec));
        return true;
    }

    void refreshPlaylists() {
        m_playlists.clear();
        std::error_code ec;
        const std::filesystem::path dirPath = PlatformPaths::pathFromUtf8(m_dir);
        if (!std::filesystem::exists(dirPath, ec)) {
            m_selectedPlaylistIdx = -1;
            return;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dirPath, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (entry.path().extension() == ".playlist") {
                m_playlists.push_back({
                    PlatformPaths::pathToUtf8(entry.path().stem()),
                    PlatformPaths::pathToUtf8(entry.path())
                });
            }
        }
        std::sort(m_playlists.begin(), m_playlists.end(), [](const PresetPlaylistEntry& a, const PresetPlaylistEntry& b) {
            return a.name < b.name;
        });
        m_selectedPlaylistIdx = findPlaylistIndex(m_activeName);
    }

    int findPlaylistIndex(const std::string& name) const {
        for (size_t i = 0; i < m_playlists.size(); ++i) {
            if (m_playlists[i].name == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    bool selectPlaylist(int index) {
        if (index < 0 || index >= static_cast<int>(m_playlists.size())) {
            return false;
        }
        PresetPlaylistState loaded;
        if (!readStateFromFile(m_playlists[static_cast<size_t>(index)].path, loaded)) {
            return false;
        }
        m_activeName = m_playlists[static_cast<size_t>(index)].name;
        m_selectedPlaylistIdx = index;
        m_state = clamped(loaded);
        stopAndResetCue();
        writeActivePlaylistMarker(m_activeName);
        return true;
    }

    bool savePlaylistAs(const std::string& rawName) {
        std::string cleanName = PresetManager::sanitizeName(rawName);
        if (cleanName.empty()) {
            return false;
        }
        m_activeName = cleanName;
        if (!persistActive()) {
            return false;
        }
        writeActivePlaylistMarker(m_activeName);
        return true;
    }

    bool deleteActivePlaylist() {
        if (m_selectedPlaylistIdx < 0 || m_selectedPlaylistIdx >= static_cast<int>(m_playlists.size())) {
            return false;
        }
        std::error_code ec;
        bool removed = std::filesystem::remove(
            PlatformPaths::pathFromUtf8(m_playlists[static_cast<size_t>(m_selectedPlaylistIdx)].path), ec);
        if (!removed || ec) {
            return false;
        }

        stopAndResetCue();
        refreshPlaylists();
        if (!m_playlists.empty()) {
            return selectPlaylist(0);
        }

        m_activeName = "Default";
        m_selectedPlaylistIdx = -1;
        m_state = PresetPlaylistState{};
        std::filesystem::remove(activeMarkerPath(), ec);
        return true;
    }

    void addItem(const std::string& presetName, float durationSeconds = -1.0f) {
        std::string clean = stripNewlines(presetName);
        if (clean.empty()) return;
        float dur = (durationSeconds > 0.0f) ? clampInterval(durationSeconds) : m_state.defaultIntervalSeconds;
        m_state.items.push_back({std::move(clean), dur, m_state.defaultIntervalBars, m_state.defaultIntervalBeats});
        persistActive();
    }

    void addAllPresets(const std::vector<PresetEntry>& presets) {
        if (presets.empty()) return;
        for (const auto& entry : presets) {
            std::string clean = stripNewlines(entry.name);
            if (!clean.empty()) {
                m_state.items.push_back({std::move(clean),
                                         m_state.defaultIntervalSeconds,
                                         m_state.defaultIntervalBars,
                                         m_state.defaultIntervalBeats});
            }
        }
        persistActive();
    }

    bool removeItem(int index) {
        if (index < 0 || index >= static_cast<int>(m_state.items.size())) {
            return false;
        }
        m_state.items.erase(m_state.items.begin() + index);
        if (m_activeIndex == index) {
            m_activeIndex = -1;
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = 0.0;
        } else if (m_activeIndex > index) {
            --m_activeIndex;
        }
        if (m_state.items.empty()) {
            m_autoCycleEnabled = false;
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = 0.0;
        }
        m_shufflePlayedIndices.clear();
        if (m_autoCycleEnabled && m_activeIndex >= 0) {
            markShufflePlayed(m_activeIndex);
        }
        persistActive();
        return true;
    }

    bool moveItem(int index, int delta) {
        int target = index + delta;
        if (index < 0 || index >= static_cast<int>(m_state.items.size()) ||
            target < 0 || target >= static_cast<int>(m_state.items.size()) || delta == 0) {
            return false;
        }

        PresetPlaylistCue moved = std::move(m_state.items[static_cast<size_t>(index)]);
        m_state.items.erase(m_state.items.begin() + index);
        m_state.items.insert(m_state.items.begin() + target, std::move(moved));

        if (m_activeIndex == index) {
            m_activeIndex = target;
        } else if (delta > 0 && m_activeIndex > index && m_activeIndex <= target) {
            --m_activeIndex;
        } else if (delta < 0 && m_activeIndex >= target && m_activeIndex < index) {
            ++m_activeIndex;
        }

        m_shufflePlayedIndices.clear();
        if (m_autoCycleEnabled && m_activeIndex >= 0) {
            markShufflePlayed(m_activeIndex);
        }
        persistActive();
        return true;
    }

    void clearItems() {
        m_state.items.clear();
        stopAndResetCue();
        persistActive();
    }

    void setItemDuration(int index, float sec, bool persist = true) {
        if (index < 0 || index >= static_cast<int>(m_state.items.size())) {
            return;
        }
        m_state.items[static_cast<size_t>(index)].durationSeconds = clampInterval(sec);
        if (persist) {
            persistActive();
        }
    }

    void setItemBarsBeats(int index, int bars, int beats, int beatsPerBar, bool persist = true) {
        if (index < 0 || index >= static_cast<int>(m_state.items.size())) {
            return;
        }
        normalizeBarsBeats(bars, beats, beatsPerBar);
        m_state.items[static_cast<size_t>(index)].durationBars = bars;
        m_state.items[static_cast<size_t>(index)].durationBeats = beats;
        if (persist) {
            persistActive();
        }
    }

    void setDefaultIntervalSeconds(float sec, bool persist = true) {
        m_state.defaultIntervalSeconds = clampInterval(sec);
        if (persist) {
            persistActive();
        }
    }

    void setDefaultIntervalBarsBeats(int bars, int beats, int beatsPerBar, bool persist = true) {
        normalizeBarsBeats(bars, beats, beatsPerBar);
        m_state.defaultIntervalBars = bars;
        m_state.defaultIntervalBeats = beats;
        if (persist) {
            persistActive();
        }
    }

    void setTimingMode(PlaylistTimingMode mode, bool persist = true) {
        if (m_state.timingMode == mode) return;
        m_state.timingMode = mode;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;
        if (persist) {
            persistActive();
        }
    }

    void applyDefaultDurationToAll(bool musicalMode = false, int beatsPerBar = 4) {
        if (musicalMode) {
            int bars = m_state.defaultIntervalBars;
            int beats = m_state.defaultIntervalBeats;
            normalizeBarsBeats(bars, beats, beatsPerBar);
            for (auto& cue : m_state.items) {
                cue.durationBars = bars;
                cue.durationBeats = beats;
            }
        } else {
            for (auto& cue : m_state.items) {
                cue.durationSeconds = m_state.defaultIntervalSeconds;
            }
        }
        persistActive();
    }

    void setShuffle(bool enabled) {
        m_state.shuffle = enabled;
        m_shufflePlayedIndices.clear();
        if (m_autoCycleEnabled && m_activeIndex >= 0) {
            markShufflePlayed(m_activeIndex);
        }
        persistActive();
    }

    void setLoop(bool enabled) {
        m_state.loop = enabled;
        m_shufflePlayedIndices.clear();
        if (m_autoCycleEnabled && m_activeIndex >= 0) {
            markShufflePlayed(m_activeIndex);
        }
        persistActive();
    }

    bool persistActive() {
        std::string cleanName = PresetManager::sanitizeName(m_activeName);
        if (cleanName.empty()) {
            cleanName = "Default";
        }
        m_activeName = cleanName;

        std::error_code ec;
        const std::filesystem::path dirPath = PlatformPaths::pathFromUtf8(m_dir);
        std::filesystem::create_directories(dirPath, ec);
        if (ec) {
            return false;
        }

        std::string filePath = PlatformPaths::pathToUtf8(dirPath / PlatformPaths::pathFromUtf8(cleanName + ".playlist"));
        if (!writeStateToFile(filePath, clamped(m_state))) {
            return false;
        }

        writeActivePlaylistMarker(cleanName);
        refreshPlaylists();
        return true;
    }

    int countValidItems(const PresetManager& pm) const {
        int count = 0;
        for (const auto& cue : m_state.items) {
            if (pm.findPresetIndex(cue.presetName) >= 0) {
                ++count;
            }
        }
        return count;
    }

    bool isItemValid(int index, const PresetManager& pm) const {
        if (index < 0 || index >= static_cast<int>(m_state.items.size())) {
            return false;
        }
        return pm.findPresetIndex(m_state.items[static_cast<size_t>(index)].presetName) >= 0;
    }

    void clearActiveCue() {
        m_activeIndex = -1;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;
        m_shufflePlayedIndices.clear();
    }

    bool activateItem(int index, const PresetManager& pm, std::string& outPresetName) {
        outPresetName.clear();
        if (!isItemValid(index, pm)) {
            return false;
        }
        m_activeIndex = index;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;
        if (m_autoCycleEnabled) {
            markShufflePlayed(index);
        }
        outPresetName = m_state.items[static_cast<size_t>(index)].presetName;
        return true;
    }

    void setAutoCycleEnabled(bool enabled,
                             const PresetManager& pm,
                             std::string& outInitialPresetName,
                             bool& outHasValidPresets) {
        outInitialPresetName.clear();
        std::vector<int> valid = collectValidIndices(pm);
        outHasValidPresets = !valid.empty();
        m_shufflePlayedIndices.clear();

        if (!enabled) {
            m_autoCycleEnabled = false;
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = 0.0;
            return;
        }

        if (valid.empty()) {
            m_autoCycleEnabled = false;
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = 0.0;
            return;
        }

        m_autoCycleEnabled = true;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;

        if (!isItemValid(m_activeIndex, pm)) {
            int chosen = valid.front();
            if (m_state.shuffle && valid.size() > 1) {
                std::uniform_int_distribution<size_t> dist(0, valid.size() - 1);
                chosen = valid[dist(m_rng)];
            }
            m_activeIndex = chosen;
            outInitialPresetName = m_state.items[static_cast<size_t>(chosen)].presetName;
        }
        if (m_activeIndex >= 0) {
            markShufflePlayed(m_activeIndex);
        }
    }

    bool stepNext(const PresetManager& pm, std::string& outPresetName) {
        outPresetName.clear();
        int nextIdx = findNextValidIndex(pm, /*forAutoCycle=*/false);
        if (nextIdx < 0) {
            return false;
        }
        m_activeIndex = nextIdx;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;
        outPresetName = m_state.items[static_cast<size_t>(nextIdx)].presetName;
        return true;
    }

    bool stepPrev(const PresetManager& pm, std::string& outPresetName) {
        outPresetName.clear();
        int prevIdx = findPrevValidIndex(pm);
        if (prevIdx < 0) {
            return false;
        }
        m_activeIndex = prevIdx;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;
        outPresetName = m_state.items[static_cast<size_t>(prevIdx)].presetName;
        return true;
    }

    bool updateAutoCycle(double deltaSeconds,
                         double deltaBeats,
                         bool musicalClockActive,
                         int beatsPerBar,
                         const PresetManager& pm,
                         std::string& outPresetName,
                         bool& outStoppedAtEnd,
                         bool& outNoValidPresets) {
        outPresetName.clear();
        outStoppedAtEnd = false;
        outNoValidPresets = false;

        if (!m_autoCycleEnabled || m_state.items.empty()) {
            return false;
        }

        const bool useMusical = isMusicalTimingActive(musicalClockActive);
        double carryBeats = 0.0;
        if (useMusical) {
            if (deltaBeats > 0.0) {
                m_elapsedBeats += deltaBeats;
            }
            const double targetBeats = static_cast<double>(activeDurationTotalBeats(beatsPerBar));
            if (m_elapsedBeats + 1e-4 < targetBeats) {
                return false;
            }
            carryBeats = std::clamp(m_elapsedBeats - targetBeats, 0.0, 0.99);
        } else {
            if (deltaSeconds > 0.0) {
                m_elapsedSeconds += deltaSeconds;
            }
            if (m_elapsedSeconds < activeDurationSeconds()) {
                return false;
            }
        }

        std::vector<int> valid = collectValidIndices(pm);
        if (valid.empty()) {
            m_autoCycleEnabled = false;
            m_activeIndex = -1;
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = 0.0;
            outNoValidPresets = true;
            return false;
        }

        // Single valid item playing: either stop at end (!loop) or continue the timer without reloading the same state.
        if (valid.size() == 1 && m_activeIndex == valid.front()) {
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = useMusical ? carryBeats : 0.0;
            if (!m_state.loop) {
                m_autoCycleEnabled = false;
                m_elapsedBeats = 0.0;
                outStoppedAtEnd = true;
            }
            return false;
        }

        if (m_activeIndex >= 0) {
            markShufflePlayed(m_activeIndex);
        }
        int nextIdx = findNextValidIndex(pm, /*forAutoCycle=*/true);
        if (nextIdx < 0) {
            m_autoCycleEnabled = false;
            m_elapsedSeconds = 0.0;
            m_elapsedBeats = 0.0;
            m_shufflePlayedIndices.clear();
            outStoppedAtEnd = true;
            return false;
        }

        m_activeIndex = nextIdx;
        markShufflePlayed(nextIdx);
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = useMusical ? carryBeats : 0.0;
        outPresetName = m_state.items[static_cast<size_t>(nextIdx)].presetName;
        return true;
    }

    static bool writeStateToFile(const std::string& path, const PresetPlaylistState& raw) {
        PresetPlaylistState s = clamped(raw);
        std::ofstream out(PlatformPaths::pathFromUtf8(path), std::ios::trunc);
        if (!out.is_open()) {
            return false;
        }
        out << "# Fatakda v2 Playlist v3\n";
        out << std::setprecision(6);
        out << "timingMode=" << (s.timingMode == PlaylistTimingMode::BarsBeats ? "bars" : "seconds") << "\n";
        out << "interval=" << s.defaultIntervalSeconds << "\n";
        out << "defaultBars=" << s.defaultIntervalBars << "\n";
        out << "defaultBeats=" << s.defaultIntervalBeats << "\n";
        out << "shuffle=" << (s.shuffle ? 1 : 0) << "\n";
        out << "loop=" << (s.loop ? 1 : 0) << "\n";
        for (const auto& cue : s.items) {
            std::string clean = stripNewlines(cue.presetName);
            if (!clean.empty()) {
                out << "item=" << clean << "\n";
                out << "duration=" << clampInterval(cue.durationSeconds) << "\n";
                out << "bars=" << std::clamp(cue.durationBars, 0, 999) << "\n";
                out << "beats=" << std::clamp(cue.durationBeats, 0, 15) << "\n";
            }
        }
        out.flush();
        return out.good();
    }

    static bool readStateFromFile(const std::string& path, PresetPlaylistState& outState) {
        std::ifstream in(PlatformPaths::pathFromUtf8(path));
        if (!in.is_open()) {
            return false;
        }
        PresetPlaylistState s;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty() || line[0] == '#') continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string key = line.substr(0, eq);
            std::string val = line.substr(eq + 1);
            if (key == "timingMode") {
                s.timingMode = (val == "bars" || val == "1")
                    ? PlaylistTimingMode::BarsBeats
                    : PlaylistTimingMode::Seconds;
            } else if (key == "interval") {
                try {
                    s.defaultIntervalSeconds = clampInterval(std::stof(val));
                } catch (...) {}
            } else if (key == "defaultBars") {
                try {
                    s.defaultIntervalBars = std::stoi(val);
                } catch (...) {}
            } else if (key == "defaultBeats") {
                try {
                    s.defaultIntervalBeats = std::stoi(val);
                } catch (...) {}
            } else if (key == "shuffle") {
                s.shuffle = (val == "1" || val == "true");
            } else if (key == "loop") {
                s.loop = (val != "0" && val != "false");
            } else if (key == "item") {
                std::string clean = stripNewlines(val);
                if (!clean.empty()) {
                    s.items.push_back({std::move(clean),
                                       s.defaultIntervalSeconds,
                                       s.defaultIntervalBars,
                                       s.defaultIntervalBeats});
                }
            } else if (key == "duration") {
                if (!s.items.empty()) {
                    try {
                        s.items.back().durationSeconds = clampInterval(std::stof(val));
                    } catch (...) {}
                }
            } else if (key == "bars") {
                if (!s.items.empty()) {
                    try {
                        s.items.back().durationBars = std::stoi(val);
                    } catch (...) {}
                }
            } else if (key == "beats") {
                if (!s.items.empty()) {
                    try {
                        s.items.back().durationBeats = std::stoi(val);
                    } catch (...) {}
                }
            }
        }
        outState = clamped(s);
        return true;
    }

private:
    std::string m_dir;
    std::vector<PresetPlaylistEntry> m_playlists;
    std::string m_activeName = "Default";
    int m_selectedPlaylistIdx = -1;
    PresetPlaylistState m_state;

    int m_activeIndex = -1;
    bool m_autoCycleEnabled = false;
    double m_elapsedSeconds = 0.0;
    double m_elapsedBeats = 0.0;
    std::vector<int> m_shufflePlayedIndices;
    std::mt19937 m_rng;

    void markShufflePlayed(int idx) {
        if (idx < 0) return;
        if (!isShufflePlayed(idx)) {
            m_shufflePlayedIndices.push_back(idx);
        }
    }

    bool isShufflePlayed(int idx) const {
        return std::find(m_shufflePlayedIndices.begin(), m_shufflePlayedIndices.end(), idx) !=
               m_shufflePlayedIndices.end();
    }

    static float clampInterval(float sec) {
        if (!std::isfinite(sec)) return kDefaultIntervalSeconds;
        return std::clamp(sec, kMinIntervalSeconds, kMaxIntervalSeconds);
    }

    static PresetPlaylistState clamped(PresetPlaylistState s) {
        s.defaultIntervalSeconds = clampInterval(s.defaultIntervalSeconds);
        normalizeBarsBeats(s.defaultIntervalBars, s.defaultIntervalBeats, 16);
        for (auto& cue : s.items) {
            cue.durationSeconds = clampInterval(cue.durationSeconds);
            normalizeBarsBeats(cue.durationBars, cue.durationBeats, 16);
        }
        return s;
    }

    static std::string stripNewlines(std::string s) {
        for (char& c : s) {
            if (c == '\n' || c == '\r') c = ' ';
        }
        return s;
    }

    std::filesystem::path activeMarkerPath() const {
        return PlatformPaths::pathFromUtf8(m_dir) / ".active_playlist";
    }

    void writeActivePlaylistMarker(const std::string& name) const {
        std::error_code ec;
        std::filesystem::create_directories(PlatformPaths::pathFromUtf8(m_dir), ec);
        if (ec) return;
        std::ofstream out(activeMarkerPath(), std::ios::trunc);
        if (out.is_open()) {
            out << stripNewlines(name) << "\n";
        }
    }

    void loadLastActivePlaylist() {
        std::string targetName = "Default";
        std::ifstream marker(activeMarkerPath());
        if (marker.is_open()) {
            std::string line;
            if (std::getline(marker, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                std::string clean = PresetManager::sanitizeName(line);
                if (!clean.empty()) {
                    targetName = clean;
                }
            }
        }

        int idx = findPlaylistIndex(targetName);
        if (idx < 0 && !m_playlists.empty()) {
            idx = 0;
        }
        if (idx >= 0) {
            PresetPlaylistState loaded;
            if (readStateFromFile(m_playlists[static_cast<size_t>(idx)].path, loaded)) {
                m_activeName = m_playlists[static_cast<size_t>(idx)].name;
                m_selectedPlaylistIdx = idx;
                m_state = clamped(loaded);
                return;
            }
        }

        m_activeName = targetName;
        m_selectedPlaylistIdx = -1;
        m_state = PresetPlaylistState{};
    }

    void stopAndResetCue() {
        m_activeIndex = -1;
        m_autoCycleEnabled = false;
        m_elapsedSeconds = 0.0;
        m_elapsedBeats = 0.0;
        m_shufflePlayedIndices.clear();
    }

    std::vector<int> collectValidIndices(const PresetManager& pm) const {
        std::vector<int> valid;
        valid.reserve(m_state.items.size());
        for (size_t i = 0; i < m_state.items.size(); ++i) {
            if (pm.findPresetIndex(m_state.items[i].presetName) >= 0) {
                valid.push_back(static_cast<int>(i));
            }
        }
        return valid;
    }

    int findNextValidIndex(const PresetManager& pm, bool forAutoCycle) {
        std::vector<int> valid = collectValidIndices(pm);
        if (valid.empty()) {
            return -1;
        }

        if (m_state.shuffle) {
            if (valid.size() == 1) {
                if (forAutoCycle && !m_state.loop && m_activeIndex == valid.front()) {
                    return -1;
                }
                return valid.front();
            }
            if (forAutoCycle && !m_state.loop) {
                std::vector<int> unplayed;
                unplayed.reserve(valid.size());
                for (int idx : valid) {
                    if (idx != m_activeIndex && !isShufflePlayed(idx)) {
                        unplayed.push_back(idx);
                    }
                }
                if (unplayed.empty()) {
                    return -1;
                }
                std::uniform_int_distribution<size_t> dist(0, unplayed.size() - 1);
                return unplayed[dist(m_rng)];
            }
            std::vector<int> pool;
            pool.reserve(valid.size());
            for (int idx : valid) {
                if (idx != m_activeIndex) {
                    pool.push_back(idx);
                }
            }
            if (pool.empty()) return valid.front();
            std::uniform_int_distribution<size_t> dist(0, pool.size() - 1);
            return pool[dist(m_rng)];
        }

        int n = static_cast<int>(m_state.items.size());
        if (m_activeIndex < 0 || m_activeIndex >= n) {
            return valid.front();
        }

        for (int i = m_activeIndex + 1; i < n; ++i) {
            if (isItemValid(i, pm)) {
                return i;
            }
        }

        if (forAutoCycle && !m_state.loop) {
            return -1;
        }

        for (int i = 0; i <= m_activeIndex && i < n; ++i) {
            if (isItemValid(i, pm)) {
                return i;
            }
        }
        return -1;
    }

    int findPrevValidIndex(const PresetManager& pm) const {
        std::vector<int> valid = collectValidIndices(pm);
        if (valid.empty()) {
            return -1;
        }

        int n = static_cast<int>(m_state.items.size());
        if (m_activeIndex < 0 || m_activeIndex >= n) {
            return valid.back();
        }

        for (int i = m_activeIndex - 1; i >= 0; --i) {
            if (isItemValid(i, pm)) {
                return i;
            }
        }
        for (int i = n - 1; i >= m_activeIndex; --i) {
            if (isItemValid(i, pm)) {
                return i;
            }
        }
        return -1;
    }
};
