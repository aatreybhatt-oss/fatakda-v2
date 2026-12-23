#include "MidiClockInput.h"

#import <CoreMIDI/CoreMIDI.h>
#import <Foundation/Foundation.h>

#include <atomic>
#include <iostream>

struct MidiClockInput::Impl {
    MIDIClientRef client = 0;
    MIDIEndpointRef virtualDest = 0;
    MIDIPortRef inputPort = 0;
    MIDIEndpointRef connectedEndpoint = 0;

    std::string virtualPortName = "Fatakda v2 Clock In";
    std::string selectedName;
    std::atomic<bool> virtualSelected{true};
    bool initialized = false;

    MidiClockDecoder decoder;

    static void virtualReadProc(const MIDIPacketList* pktlist, void* readProcRefCon, void* srcConnRefCon) {
        (void)srcConnRefCon;
        auto* impl = static_cast<Impl*>(readProcRefCon);
        if (!impl || !pktlist || !impl->virtualSelected.load(std::memory_order_relaxed)) {
            return;
        }
        const uint64_t nowNs = MidiClockDecoder::steadyNowNs();
        const MIDIPacket* pkt = &pktlist->packet[0];
        for (UInt32 i = 0; i < pktlist->numPackets; ++i) {
            if (pkt->length > 0) {
                impl->decoder.processBytes(pkt->data, pkt->length, nowNs);
            }
            pkt = MIDIPacketNext(pkt);
        }
    }

    static void externalReadProc(const MIDIPacketList* pktlist, void* readProcRefCon, void* srcConnRefCon) {
        (void)srcConnRefCon;
        auto* impl = static_cast<Impl*>(readProcRefCon);
        if (!impl || !pktlist || impl->virtualSelected.load(std::memory_order_relaxed)) {
            return;
        }
        const uint64_t nowNs = MidiClockDecoder::steadyNowNs();
        const MIDIPacket* pkt = &pktlist->packet[0];
        for (UInt32 i = 0; i < pktlist->numPackets; ++i) {
            if (pkt->length > 0) {
                impl->decoder.processBytes(pkt->data, pkt->length, nowNs);
            }
            pkt = MIDIPacketNext(pkt);
        }
    }

    static std::string endpointDisplayName(MIDIEndpointRef ep) {
        if (!ep) return "";
        CFStringRef cfName = nullptr;
        OSStatus status = MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &cfName);
        if (status != noErr || !cfName) {
            status = MIDIObjectGetStringProperty(ep, kMIDIPropertyName, &cfName);
        }
        if (status != noErr || !cfName) {
            return "";
        }
        @autoreleasepool {
            NSString* ns = (__bridge_transfer NSString*)cfName;
            return ns ? std::string([ns UTF8String]) : std::string();
        }
    }

    void disconnectExternal() {
        if (inputPort && connectedEndpoint) {
            MIDIPortDisconnectSource(inputPort, connectedEndpoint);
            connectedEndpoint = 0;
        }
    }
};

bool MidiClockInput::supportsVirtualPort() {
    return true;
}

MidiClockInput::MidiClockInput()
    : m_impl(std::make_unique<Impl>()) {}

MidiClockInput::~MidiClockInput() {
    cleanup();
}

bool MidiClockInput::init(const std::string& virtualPortName) {
    if (!m_impl) return false;
    if (m_impl->initialized) return true;

    if (!virtualPortName.empty()) {
        m_impl->virtualPortName = virtualPortName;
    }

    @autoreleasepool {
        CFStringRef clientName = CFSTR("Fatakda v2 MIDI");
        OSStatus err = MIDIClientCreate(clientName, nullptr, nullptr, &m_impl->client);
        if (err != noErr) {
            std::cerr << "[MidiClockInput] MIDIClientCreate failed: " << err << std::endl;
            return false;
        }

        NSString* nsPortName = [NSString stringWithUTF8String:m_impl->virtualPortName.c_str()];
        if (!nsPortName) nsPortName = @"Fatakda v2 Clock In";
        err = MIDIDestinationCreate(m_impl->client,
                                    (__bridge CFStringRef)nsPortName,
                                    Impl::virtualReadProc,
                                    m_impl.get(),
                                    &m_impl->virtualDest);
        if (err != noErr) {
            std::cerr << "[MidiClockInput] MIDIDestinationCreate failed: " << err << std::endl;
            m_impl->virtualDest = 0;
        }

        err = MIDIInputPortCreate(m_impl->client,
                                  CFSTR("Fatakda v2 Input"),
                                  Impl::externalReadProc,
                                  m_impl.get(),
                                  &m_impl->inputPort);
        if (err != noErr) {
            std::cerr << "[MidiClockInput] MIDIInputPortCreate failed: " << err << std::endl;
            m_impl->inputPort = 0;
        }
    }

    m_impl->initialized = true;
    m_impl->selectedName = m_impl->virtualPortName;
    m_impl->virtualSelected.store(true, std::memory_order_relaxed);
    m_impl->decoder.setConnectedSourceName(m_impl->virtualPortName);
    return true;
}

void MidiClockInput::cleanup() {
    if (!m_impl) return;
    m_impl->disconnectExternal();
    if (m_impl->inputPort) {
        MIDIPortDispose(m_impl->inputPort);
        m_impl->inputPort = 0;
    }
    if (m_impl->virtualDest) {
        MIDIEndpointDispose(m_impl->virtualDest);
        m_impl->virtualDest = 0;
    }
    if (m_impl->client) {
        MIDIClientDispose(m_impl->client);
        m_impl->client = 0;
    }
    m_impl->initialized = false;
}

std::vector<MidiSourceInfo> MidiClockInput::refreshSources() {
    std::vector<MidiSourceInfo> sources;
    if (!m_impl) return sources;

    if (m_impl->virtualDest) {
        sources.push_back({m_impl->virtualPortName, true});
    }

    const ItemCount count = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < count; ++i) {
        MIDIEndpointRef ep = MIDIGetSource(i);
        if (!ep) continue;
        std::string name = Impl::endpointDisplayName(ep);
        if (!name.empty() && name != m_impl->virtualPortName) {
            sources.push_back({std::move(name), false});
        }
    }
    return sources;
}

bool MidiClockInput::selectSourceByName(const std::string& sourceName) {
    if (!m_impl || !m_impl->initialized) return false;

    m_impl->disconnectExternal();
    m_impl->decoder.reset(/*preserveLastBpm=*/true);

    if (sourceName.empty() || sourceName == m_impl->virtualPortName) {
        m_impl->selectedName = m_impl->virtualPortName;
        m_impl->virtualSelected.store(true, std::memory_order_relaxed);
        m_impl->decoder.setConnectedSourceName(m_impl->virtualPortName);
        return (m_impl->virtualDest != 0);
    }

    const ItemCount count = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < count; ++i) {
        MIDIEndpointRef ep = MIDIGetSource(i);
        if (!ep) continue;
        std::string name = Impl::endpointDisplayName(ep);
        if (name == sourceName) {
            if (!m_impl->inputPort) break;
            OSStatus err = MIDIPortConnectSource(m_impl->inputPort, ep, m_impl.get());
            if (err == noErr) {
                m_impl->connectedEndpoint = ep;
                m_impl->selectedName = sourceName;
                m_impl->virtualSelected.store(false, std::memory_order_relaxed);
                m_impl->decoder.setConnectedSourceName(sourceName);
                return true;
            }
            break;
        }
    }

    // Requested external source missing; keep virtual port active as fallback
    m_impl->selectedName = m_impl->virtualPortName;
    m_impl->virtualSelected.store(true, std::memory_order_relaxed);
    m_impl->decoder.setConnectedSourceName(m_impl->virtualPortName);
    return false;
}

const std::string& MidiClockInput::selectedSourceName() const {
    return m_impl->selectedName;
}

bool MidiClockInput::isVirtualPortSelected() const {
    return m_impl && m_impl->virtualSelected.load(std::memory_order_relaxed);
}

MidiClockSnapshot MidiClockInput::pollSnapshot() const {
    if (!m_impl) return {};
    return m_impl->decoder.snapshot(MidiClockDecoder::steadyNowNs());
}
