#pragma once

#include <cstddef>
#include <memory>

struct LinkSnapshot {
    bool enabled = false;
    bool playing = false;
    double tempoBpm = 120.0;
    double beatPosition = 0.0; // Continuous beat count in quarter-note beats
    double phase = 0.0;        // Phase in [0.0, quantumQuarterBeats)
    std::size_t numPeers = 0;
};

// Cross-platform Pimpl wrapper around Ableton Link so Asio/Winsock headers stay
// isolated from OpenGL/GLFW headers on Windows and macOS.
class LinkSync {
public:
    LinkSync();
    ~LinkSync();

    LinkSync(const LinkSync&) = delete;
    LinkSync& operator=(const LinkSync&) = delete;

    bool init(double initialBpm = 120.0);
    void cleanup();

    void setEnabled(bool enabled);
    bool isEnabled() const;

    // Updates local Link session tempo (used as fallback when no peers are connected).
    void setTempo(double bpm);

    // Captures current Link session state at quantumQuarterBeats (e.g., 4.0 for 4/4, 3.0 for 6/8).
    LinkSnapshot poll(double quantumQuarterBeats) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
