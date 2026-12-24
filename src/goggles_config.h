#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "goggles_math.h"
#include "goggles_security.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace simgoggles {

inline std::string TrimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

inline bool ParseBoolValue(const std::string& raw, bool fallback) {
    std::string v = ToLowerAscii(TrimAscii(raw));
    if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return fallback;
}

inline float ParseFloatValue(const std::string& raw, float fallback) {
    try {
        std::string v = TrimAscii(raw);
        if (v.empty()) return fallback;
        return std::stof(v);
    } catch (...) {
        return fallback;
    }
}

inline std::filesystem::path GetAppDataDir() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
    if (n > 0 && n < std::size(buf)) {
        return std::filesystem::path(buf) / L"OpenXR-SimGoggles";
    }
    return std::filesystem::temp_directory_path() / L"OpenXR-SimGoggles";
}

inline std::filesystem::path ResolveConfigPath(const std::wstring& dllPath) {
    // Priority 1: %LOCALAPPDATA%\OpenXR-SimGoggles\simgoggles.ini
    auto userIni = GetAppDataDir() / L"simgoggles.ini";
    if (std::filesystem::exists(userIni)) {
        return userIni;
    }
    // Priority 2: simgoggles.ini alongside DLL
    if (!dllPath.empty()) {
        auto localIni = std::filesystem::path(dllPath).parent_path() / L"simgoggles.ini";
        if (std::filesystem::exists(localIni)) {
            return localIni;
        }
    }
    return userIni;
}

inline int ParseTurboModeValue(const std::string& raw, int fallback) {
    std::string v = ToLowerAscii(TrimAscii(raw));
    if (v == "0" || v == "false" || v == "no" || v == "off") return 0;
    if (v == "1" || v == "true" || v == "yes" || v == "on" || v == "inline") return 1;
    if (v == "2" || v == "async" || v == "worker") return 2;
    return fallback;
}

inline void ApplyKeyValue(GogglesProfile& p, const std::string& keyLower, const std::string& val) {
    if (keyLower == "enabled")                p.enabled = ParseBoolValue(val, p.enabled);
    else if (keyLower == "crop_enabled")      p.crop_enabled = ParseBoolValue(val, p.crop_enabled);
    else if (keyLower == "crop_mode") {
        std::string m = ToLowerAscii(TrimAscii(val));
        if (m == "degrees" || m == "deg" || m == "1") p.crop_mode = CropMode::Degrees;
        else p.crop_mode = CropMode::Percent;
    }
    else if (keyLower == "fov_outer_pct")     p.fov_outer_pct = std::clamp(ParseFloatValue(val, p.fov_outer_pct), 40.0f, 100.0f);
    else if (keyLower == "fov_inner_pct")     p.fov_inner_pct = std::clamp(ParseFloatValue(val, p.fov_inner_pct), 50.0f, 100.0f);
    else if (keyLower == "fov_up_pct")        p.fov_up_pct    = std::clamp(ParseFloatValue(val, p.fov_up_pct),    35.0f, 100.0f);
    else if (keyLower == "fov_down_pct")      p.fov_down_pct  = std::clamp(ParseFloatValue(val, p.fov_down_pct),  35.0f, 100.0f);
    else if (keyLower == "fov_outer_deg")     p.fov_outer_deg = std::clamp(ParseFloatValue(val, p.fov_outer_deg), 25.0f, 80.0f);
    else if (keyLower == "fov_inner_deg")     p.fov_inner_deg = std::clamp(ParseFloatValue(val, p.fov_inner_deg), 20.0f, 70.0f);
    else if (keyLower == "fov_up_deg")        p.fov_up_deg    = std::clamp(ParseFloatValue(val, p.fov_up_deg),    15.0f, 70.0f);
    else if (keyLower == "fov_down_deg")      p.fov_down_deg  = std::clamp(ParseFloatValue(val, p.fov_down_deg),  15.0f, 70.0f);
    else if (keyLower == "scale_resolution")  p.scale_resolution = ParseBoolValue(val, p.scale_resolution);
    else if (keyLower == "resolution_scale") {
        const float s = std::clamp(ParseFloatValue(val, p.resolution_scale), 0.50f, 1.50f);
        p.resolution_scale = s;
        p.resolution_scale_x = s;
        p.resolution_scale_y = s;
    }
    else if (keyLower == "resolution_scale_x" || keyLower == "scale_x")
        p.resolution_scale_x = std::clamp(ParseFloatValue(val, p.resolution_scale_x), 0.50f, 1.50f);
    else if (keyLower == "resolution_scale_y" || keyLower == "scale_y")
        p.resolution_scale_y = std::clamp(ParseFloatValue(val, p.resolution_scale_y), 0.50f, 1.50f);
    else if (keyLower == "world_scale_pct" || keyLower == "world_scale")
        p.world_scale_pct = std::clamp(ParseFloatValue(val, p.world_scale_pct), 70.0f, 130.0f);
    else if (keyLower == "goggles_ham_enabled" || keyLower == "ham_enabled")
        p.goggles_ham_enabled = ParseBoolValue(val, p.goggles_ham_enabled);
    else if (keyLower == "ham_corner_radius")
        p.ham_corner_radius = std::clamp(ParseFloatValue(val, p.ham_corner_radius), 0.05f, 0.45f);
    else if (keyLower == "ham_segments")
        p.ham_segments = std::clamp(static_cast<uint32_t>(std::lround(ParseFloatValue(val, static_cast<float>(p.ham_segments)))), 4u, 24u);
    else if (keyLower == "turbo_mode")        p.turbo_mode = ParseTurboModeValue(val, p.turbo_mode);
    else if (keyLower == "cpu_boost")         p.cpu_boost = ParseBoolValue(val, p.cpu_boost);
    else if (keyLower == "require_signed_for_eac") p.require_signed_for_eac = ParseBoolValue(val, p.require_signed_for_eac);
    else if (keyLower == "session_log")       p.session_log = ParseBoolValue(val, p.session_log);
}

inline GogglesProfile LoadProfileForProcess(const std::filesystem::path& iniPath, const std::string& exeNameLower, bool* foundFile = nullptr) {
    GogglesProfile profile{};
    if (foundFile) *foundFile = false;
    std::ifstream in(iniPath);
    if (!in.is_open()) {
        return profile;
    }
    if (foundFile) *foundFile = true;

    // Two-pass parse: apply [default] first, then [<exeNameLower>] so section order never matters.
    std::string section;
    std::string line;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    auto parsePass = [&](const std::string& targetSection) {
        std::istringstream ss(content);
        section.clear();
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t commentPos = line.find_first_of(";#");
            if (commentPos != std::string::npos) line = line.substr(0, commentPos);
            line = TrimAscii(line);
            if (line.empty()) continue;

            if (line.front() == '[' && line.back() == ']') {
                section = ToLowerAscii(TrimAscii(line.substr(1, line.size() - 2)));
                continue;
            }
            if (section != targetSection) continue;

            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = ToLowerAscii(TrimAscii(line.substr(0, eq)));
            std::string v = TrimAscii(line.substr(eq + 1));
            ApplyKeyValue(profile, k, v);
        }
    };

    parsePass("default");
    if (!exeNameLower.empty()) {
        parsePass(exeNameLower);
    }
    return profile;
}

inline uint64_t GetFileWriteTimeTicks(const std::filesystem::path& p) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fad)) {
        return 0;
    }
    ULARGE_INTEGER uli{};
    uli.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    uli.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    return uli.QuadPart;
}

inline bool LoadCachedHeadsetFov(XrFovf& outLeftEyeFov) {
    auto cachePath = GetAppDataDir() / L"headset_fov_cache.ini";
    std::ifstream in(cachePath);
    if (!in.is_open()) return false;
    XrFovf f{};
    int count = 0;
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = ToLowerAscii(TrimAscii(line.substr(0, eq)));
        std::string v = TrimAscii(line.substr(eq + 1));
        if (k == "angle_left")       { f.angleLeft  = ParseFloatValue(v, 0.0f); ++count; }
        else if (k == "angle_right") { f.angleRight = ParseFloatValue(v, 0.0f); ++count; }
        else if (k == "angle_up")    { f.angleUp    = ParseFloatValue(v, 0.0f); ++count; }
        else if (k == "angle_down")  { f.angleDown  = ParseFloatValue(v, 0.0f); ++count; }
    }
    if (count == 4 && f.angleRight > f.angleLeft + 0.1f && f.angleUp > f.angleDown + 0.1f) {
        outLeftEyeFov = f;
        return true;
    }
    return false;
}

inline void SaveCachedHeadsetFov(const XrFovf& leftEyeFov) {
    try {
        auto dir = GetAppDataDir();
        std::filesystem::create_directories(dir);
        auto cachePath = dir / L"headset_fov_cache.ini";
        std::ofstream out(cachePath, std::ios::out | std::ios::trunc);
        if (!out.is_open()) return;
        out << std::fixed << std::setprecision(6)
            << "# Cached native left-eye OpenXR FOV (radians) for exact PPD-matched resolution scaling\n"
            << "angle_left="  << leftEyeFov.angleLeft  << "\n"
            << "angle_right=" << leftEyeFov.angleRight << "\n"
            << "angle_up="    << leftEyeFov.angleUp    << "\n"
            << "angle_down="  << leftEyeFov.angleDown  << "\n";
    } catch (...) {
    }
}

inline void AppendSessionLog(const std::string& line) {
    try {
        auto dir = GetAppDataDir();
        std::filesystem::create_directories(dir);
        auto logPath = dir / L"last_session.log";
        std::ofstream out(logPath, std::ios::out | std::ios::app);
        if (!out.is_open()) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        out << std::setfill('0')
            << std::setw(4) << st.wYear << "-" << std::setw(2) << st.wMonth << "-" << std::setw(2) << st.wDay << " "
            << std::setw(2) << st.wHour << ":" << std::setw(2) << st.wMinute << ":" << std::setw(2) << st.wSecond
            << "." << std::setw(3) << st.wMilliseconds << " | " << line << "\n";
    } catch (...) {
    }
}

inline void ResetSessionLog() {
    try {
        auto dir = GetAppDataDir();
        std::filesystem::create_directories(dir);
        std::ofstream out(dir / L"last_session.log", std::ios::out | std::ios::trunc);
    } catch (...) {
    }
}

} // namespace simgoggles
