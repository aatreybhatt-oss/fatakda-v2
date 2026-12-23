#if !defined(FATAKDA_NO_LINK)
    #if defined(_WIN32)
        #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
        #endif
        #ifndef NOMINMAX
        #define NOMINMAX
        #endif
        #ifndef _WIN32_WINNT
        #define _WIN32_WINNT 0x0601
        #endif
        #ifndef LINK_PLATFORM_WINDOWS
        #define LINK_PLATFORM_WINDOWS 1
        #endif
        #ifndef INCL_EXTRA_HTON_FUNCTIONS
        #define INCL_EXTRA_HTON_FUNCTIONS 1
        #endif
    #elif defined(__APPLE__)
        #ifndef LINK_PLATFORM_MACOSX
        #define LINK_PLATFORM_MACOSX 1
        #endif
        #ifndef LINK_PLATFORM_UNIX
        #define LINK_PLATFORM_UNIX 1
        #endif
    #else
        #ifndef LINK_PLATFORM_LINUX
        #define LINK_PLATFORM_LINUX 1
        #endif
        #ifndef LINK_PLATFORM_UNIX
        #define LINK_PLATFORM_UNIX 1
        #endif
    #endif
    #ifndef ASIO_STANDALONE
    #define ASIO_STANDALONE 1
    #endif
    #ifndef ASIO_NO_TYPEID
    #define ASIO_NO_TYPEID 1
    #endif
    #ifndef ASIO_VERSION_NAMESPACE
    #define ASIO_VERSION_NAMESPACE link_asio_1_38_2
    #endif
    #include <ableton/Link.hpp>
#endif

#include "LinkSync.h"

#include <algorithm>
#include <cmath>

struct LinkSync::Impl {
#if !defined(FATAKDA_NO_LINK)
    std::unique_ptr<ableton::Link> link;
#endif
    bool enabled = false;
    double fallbackBpm = 120.0;
};

LinkSync::LinkSync()
    : m_impl(std::make_unique<Impl>()) {}

LinkSync::~LinkSync() {
    cleanup();
}

bool LinkSync::init(double initialBpm) {
    const double clampedBpm = std::isfinite(initialBpm)
        ? std::clamp(initialBpm, 20.0, 300.0)
        : 120.0;
    m_impl->fallbackBpm = clampedBpm;

#if !defined(FATAKDA_NO_LINK)
    if (!m_impl->link) {
        m_impl->link = std::make_unique<ableton::Link>(clampedBpm);
        m_impl->link->enableStartStopSync(true);
        m_impl->link->enable(false);
    }
    m_impl->enabled = false;
    return true;
#else
    return false;
#endif
}

void LinkSync::cleanup() {
    if (!m_impl) return;
#if !defined(FATAKDA_NO_LINK)
    if (m_impl->link) {
        m_impl->link->enable(false);
        m_impl->link.reset();
    }
#endif
    m_impl->enabled = false;
}

void LinkSync::setEnabled(bool enabled) {
    if (!m_impl) return;
    if (m_impl->enabled == enabled) return;
    m_impl->enabled = enabled;
#if !defined(FATAKDA_NO_LINK)
    if (m_impl->link) {
        m_impl->link->enable(enabled);
    }
#endif
}

bool LinkSync::isEnabled() const {
    return m_impl && m_impl->enabled;
}

void LinkSync::setTempo(double bpm) {
    if (!m_impl || !std::isfinite(bpm)) return;
    const double clampedBpm = std::clamp(bpm, 20.0, 300.0);
    m_impl->fallbackBpm = clampedBpm;
#if !defined(FATAKDA_NO_LINK)
    if (m_impl->link) {
        const auto now = m_impl->link->clock().micros();
        auto state = m_impl->link->captureAppSessionState();
        state.setTempo(clampedBpm, now);
        m_impl->link->commitAppSessionState(state);
    }
#endif
}

LinkSnapshot LinkSync::poll(double quantumQuarterBeats) const {
    LinkSnapshot out;
    if (!m_impl || !m_impl->enabled) {
        return out;
    }

    const double q = (std::isfinite(quantumQuarterBeats) && quantumQuarterBeats > 0.0)
        ? quantumQuarterBeats
        : 4.0;

#if !defined(FATAKDA_NO_LINK)
    if (!m_impl->link) {
        return out;
    }
    const auto now = m_impl->link->clock().micros();
    const auto state = m_impl->link->captureAppSessionState();
    out.enabled = m_impl->link->isEnabled();
    out.playing = state.isPlaying();
    out.tempoBpm = state.tempo();
    out.beatPosition = state.beatAtTime(now, q);
    out.phase = state.phaseAtTime(now, q);
    out.numPeers = m_impl->link->numPeers();
#else
    (void)q;
    out.tempoBpm = m_impl->fallbackBpm;
#endif
    return out;
}
