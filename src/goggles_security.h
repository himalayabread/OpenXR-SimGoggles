#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>

#include <algorithm>
#include <cctype>
#include <string>

namespace simgoggles {

struct SignatureInfo {
    bool is_trusted = false;
    LONG trust_status = -1;
    std::string status_text;
};

inline std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return s;
}

inline std::wstring GetModulePathFromAddress(void* addr) {
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr),
            &hm) || !hm) {
        return L"";
    }
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(hm, buf, static_cast<DWORD>(std::size(buf)));
    return (n > 0) ? std::wstring(buf, n) : std::wstring{};
}

inline std::string GetCurrentProcessExeNameLower() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0) return "";
    std::wstring full(buf, n);
    size_t slash = full.find_last_of(L"\\/");
    std::wstring base = (slash == std::wstring::npos) ? full : full.substr(slash + 1);
    std::string ascii;
    ascii.reserve(base.size());
    for (wchar_t wc : base) {
        ascii.push_back((wc >= 0 && wc < 128) ? static_cast<char>(std::tolower(static_cast<unsigned char>(wc))) : '_');
    }
    return ascii;
}

inline bool IsAntiCheatProtectedSim(const std::string& exeLower) {
    static const char* kProtected[] = {
        "iracingsim64dx11.exe",
        "iracingsim64dx12.exe",
        "iracingsim64.exe",
        "le mans ultimate.exe",
        "f1_24.exe",
        "f1_25.exe",
        "ea sports wrc.exe",
        "wrc.exe"
    };
    for (const char* name : kProtected) {
        if (exeLower == name) return true;
    }
    return false;
}

inline SignatureInfo VerifyAuthenticodeSignature(const std::wstring& filePath) {
    SignatureInfo info{};
    if (filePath.empty()) {
        info.status_text = "module_path_empty";
        return info;
    }

    WINTRUST_FILE_INFO fileData{};
    fileData.cbStruct = sizeof(WINTRUST_FILE_INFO);
    fileData.pcwszFilePath = filePath.c_str();

    WINTRUST_DATA trustData{};
    trustData.cbStruct = sizeof(WINTRUST_DATA);
    trustData.dwUIChoice = WTD_UI_NONE;
    // Skip live CRL/OCSP network roundtrips inside VR game startup to prevent hangs;
    // rely on Windows root chain + RFC 3161 timestamp validation.
    trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
    trustData.dwUnionChoice = WTD_CHOICE_FILE;
    trustData.pFile = &fileData;
    trustData.dwStateAction = WTD_STATEACTION_VERIFY;
    trustData.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_LIFETIME_SIGNING_FLAG;

    GUID policyGuid = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG status = WinVerifyTrust(nullptr, &policyGuid, &trustData);

    trustData.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &policyGuid, &trustData);

    info.trust_status = status;
    info.is_trusted = (status == ERROR_SUCCESS);
    switch (status) {
        case ERROR_SUCCESS:            info.status_text = "valid_trusted"; break;
        case TRUST_E_NOSIGNATURE:      info.status_text = "unsigned"; break;
        case TRUST_E_EXPLICIT_DISTRUST:info.status_text = "explicit_distrust"; break;
        case TRUST_E_SUBJECT_NOT_TRUSTED: info.status_text = "subject_not_trusted"; break;
        case CRYPT_E_SECURITY_SETTINGS:info.status_text = "blocked_by_policy"; break;
        case CERT_E_UNTRUSTEDROOT:     info.status_text = "untrusted_root_ca"; break;
        case CERT_E_EXPIRED:           info.status_text = "expired_certificate"; break;
        default:                       info.status_text = "verify_failed"; break;
    }
    return info;
}

} // namespace simgoggles
