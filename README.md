# OpenXR-SimGoggles

A minimal, auditable, open-source **OpenXR 1.1 API Layer** for VR sim racing providing:

1. **Asymmetric Helmet-Visor FOV Cropping ("SimGoggles")** — Trims unused top (roof/sky), bottom (floor/knees), and optional outer peripheral FOV in exact tangent space while preserving **100% inner binocular overlap** and **1:1 native center pixel density (PPD)**.
2. **Pure-OpenXR Rounded Goggles Hidden Area Mesh (`XR_KHR_visibility_mask`)** — Supplies a rounded goggles corner-occlusion mesh in exact cropped tangent space so GPUs skip corner pixel shading with zero graphics API hooks.
3. **PPD-Matched Swapchain Scaling + Headset Auto-Match** — Scales `recommendedImageRectWidth/Height` (with optional independent `scale_x`/`scale_y`) and auto-matches known headsets (`Pimax Dream Air`, `Crystal Super`, `Quest 3`, `Bigscreen Beyond`) via `xrGetSystemProperties` on launch #1.
4. **Zero-Cost World Scale & Turbo Frame Pacing** — Supports IPD-based `world_scale_pct` in `xrLocateViews`, inline (`turbo_mode=1`) or async worker-thread (`turbo_mode=2`) `xrWaitFrame` decoupling, and opt-in reversible self-process CPU scheduling boost (`cpu_boost=1`).
5. **Zero-Hook Anti-Cheat-Friendly Architecture** — Pure Khronos OpenXR 1.1 API interception only. **No D3D11/D3D12/Vulkan/DXGI linking, no shader injection, no overlays, no memory patching, no network access.**

> **中文简介**：面向 VR 模拟赛车的极简开源 OpenXR 1.1 API Layer，仅提供**非对称头盔护目镜 FOV 裁边（保持 1:1 中心像素密度与 100% 双眼内侧重叠）**与可选的 **Turbo 帧调度优化**。源码完全公开、零显卡 API 拦截、零内存读写、零着色器注入，支持按进程白名单启用（未启用游戏零开销直通）。

---

## Why Minimal & Auditable?

Modern VR sim racers often run titles protected by kernel anti-cheat systems (such as Easy Anti-Cheat). Large monolithic overlays that hook D3D11/D3D12 swapchains, inject custom shaders, or spawn HID/telemetry threads create unnecessary security surface and maintenance burden.

**OpenXR-SimGoggles** intentionally keeps the entire OpenXR layer under ~350 lines of standard C++20:

| Component | Behavior |
| :--- | :--- |
| Graphics API links (`d3d11`, `d3d12`, `dxgi`, `vulkan`) | **None** |
| Shaders / Overlays / Memory Hooks | **None** |
| Intercepted OpenXR Calls | `xrGetSystemProperties`, `xrEnumerateViewConfigurationViews`, `xrCreateSession`, `xrDestroySession`, `xrGetVisibilityMaskKHR`, `xrWaitFrame`, `xrBeginFrame`, `xrLocateViews`, `xrEndFrame`, `xrDestroyInstance` |
| Unconfigured Applications | Immediate **zero-hook passthrough** in `xrGetInstanceProcAddr` |
| Anti-Cheat Self-Guard | Automatically falls back to passthrough on EAC-protected sims if the DLL is not signed with a trusted Authenticode certificate |

See [SECURITY.md](SECURITY.md) for the complete transparency specification.

---

## Quick Start (Build from Source)

### Requirements
- Windows 10/11 x64
- Visual Studio 2022 Build Tools (MSVC x64 C++20) or CMake 3.20+
- Windows 10/11 SDK (`signtool.exe` if signing releases)

### Build & Run Self-Tests
```bat
build.bat
build\test_goggles.exe build\OpenXR-SimGoggles.dll
```

Or with CMake:
```bat
cmake -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Preview FOV Crop & PPD Math
```bat
build\SimGoggles-CLI.exe preview 92 100 78 82 3840 3552
```

---

## Configuration (`%LOCALAPPDATA%\OpenXR-SimGoggles\simgoggles.ini`)

Run `build\SimGoggles-CLI.exe init-config` or copy [`config/simgoggles.ini.example`](config/simgoggles.ini.example).

```ini
[default]
enabled = 0

[iRacingSim64DX11.exe]
enabled = 1
crop_enabled = 1
crop_mode = percent
fov_outer_pct = 92
fov_inner_pct = 100
fov_up_pct = 78
fov_down_pct = 82
scale_resolution = 1
resolution_scale = 1.00
turbo_mode = 1
require_signed_for_eac = 1
```

- **Hot-reload while driving** (checked every 60 frames): `crop_enabled`, `fov_*_pct`, `fov_*_deg`, `turbo_mode`.
- **Requires VR session restart**: `enabled`, `scale_resolution`, `resolution_scale`.
- **Emergency kill-switch**: Set environment variable `DISABLE_OPENXR_SIMGOGGLES=1` or run `scripts\uninstall_layer.ps1`.

---

## Code Signing & Installation

To sign compiled binaries with a **Certum Open Source Code Signing (SimplySign)** certificate and RFC 3161 timestamp:

```powershell
.\scripts\sign_certum.ps1
```

Then install and register as an OpenXR 1.1 Implicit API Layer (Administrator PowerShell):

```powershell
.\scripts\install_layer.ps1
```

Uninstall cleanly at any time:

```powershell
.\scripts\uninstall_layer.ps1 -RemoveFiles
```

---

## Author & Maintainer

- **Huang Xi** ([@himalayabread](https://github.com/himalayabread))

---

## License & Third-Party Notices

- Project source code: [MIT License](LICENSE) — Copyright (c) 2026 Huang Xi.
- Khronos OpenXR 1.1 headers in `third_party/openxr/`: Apache License 2.0 (Copyright The Khronos Group Inc.).
