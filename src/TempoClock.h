#pragma once

#include "TempoUtils.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class AudioEngine;
class LinkSync;
class MidiClockInput;

struct TempoFrameState {
    TempoSourceMode mode = TempoSourceMode::AutoBtt;
    bool beatTrackerBypassed = false;
    bool musicalClockActive = false; // True in Manual / Link / MIDI Clock

    bool beatTriggered = false;
    bool locked = false;
    bool dawPlaying = false;
    bool freewheeling = false;

    float displayQuarterBpm = 0.0f;  // Quarter-note BPM shown to user
    float beatUnitBpm = 120.0f;      // Beat-unit BPM driving LFO, AD, Soft-Cut, MoodMachine
    float rawBpm = 0.0f;
    float tempoCertainty = 0.0f;

    bool isDoubleTime = false;
    bool isHalved = false;
    int rateChoice = 1;              // 0: 1/2x, 1: 1x, 2: 2x

    TimeSignature timeSig{};
    int beatsPerBar = 4;
    int currentBar = 1;
    int beatInBar = 1;

    uint64_t masterBeatCount = 0;
    double beatPhase = 0.0;          // [0.0, 1.0)
    double continuousBeat = 0.0;     // Monotonic continuous beat position
    double beatDelta = 0.0;          // Beats elapsed since previous frame

    std::size_t linkPeers = 0;
    std::string midiSourceName;
};

// Unified cross-platform master tempo & bar clock supporting:
// - Auto (BTT audio beat tracker)
// - Manual (bypassed BTT + user BPM + Tap Tempo + Time Signature)
// - Ableton Link (bypassed BTT + Link session + Time Signature + freewheel fallback)
// - MIDI Clock (bypassed BTT + 24-PPQN MIDI Clock + Time Signature + freewheel fallback)
class TempoClock {
public:
    TempoClock();

    void setMode(TempoSourceMode mode, AudioEngine& audio, LinkSync& link);
    TempoSourceMode mode() const { return m_mode; }

    void setManualBpm(float bpm);
    float manualBpm() const { return static_cast<float>(m_manualBpm); }

    void setTimeSignature(int numerator, int denominator);
    TimeSignature timeSignature() const { return m_timeSig; }

    void setRateChoice(int rateChoice, AudioEngine& audio);
    int rateChoice() const { return m_rateChoice; }

    // Records a Tap Tempo hit; updates manual BPM from tap interval and aligns beat phase.
    void tapTempo();

    // Snaps Bar 1, Beat 1 to right now (without disrupting external Link peers).
    void alignBeatOne();

    // Resets beat/bar counters cleanly (and BTT tracker when in Auto mode).
    void resetAll(AudioEngine& audio);

    // Advances clock by one frame and produces synchronized beat/bar/phase state.
    TempoFrameState update(float dtFallback,
                           AudioEngine& audio,
                           LinkSync& link,
                           MidiClockInput& midi);

    int displayStepForInterval(int intervalBeats) const;

private:
    void applyTimeSigOrRateResync(int oldDen, int oldRateChoice);

    TempoSourceMode m_mode = TempoSourceMode::AutoBtt;
    double m_manualBpm = 120.0;
    double m_lastKnownQuarterBpm = 120.0;
    TimeSignature m_timeSig{4, 4};
    int m_rateChoice = 1; // 0: 1/2x, 1: 1x, 2: 2x

    bool m_hasPrevSteady = false;
    std::chrono::steady_clock::time_point m_prevSteady{};

    double m_continuousBeat = 0.0;
    int64_t m_lastBeatFloor = 0;
    uint64_t m_masterBeatCount = 0;
    bool m_pendingForceBeatTrigger = false;
    bool m_suppressNextBeatDelta = false;

    // Link tracking state
    bool m_linkInitialized = false;
    bool m_linkResyncAnchorOnly = false;
    double m_prevRawLinkBeat = 0.0;
    std::size_t m_prevLinkPeers = 0;

    // MIDI Clock tracking state
    bool m_midiLocked = false;
    double m_prevRawMidiBeat = 0.0;
    uint64_t m_lastMidiStartSeq = 0;

    // Tap tempo history
    std::vector<std::chrono::steady_clock::time_point> m_tapTimes;
};
