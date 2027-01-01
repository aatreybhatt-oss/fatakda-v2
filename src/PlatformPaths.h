#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

namespace PlatformPaths {

inline std::filesystem::path pathFromUtf8(const std::string& utf8Path) {
    if (utf8Path.empty()) return {};
#if defined(__cpp_char8_t)
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(utf8Path.data()), utf8Path.size()));
#else
    return std::filesystem::u8path(utf8Path);
#endif
}

inline std::string pathToUtf8(const std::filesystem::path& path) {
#if defined(__cpp_char8_t)
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
    return path.u8string();
#endif
}

// Returns per-user application data directory for Fatakda v2, or empty path if unavailable.
inline std::filesystem::path appSupportDir() {
#ifdef _WIN32
    if (const wchar_t* appData = _wgetenv(L"APPDATA"); appData && appData[0] != L'\0') {
        return std::filesystem::path(appData) / L"Fatakda v2";
    }
    if (const wchar_t* profile = _wgetenv(L"USERPROFILE"); profile && profile[0] != L'\0') {
        return std::filesystem::path(profile) / L"AppData" / L"Roaming" / L"Fatakda v2";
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
        return pathToUtf8(base / pathFromUtf8(relativeLeaf ? relativeLeaf : ""));
    }
    return fallbackRelative;
}

inline std::filesystem::path defaultRecordingsDir() {
#ifdef _WIN32
    if (const wchar_t* profile = _wgetenv(L"USERPROFILE"); profile && profile[0] != L'\0') {
        return std::filesystem::path(profile) / L"Videos" / L"Fatakda v2";
    }
#else
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / "Movies" / "Fatakda v2";
    }
#endif
    return std::filesystem::path("recordings");
}

} // namespace PlatformPaths
