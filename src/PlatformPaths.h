#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

namespace PlatformPaths {

// Returns per-user application data directory for Fatakda v2, or empty path if unavailable.
inline std::filesystem::path appSupportDir() {
#ifdef _WIN32
    if (const char* appData = std::getenv("APPDATA"); appData && appData[0] != '\0') {
        return std::filesystem::path(appData) / "Fatakda v2";
    }
    if (const char* profile = std::getenv("USERPROFILE"); profile && profile[0] != '\0') {
        return std::filesystem::path(profile) / "AppData" / "Roaming" / "Fatakda v2";
    }
#else
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / "Library" / "Application Support" / "Fatakda v2";
    }
#endif
    return {};
}

inline std::string appSupportSubpath(const char* relativeLeaf, const char* fallbackRelative) {
    std::filesystem::path base = appSupportDir();
    if (!base.empty()) {
        return (base / relativeLeaf).string();
    }
    return fallbackRelative;
}

inline std::filesystem::path defaultRecordingsDir() {
#ifdef _WIN32
    if (const char* profile = std::getenv("USERPROFILE"); profile && profile[0] != '\0') {
        return std::filesystem::path(profile) / "Videos" / "Fatakda v2";
    }
#else
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / "Movies" / "Fatakda v2";
    }
#endif
    return std::filesystem::path("recordings");
}

} // namespace PlatformPaths
