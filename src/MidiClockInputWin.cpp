#ifdef _WIN32

#include "MidiClockInput.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#pragma comment(lib, "winmm.lib")

struct MidiClockInput::Impl {
    HMIDIIN midiIn = nullptr;
    UINT openDeviceId = MIDI_MAPPER;
    std::string selectedName;
    bool initialized = false;
    MidiClockDecoder decoder;

    static void CALLBACK midiInProc(HMIDIIN hMidiIn,
                                    UINT wMsg,
                                    DWORD_PTR dwInstance,
                                    DWORD_PTR dwParam1,
                                    DWORD_PTR dwParam2) {
        (void)hMidiIn;
        (void)dwParam2;
        auto* impl = reinterpret_cast<Impl*>(dwInstance);
        if (!impl) return;
        if (wMsg == MIM_DATA) {
            impl->decoder.processShortMessage(static_cast<uint32_t>(dwParam1),
                                              MidiClockDecoder::steadyNowNs());
        }
    }

    static std::string wideToUtf8(const wchar_t* wstr) {
        if (!wstr || wstr[0] == L'\0') return "";
        int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
        if (needed <= 1) return "";
        std::string out(static_cast<size_t>(needed - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
        return out;
    }

    void closeDevice() {
        if (midiIn) {
            midiInStop(midiIn);
            midiInReset(midiIn);
            midiInClose(midiIn);
            midiIn = nullptr;
        }
    }
};

bool MidiClockInput::supportsVirtualPort() {
    return false;
}

MidiClockInput::MidiClockInput()
    : m_impl(std::make_unique<Impl>()) {}

MidiClockInput::~MidiClockInput() {
    cleanup();
}

bool MidiClockInput::init(const std::string& virtualPortName) {
    (void)virtualPortName;
    if (!m_impl) return false;
    m_impl->initialized = true;
    return true;
}

void MidiClockInput::cleanup() {
    if (!m_impl) return;
    m_impl->closeDevice();
    m_impl->initialized = false;
}

std::vector<MidiSourceInfo> MidiClockInput::refreshSources() {
    std::vector<MidiSourceInfo> sources;
    if (!m_impl) return sources;

    const UINT count = midiInGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            std::string name = Impl::wideToUtf8(caps.szPname);
            if (!name.empty()) {
                sources.push_back({std::move(name), false});
            }
        }
    }
    return sources;
}

bool MidiClockInput::selectSourceByName(const std::string& sourceName) {
    if (!m_impl || !m_impl->initialized) return false;

    m_impl->closeDevice();
    m_impl->decoder.reset(/*preserveLastBpm=*/true);

    const UINT count = midiInGetNumDevs();
    if (count == 0) {
        m_impl->selectedName.clear();
        m_impl->decoder.setConnectedSourceName("");
        return false;
    }

    UINT targetIdx = 0;
    std::string resolvedName;
    bool found = false;
    for (UINT i = 0; i < count; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            std::string name = Impl::wideToUtf8(caps.szPname);
            if (!sourceName.empty() && name == sourceName) {
                targetIdx = i;
                resolvedName = name;
                found = true;
                break;
            }
            if (resolvedName.empty()) {
                targetIdx = i;
                resolvedName = name;
            }
        }
    }

    if ((!found && !sourceName.empty()) || resolvedName.empty()) {
        m_impl->selectedName.clear();
        m_impl->decoder.setConnectedSourceName("");
        return false;
    }

    HMIDIIN handle = nullptr;
    MMRESULT res = midiInOpen(&handle,
                              targetIdx,
                              reinterpret_cast<DWORD_PTR>(&Impl::midiInProc),
                              reinterpret_cast<DWORD_PTR>(m_impl.get()),
                              CALLBACK_FUNCTION);
    if (res != MMSYSERR_NOERROR || !handle) {
        m_impl->selectedName.clear();
        m_impl->decoder.setConnectedSourceName("");
        return false;
    }

    m_impl->midiIn = handle;
    m_impl->openDeviceId = targetIdx;
    m_impl->selectedName = resolvedName;
    m_impl->decoder.setConnectedSourceName(resolvedName);
    midiInStart(handle);
    return true;
}

const std::string& MidiClockInput::selectedSourceName() const {
    return m_impl->selectedName;
}

bool MidiClockInput::isVirtualPortSelected() const {
    return false;
}

MidiClockSnapshot MidiClockInput::pollSnapshot() const {
    if (!m_impl) return {};
    return m_impl->decoder.snapshot(MidiClockDecoder::steadyNowNs());
}

#endif // _WIN32
