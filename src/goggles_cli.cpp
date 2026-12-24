// SimGoggles-CLI — Status, Signature Check, and Live INI Config Helper for OpenXR-SimGoggles

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "goggles_config.h"
#include "goggles_math.h"
#include "goggles_security.h"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

void PrintUsage() {
    std::cout
        << "OpenXR-SimGoggles CLI v1.1.0\n"
        << "Usage:\n"
        << "  SimGoggles-CLI.exe status [dll_path]        Show DLL signature, config path, and active iRacing profile\n"
        << "  SimGoggles-CLI.exe preview <outer> <inner> <up> <down> [w] [h]\n"
        << "                                              Preview FOV crop savings and PPD-matched dimensions\n"
        << "  SimGoggles-CLI.exe init-config              Write default simgoggles.ini to %LOCALAPPDATA%\\OpenXR-SimGoggles\n";
}

bool WriteDefaultConfig(const std::filesystem::path& targetPath) {
    try {
        std::filesystem::create_directories(targetPath.parent_path());
        std::ofstream out(targetPath, std::ios::out | std::ios::trunc);
        if (!out.is_open()) return false;
        out << "; OpenXR-SimGoggles Configuration\n"
            << "; Hot-reload supported while driving: crop_enabled, fov_*_pct, turbo_mode.\n"
            << "; Resolution scaling applies on VR session startup.\n\n"
            << "[default]\n"
            << "; Opt-in per executable so other VR sims (e.g. AMS2, MSFS) stay 100% untouched.\n"
            << "enabled = 0\n"
            << "crop_enabled = 1\n"
            << "crop_mode = percent\n"
            << "fov_outer_pct = 92\n"
            << "fov_inner_pct = 100\n"
            << "fov_up_pct = 78\n"
            << "fov_down_pct = 82\n"
            << "scale_resolution = 1\n"
            << "resolution_scale = 1.00\n"
            << "turbo_mode = 0\n"
            << "require_signed_for_eac = 1\n"
            << "session_log = 1\n\n"
            << "[iRacingSim64DX11.exe]\n"
            << "enabled = 1\n"
            << "crop_enabled = 1\n"
            << "crop_mode = percent\n"
            << "fov_outer_pct = 92\n"
            << "fov_inner_pct = 100\n"
            << "fov_up_pct = 78\n"
            << "fov_down_pct = 82\n"
            << "scale_resolution = 1\n"
            << "resolution_scale = 1.00\n"
            << "world_scale_pct = 100\n"
            << "goggles_ham_enabled = 1\n"
            << "ham_corner_radius = 0.28\n"
            << "turbo_mode = 2\n"
            << "cpu_boost = 1\n"
            << "require_signed_for_eac = 1\n";
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc < 2) {
        PrintUsage();
        return 0;
    }

    std::wstring cmd = argv[1];
    if (cmd == L"status") {
        std::wstring selfPath = simgoggles::GetModulePathFromAddress(reinterpret_cast<void*>(&PrintUsage));
        std::filesystem::path dllPath = (argc >= 3)
            ? std::filesystem::path(argv[2])
            : (std::filesystem::path(selfPath).parent_path() / L"OpenXR-SimGoggles.dll");

        auto sig = simgoggles::VerifyAuthenticodeSignature(dllPath.wstring());
        auto cfgPath = simgoggles::ResolveConfigPath(dllPath.wstring());
        bool foundCfg = false;
        auto irProf = simgoggles::LoadProfileForProcess(cfgPath, "iracingsim64dx11.exe", &foundCfg);

        std::wcout << L"DLL Path      : " << dllPath.wstring() << L"\n";
        std::cout  << "DLL Signed    : " << (sig.is_trusted ? "YES (Trusted Authenticode)" : "NO")
                   << " [" << sig.status_text << "]\n";
        std::wcout << L"Config Path   : " << cfgPath.wstring() << (foundCfg ? L" (Found)" : L" (Not created yet)") << L"\n";
        std::cout  << "iRacing Guard : " << (irProf.require_signed_for_eac && !sig.is_trusted
                                              ? "PASSTHROUGH (awaiting trusted Certum signature)"
                                              : (irProf.enabled ? "ACTIVE" : "DISABLED")) << "\n";
        std::cout  << std::fixed << std::setprecision(1)
                   << "iRacing Preset: enabled=" << irProf.enabled
                   << " crop=" << irProf.crop_enabled
                   << " outer=" << irProf.fov_outer_pct << "%"
                   << " inner=" << irProf.fov_inner_pct << "%"
                   << " up=" << irProf.fov_up_pct << "%"
                   << " down=" << irProf.fov_down_pct << "%"
                   << " scale_res=" << irProf.scale_resolution
                   << " ham=" << irProf.goggles_ham_enabled
                   << " world=" << irProf.world_scale_pct << "%"
                   << " turbo=" << irProf.turbo_mode
                   << " cpu_boost=" << irProf.cpu_boost << "\n";
        return 0;
    }

    if (cmd == L"preview" && argc >= 6) {
        simgoggles::GogglesProfile p{};
        p.enabled = true;
        p.crop_enabled = true;
        p.crop_mode = simgoggles::CropMode::Percent;
        p.fov_outer_pct = static_cast<float>(_wtof(argv[2]));
        p.fov_inner_pct = static_cast<float>(_wtof(argv[3]));
        p.fov_up_pct    = static_cast<float>(_wtof(argv[4]));
        p.fov_down_pct  = static_cast<float>(_wtof(argv[5]));

        uint32_t natW = (argc >= 8) ? static_cast<uint32_t>(_wtoi(argv[6])) : 3840u;
        uint32_t natH = (argc >= 8) ? static_cast<uint32_t>(_wtoi(argv[7])) : 3552u;

        XrFovf nativeFov{ -0.9425f, 0.8378f, 0.7854f, -0.8378f };
        simgoggles::LoadCachedHeadsetFov(nativeFov);

        auto crop = simgoggles::ComputeFovCrop(nativeFov, 0, p);
        uint32_t outW = natW, outH = natH;
        simgoggles::ComputePpdMatchedSwapchainDims(natW, natH, crop, p, 8192u, 8192u, outW, outH);

        std::cout << std::fixed << std::setprecision(1)
                  << "Native FOV    : " << crop.native_h_deg << " deg H x " << crop.native_v_deg << " deg V\n"
                  << "Cropped FOV   : " << crop.cropped_h_deg << " deg H x " << crop.cropped_v_deg << " deg V\n"
                  << "Swapchain Dims: " << natW << "x" << natH << " -> " << outW << "x" << outH << " (1:1 center PPD)\n"
                  << "Est GPU Saving: " << crop.pixel_savings_pct << "% fewer shaded pixels\n";
        return 0;
    }

    if (cmd == L"init-config") {
        auto cfgPath = simgoggles::GetAppDataDir() / L"simgoggles.ini";
        if (WriteDefaultConfig(cfgPath)) {
            std::wcout << L"Wrote default config: " << cfgPath.wstring() << L"\n";
            return 0;
        }
        std::cerr << "Failed to write default config.\n";
        return 1;
    }

    PrintUsage();
    return 1;
}
