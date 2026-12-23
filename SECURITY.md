# Security & Anti-Cheat Transparency

`OpenXR-SimGoggles` is designed from the ground up to be transparent, auditable, and strictly compliant with fair-play expectations in competitive sim racing.

## Scope of Interception

The compiled DLL (`OpenXR-SimGoggles.dll`) exports **only** the standard Khronos loader entrypoint:

- `xrNegotiateLoaderApiLayerInterface`

When explicitly enabled for a target simulator via `simgoggles.ini`, the layer intercepts **only** these standard OpenXR 1.1 functions:

1. `xrEnumerateViewConfigurationViews` — scales recommended swapchain dimensions proportionally to the cropped FOV tangent span.
2. `xrCreateSession` / `xrDestroySession` — initializes and clears per-session frame pacing state.
3. `xrWaitFrame` / `xrBeginFrame` / `xrEndFrame` — optionally defers runtime `xrWaitFrame` until `xrEndFrame` (Turbo pacing) while preserving strict 1:1 runtime call ordering.
4. `xrLocateViews` — narrows per-eye `XrFovf` bounds (never expands beyond native headset FOV).
5. `xrDestroyInstance` — cleans up layer state.

## What This Project Does NOT Do

- Does **not** link against `d3d11.dll`, `d3d12.dll`, `dxgi.dll`, `opengl32.dll`, or `vulkan-1.dll`.
- Does **not** read, modify, or capture swapchain textures or framebuffers.
- Does **not** inject shaders, overlays, HUDs, or input hooks.
- Does **not** read or write game process memory, game telemetry, or game files.
- Does **not** perform any network communication.

## Anti-Cheat Safety Guard

Before hooking any session in known anti-cheat-protected simulators (`iRacingSim64DX11.exe`, `Le Mans Ultimate.exe`, etc.), the layer runs `WinVerifyTrust` on its own DLL. If `require_signed_for_eac = 1` (default) and the binary does not carry a valid Authenticode signature from a Windows-trusted Certificate Authority, it automatically enters zero-hook passthrough mode.

## Reporting Issues

Please open a public GitHub issue on this repository for bug reports or security concerns.
