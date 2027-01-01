#include "TempoClock.h"

#include "AudioEngine.h"
#include "LinkSync.h"
#include "MidiClockInput.h"

#include <algorithm>
#include <cmath>

namespace {

double positiveFmod(double x, double m) {
    if (m <= 0.0) return 0.0;
    double r = std::fmod(x, m);
    if (r < 0.0) r += m;
    return r;
}

} // namespace

TempoClock::TempoClock() = default;

void TempoClock::setMode(TempoSourceMode mode, AudioEngine& audio, LinkSync& link) {
    if (m_mode == mode) {
        audio.setBeatTrackerBypassed(m_mode != TempoSourceMode::AutoBtt);
        link.setEnabled(m_mode == TempoSourceMode::Link);
        return;
    }

    m_mode = mode;
    const bool bypass = (m_mode != TempoSourceMode::AutoBtt);
    audio.setBeatTrackerBypassed(bypass);
    link.setEnabled(m_mode == TempoSourceMode::Link);

    if (m_mode == TempoSourceMode::Link) {
        m_linkInitialized = false;
        m_linkResyncAnchorOnly = false;
        m_prevLinkPeers = 0;
    } else if (m_mode == TempoSourceMode::MidiClock) {
        m_midiLocked = false;
        m_prevRawMidiBeat = 0.0;
    } else if (m_mode == TempoSourceMode::Manual) {
        m_lastKnownQuarterBpm = m_manualBpm;
    } else {
        // Returning to Auto (BTT)
        m_masterBeatCount = audio.getBeatCount();
        m_continuousBeat = static_cast<double>(m_masterBeatCount);
        m_lastBeatFloor = static_cast<int64_t>(m_masterBeatCount);
    }

    m_suppressNextBeatDelta = true;
}

void TempoClock::setManualBpm(float bpm) {
    if (!std::isfinite(bpm)) return;
    m_manualBpm = std::clamp(static_cast<double>(bpm),
                             static_cast<double>(kMinManualBpm),
                             static_cast<double>(kMaxManualBpm));
    if (m_mode == TempoSourceMode::Manual) {
        m_lastKnownQuarterBpm = m_manualBpm;
    }
}

void TempoClock::setTimeSignature(int numerator, int denominator) {
    const int oldDen = m_timeSig.denominator;
    m_timeSig = TimeSignature::clamped(numerator, denominator);
    if (oldDen != m_timeSig.denominator) {
        applyTimeSigOrRateResync(oldDen, m_rateChoice);
    }
}

void TempoClock::setRateChoice(int rateChoice, AudioEngine& audio) {
    const int clamped = std::clamp(rateChoice, 0, 2);
    const int oldRate = m_rateChoice;
    m_rateChoice = clamped;
    if (m_mode == TempoSourceMode::AutoBtt) {
        audio.setDoubleTimeEnabled(clamped == 2);
    }
    if (oldRate != clamped) {
        applyTimeSigOrRateResync(m_timeSig.denominator, oldRate);
    }
}

void TempoClock::applyTimeSigOrRateResync(int oldDen, int oldRateChoice) {
    (void)oldDen;
    (void)oldRateChoice;
    if (m_mode == TempoSourceMode::Link) {
        m_linkInitialized = false;
        m_linkResyncAnchorOnly = false;
    } else if (m_mode == TempoSourceMode::MidiClock) {
        m_midiLocked = false;
    }
    m_suppressNextBeatDelta = true;
}

void TempoClock::tapTempo() {
    const auto now = std::chrono::steady_clock::now();
    if (!m_tapTimes.empty()) {
        const double sinceLast = std::chrono::duration<double>(now - m_tapTimes.back()).count();
        if (sinceLast > 2.0) {
            m_tapTimes.clear();
        }
    }
    m_tapTimes.push_back(now);
    if (m_tapTimes.size() > 8) {
        m_tapTimes.erase(m_tapTimes.begin());
    }

    if (m_tapTimes.size() >= 2) {
        const double totalSec = std::chrono::duration<double>(m_tapTimes.back() - m_tapTimes.front()).count();
        const double avgBeatSec = totalSec / static_cast<double>(m_tapTimes.size() - 1);
        if (avgBeatSec > 0.05 && avgBeatSec < 4.0) {
            // Tap corresponds to one beat of the active time signature
            const double beatBpm = 60.0 / avgBeatSec;
            const double quarterBpm = beatBpm * m_timeSig.quarterNotesPerBeat();
            setManualBpm(static_cast<float>(quarterBpm));
        }
    }

    if (m_mode == TempoSourceMode::Manual) {
        // Align beat phase cleanly under the user's tap
        const int64_t nextBeat = m_lastBeatFloor + 1;
        m_continuousBeat = static_cast<double>(nextBeat);
        m_lastBeatFloor = nextBeat;
        ++m_masterBeatCount;
        m_pendingForceBeatTrigger = true;
        m_suppressNextBeatDelta = true;
    }
}

void TempoClock::alignBeatOne() {
    if (m_mode == TempoSourceMode::AutoBtt) {
        return;
    }

    m_continuousBeat = 0.0;
    m_lastBeatFloor = 0;
    m_masterBeatCount = 0;
    m_pendingForceBeatTrigger = true;
    m_suppressNextBeatDelta = true;

    if (m_mode == TempoSourceMode::Link) {
        // Keep Bar 1, Beat 1 alignment and re-anchor Link delta on the next poll
        // without snapping back to Link's bar phase or disturbing other peers.
        m_linkInitialized = true;
        m_linkResyncAnchorOnly = true;
    } else if (m_mode == TempoSourceMode::MidiClock) {
        m_midiLocked = false;
    }
}

void TempoClock::resetAll(AudioEngine& audio) {
    if (m_mode == TempoSourceMode::AutoBtt) {
        audio.resetBeatTracker();
        m_masterBeatCount = 0;
        m_continuousBeat = 0.0;
        m_lastBeatFloor = 0;
        m_pendingForceBeatTrigger = false;
        m_suppressNextBeatDelta = true;
        return;
    }

    alignBeatOne();
}

TempoFrameState TempoClock::update(float dtFallback,
                                   AudioEngine& audio,
                                   LinkSync& link,
                                   MidiClockInput& midi) {
    const auto nowSteady = std::chrono::steady_clock::now();
    double dtSteady = static_cast<double>(dtFallback);
    if (m_hasPrevSteady) {
        dtSteady = std::chrono::duration<double>(nowSteady - m_prevSteady).count();
    }
    m_prevSteady = nowSteady;
    m_hasPrevSteady = true;
    if (!std::isfinite(dtSteady) || dtSteady < 0.0 || dtSteady > 0.25) {
        dtSteady = std::clamp(static_cast<double>(dtFallback), 0.0, 0.1);
    }

    TempoFrameState out;
    out.mode = m_mode;
    out.beatTrackerBypassed = (m_mode != TempoSourceMode::AutoBtt);
    out.musicalClockActive = (m_mode != TempoSourceMode::AutoBtt);
    out.rateChoice = m_rateChoice;
    out.timeSig = m_timeSig;

    if (m_mode == TempoSourceMode::AutoBtt) {
        const float syncedBpm = audio.getCurrentBpm();
        const float rawBpm = audio.getRawBpm();
        const bool dbl = audio.isDoubleTimeEnabled();
        const bool beatEvt = audio.consumeBeatEvent();
        if (beatEvt) {
            ++m_masterBeatCount;
            m_continuousBeat = static_cast<double>(m_masterBeatCount);
            m_lastBeatFloor = static_cast<int64_t>(m_masterBeatCount);
        } else {
            const float eff = ResolveModulationBpm(syncedBpm, dbl);
            m_continuousBeat += dtSteady * (static_cast<double>(eff) / 60.0);
        }

        out.beatTriggered = beatEvt;
        out.locked = (syncedBpm > 0.0f);
        out.dawPlaying = out.locked;
        out.freewheeling = false;
        out.displayQuarterBpm = syncedBpm;
        out.beatUnitBpm = syncedBpm;
        out.rawBpm = rawBpm;
        out.tempoCertainty = audio.getTempoCertainty();
        out.isDoubleTime = dbl;
        out.isHalved = audio.isBpmHalved();
        out.beatsPerBar = 4;
        if (m_masterBeatCount == 0) {
            out.currentBar = 1;
            out.beatInBar = 1;
        } else {
            const uint64_t zeroIdx = m_masterBeatCount - 1;
            out.currentBar = static_cast<int>(zeroIdx / 4ULL) + 1;
            out.beatInBar = static_cast<int>(zeroIdx % 4ULL) + 1;
        }
        out.masterBeatCount = m_masterBeatCount;
        out.beatPhase = positiveFmod(m_continuousBeat, 1.0);
        out.continuousBeat = m_continuousBeat;
        out.beatDelta = 0.0;
        m_suppressNextBeatDelta = false;
        m_pendingForceBeatTrigger = false;
        return out;
    }

    const double rateMul = static_cast<double>(TempoRateMultiplier(m_rateChoice));
    const double beatsPerQuarter = m_timeSig.beatsPerQuarterNote();
    const double qPerBeat = m_timeSig.quarterNotesPerBeat();
    const int beatsPerBar = std::max(1, m_timeSig.numerator);

    const double prevContinuous = m_continuousBeat;
    double activeQuarterBpm = m_lastKnownQuarterBpm;
    bool beatTriggered = m_pendingForceBeatTrigger;
    m_pendingForceBeatTrigger = false;

    auto snapToBarPhaseMonotonic = [&](double rawBeatUnits) {
        const double barPhase = positiveFmod(rawBeatUnits, static_cast<double>(beatsPerBar));
        const int64_t beatWithinBar = static_cast<int64_t>(std::floor(barPhase));
        const int64_t currentBars = static_cast<int64_t>(m_masterBeatCount / static_cast<uint64_t>(beatsPerBar));
        int64_t targetFloor = currentBars * static_cast<int64_t>(beatsPerBar) + beatWithinBar;
        if (targetFloor < m_lastBeatFloor) {
            targetFloor += beatsPerBar;
        }
        m_continuousBeat = static_cast<double>(targetFloor) + (barPhase - static_cast<double>(beatWithinBar));
        m_lastBeatFloor = static_cast<int64_t>(std::floor(m_continuousBeat));
        m_masterBeatCount = static_cast<uint64_t>(std::max<int64_t>(0, m_lastBeatFloor));
        m_suppressNextBeatDelta = true;
        return barPhase;
    };

    if (m_mode == TempoSourceMode::Manual) {
        activeQuarterBpm = m_manualBpm;
        m_lastKnownQuarterBpm = m_manualBpm;
        const double beatUnitBpm = activeQuarterBpm * beatsPerQuarter * rateMul;
        m_continuousBeat += dtSteady * (beatUnitBpm / 60.0);

        out.locked = true;
        out.dawPlaying = true;
        out.freewheeling = false;
    } else if (m_mode == TempoSourceMode::Link) {
        const LinkSnapshot snap = link.poll(m_timeSig.barQuarterBeats());
        out.linkPeers = snap.numPeers;
        out.dawPlaying = snap.playing;

        if (snap.enabled && snap.numPeers > 0 && snap.tempoBpm >= 20.0 && snap.tempoBpm <= 300.0) {
            activeQuarterBpm = snap.tempoBpm;
            m_lastKnownQuarterBpm = snap.tempoBpm;
        } else {
            activeQuarterBpm = m_lastKnownQuarterBpm;
        }

        const double rawLinkBeatUnits = (snap.beatPosition / qPerBeat) * rateMul;
        const bool peersJustAppeared = (m_prevLinkPeers == 0 && snap.numPeers > 0);
        m_prevLinkPeers = snap.numPeers;

        if (snap.enabled && snap.numPeers > 0) {
            if (!m_linkInitialized || peersJustAppeared) {
                m_linkInitialized = true;
                m_linkResyncAnchorOnly = false;
                m_prevRawLinkBeat = rawLinkBeatUnits;
                snapToBarPhaseMonotonic(rawLinkBeatUnits);
            } else if (m_linkResyncAnchorOnly) {
                m_linkResyncAnchorOnly = false;
                m_prevRawLinkBeat = rawLinkBeatUnits;
            } else {
                const double delta = rawLinkBeatUnits - m_prevRawLinkBeat;
                m_prevRawLinkBeat = rawLinkBeatUnits;
                if (delta >= 0.0 && delta < 4.0) {
                    m_continuousBeat += delta;
                } else if (std::fabs(delta) >= 4.0) {
                    // External timeline jump (e.g., peer session takeover or arrangement scrub)
                    snapToBarPhaseMonotonic(rawLinkBeatUnits);
                }
            }
        } else {
            // Waiting for Link peers: freewheel smoothly at last known BPM
            const double beatUnitBpm = activeQuarterBpm * beatsPerQuarter * rateMul;
            m_continuousBeat += dtSteady * (beatUnitBpm / 60.0);
        }

        out.locked = (snap.numPeers > 0);
        out.freewheeling = (snap.numPeers == 0) || !snap.playing;
    } else if (m_mode == TempoSourceMode::MidiClock) {
        const MidiClockSnapshot midiSnap = midi.pollSnapshot();
        out.midiSourceName = midiSnap.connectedSourceName;
        out.dawPlaying = midiSnap.transportPlaying;

        if (midiSnap.active && midiSnap.bpm >= 20.0 && midiSnap.bpm <= 300.0) {
            activeQuarterBpm = midiSnap.bpm;
            m_lastKnownQuarterBpm = midiSnap.bpm;

            const double ticksPerBeat = static_cast<double>(m_timeSig.midiTicksPerBeat()) / rateMul;
            double extraTicks = 0.0;
            const uint64_t nowNs = MidiClockDecoder::steadyNowNs();
            if (midiSnap.smoothedTickIntervalSec > 0.0 && nowNs >= midiSnap.lastTickSteadyNs) {
                const double sinceTickSec = static_cast<double>(nowNs - midiSnap.lastTickSteadyNs) * 1e-9;
                extraTicks = std::clamp(sinceTickSec / midiSnap.smoothedTickIntervalSec, 0.0, 0.98);
            }
            const double rawMidiBeat = (static_cast<double>(midiSnap.totalTicks) + extraTicks) / ticksPerBeat;

            if (midiSnap.startEventSeq != m_lastMidiStartSeq) {
                m_lastMidiStartSeq = midiSnap.startEventSeq;
                m_midiLocked = true;
                m_prevRawMidiBeat = rawMidiBeat;

                const double barPhase = snapToBarPhaseMonotonic(rawMidiBeat);
                if (barPhase < 0.15) {
                    beatTriggered = true;
                }
            } else if (!m_midiLocked) {
                m_midiLocked = true;
                m_prevRawMidiBeat = rawMidiBeat;
                m_suppressNextBeatDelta = true;
            } else {
                const double delta = rawMidiBeat - m_prevRawMidiBeat;
                if (delta > 0.0) {
                    m_prevRawMidiBeat = rawMidiBeat;
                    if (delta < 4.0) {
                        m_continuousBeat += delta;
                    }
                }
            }

            out.locked = true;
            out.freewheeling = false;
        } else {
            m_midiLocked = false;
            if (midiSnap.bpm >= 20.0 && midiSnap.bpm <= 300.0) {
                m_lastKnownQuarterBpm = midiSnap.bpm;
            }
            activeQuarterBpm = m_lastKnownQuarterBpm;
            // Freewheel seamlessly at the last known BPM when MIDI transport stops
            const double beatUnitBpm = activeQuarterBpm * beatsPerQuarter * rateMul;
            m_continuousBeat += dtSteady * (beatUnitBpm / 60.0);

            out.locked = false;
            out.freewheeling = true;
        }
    }

    const int64_t newFloor = static_cast<int64_t>(std::floor(m_continuousBeat));
    if (newFloor > m_lastBeatFloor) {
        const uint64_t crossed = static_cast<uint64_t>(newFloor - m_lastBeatFloor);
        m_masterBeatCount += crossed;
        m_lastBeatFloor = newFloor;
        beatTriggered = true;
    }

    const double effectiveQuarterBpm = activeQuarterBpm * rateMul;
    const double beatUnitBpm = effectiveQuarterBpm * beatsPerQuarter;

    out.beatTriggered = beatTriggered;
    out.displayQuarterBpm = static_cast<float>(effectiveQuarterBpm);
    out.beatUnitBpm = static_cast<float>(beatUnitBpm);
    out.rawBpm = static_cast<float>(activeQuarterBpm);
    out.tempoCertainty = out.locked ? 1.0f : 0.0f;
    out.isDoubleTime = (m_rateChoice == 2);
    out.isHalved = (m_rateChoice == 0);
    out.beatsPerBar = beatsPerBar;
    out.masterBeatCount = m_masterBeatCount;
    out.currentBar = static_cast<int>(m_masterBeatCount / static_cast<uint64_t>(beatsPerBar)) + 1;
    out.beatInBar = static_cast<int>(m_masterBeatCount % static_cast<uint64_t>(beatsPerBar)) + 1;
    out.beatPhase = positiveFmod(m_continuousBeat, 1.0);
    out.continuousBeat = m_continuousBeat;
    out.beatDelta = m_suppressNextBeatDelta ? 0.0 : std::max(0.0, m_continuousBeat - prevContinuous);
    m_suppressNextBeatDelta = false;
    return out;
}

int TempoClock::displayStepForInterval(int intervalBeats) const {
    if (intervalBeats <= 0) return 0;
    if (m_mode == TempoSourceMode::AutoBtt) {
        if (m_masterBeatCount == 0) return 0;
        return static_cast<int>(((m_masterBeatCount - 1) % static_cast<uint64_t>(intervalBeats)) + 1);
    }
    return static_cast<int>((m_masterBeatCount % static_cast<uint64_t>(intervalBeats)) + 1);
}
