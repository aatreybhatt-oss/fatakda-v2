#pragma once

#include "MidiClockDecoder.h"

#include <memory>
#include <string>
#include <vector>

struct MidiSourceInfo {
    std::string name;
    bool isVirtual = false;
};

// Cross-platform Pimpl MIDI Clock receiver
// (macOS CoreMIDI in MidiClockInput.mm; Windows WinMM in MidiClockInputWin.cpp).
class MidiClockInput {
public:
    static bool supportsVirtualPort();

    MidiClockInput();
    ~MidiClockInput();

    MidiClockInput(const MidiClockInput&) = delete;
    MidiClockInput& operator=(const MidiClockInput&) = delete;

    bool init(const std::string& virtualPortName = "Fatakda v2 Clock In");
    void cleanup();

    std::vector<MidiSourceInfo> refreshSources();
    bool selectSourceByName(const std::string& sourceName);
    const std::string& selectedSourceName() const;
    bool isVirtualPortSelected() const;

    MidiClockSnapshot pollSnapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
