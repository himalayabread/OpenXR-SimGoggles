#pragma once

#include <openxr/openxr.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace simgoggles {

constexpr float kPi = 3.14159265358979323846f;

inline float DegToRad(float deg) { return deg * (kPi / 180.0f); }
inline float RadToDeg(float rad) { return rad * (180.0f / kPi); }

enum class CropMode : int {
    Percent = 0, // Tangent-space percentage crop (headset-agnostic, exact PPD)
    Degrees = 1  // Explicit per-side degree clamp
};

struct GogglesProfile {
    bool enabled = false;
    bool crop_enabled = true;
    CropMode crop_mode = CropMode::Percent;

    // Tangent-space percentage crop (30..100). Inner defaults to 100 to preserve full binocular overlap.
    float fov_outer_pct = 92.0f;
    float fov_inner_pct = 100.0f;
    float fov_up_pct    = 78.0f;
    float fov_down_pct  = 82.0f;

    // Optional absolute degree clamp when crop_mode == Degrees
    float fov_outer_deg = 50.0f;
    float fov_inner_deg = 48.0f;
    float fov_up_deg    = 36.0f;
    float fov_down_deg  = 38.0f;

    // Scale recommended swapchain resolution proportionally to cropped tangent span (preserves 1:1 center PPD)
    bool  scale_resolution = true;
    float resolution_scale = 1.0f; // Extra multiplier (0.50..1.50), default 1.00 = exact native center PPD

    // Turbo frame pacing: decouple xrWaitFrame stall from CPU simulation/submission
    bool  turbo_mode = false;

    // Safety guard: refuse to hook EAC-protected sims unless DLL has a valid Authenticode signature
    bool  require_signed_for_eac = true;

    // Write lightweight session summary log to %LOCALAPPDATA%\OpenXR-SimGoggles\last_session.log
    bool  session_log = true;
};

struct FovCropResult {
    XrFovf native_fov{};
    XrFovf cropped_fov{};
    float  native_h_deg = 0.0f;
    float  native_v_deg = 0.0f;
    float  cropped_h_deg = 0.0f;
    float  cropped_v_deg = 0.0f;
    float  width_ratio = 1.0f;
    float  height_ratio = 1.0f;
    float  pixel_savings_pct = 0.0f;
};

inline FovCropResult ComputeFovCrop(const XrFovf& nativeFov, uint32_t eyeIndex, const GogglesProfile& cfg) {
    FovCropResult out{};
    out.native_fov = nativeFov;
    out.cropped_fov = nativeFov;
    out.native_h_deg = RadToDeg(nativeFov.angleRight - nativeFov.angleLeft);
    out.native_v_deg = RadToDeg(nativeFov.angleUp - nativeFov.angleDown);
    out.cropped_h_deg = out.native_h_deg;
    out.cropped_v_deg = out.native_v_deg;

    if (!cfg.crop_enabled) {
        return out;
    }

    // Validate native FOV sanity before transforming
    if (nativeFov.angleRight <= nativeFov.angleLeft + 0.05f ||
        nativeFov.angleUp <= nativeFov.angleDown + 0.05f) {
        return out;
    }

    XrFovf c = nativeFov;
    const float natTanL = std::tan(nativeFov.angleLeft);
    const float natTanR = std::tan(nativeFov.angleRight);
    const float natTanU = std::tan(nativeFov.angleUp);
    const float natTanD = std::tan(nativeFov.angleDown);

    if (cfg.crop_mode == CropMode::Percent) {
        const float outerScale = std::clamp(cfg.fov_outer_pct, 40.0f, 100.0f) * 0.01f;
        const float innerScale = std::clamp(cfg.fov_inner_pct, 50.0f, 100.0f) * 0.01f;
        const float upScale    = std::clamp(cfg.fov_up_pct,    35.0f, 100.0f) * 0.01f;
        const float downScale  = std::clamp(cfg.fov_down_pct,  35.0f, 100.0f) * 0.01f;

        c.angleUp   = std::atan(natTanU * upScale);
        c.angleDown = std::atan(natTanD * downScale);

        if (eyeIndex == 0) {
            // Left eye: angleLeft is temporal (outer), angleRight is nasal (inner)
            c.angleLeft  = std::atan(natTanL * outerScale);
            c.angleRight = std::atan(natTanR * innerScale);
        } else {
            // Right eye: angleLeft is nasal (inner), angleRight is temporal (outer)
            c.angleLeft  = std::atan(natTanL * innerScale);
            c.angleRight = std::atan(natTanR * outerScale);
        }
    } else {
        const float upRad    = DegToRad(std::clamp(cfg.fov_up_deg,    15.0f, 70.0f));
        const float downRad  = DegToRad(std::clamp(cfg.fov_down_deg,  15.0f, 70.0f));
        const float outerRad = DegToRad(std::clamp(cfg.fov_outer_deg, 25.0f, 80.0f));
        const float innerRad = DegToRad(std::clamp(cfg.fov_inner_deg, 20.0f, 70.0f));

        c.angleUp   = std::min(nativeFov.angleUp, upRad);
        c.angleDown = std::max(nativeFov.angleDown, -downRad);

        if (eyeIndex == 0) {
            c.angleLeft  = std::max(nativeFov.angleLeft, -outerRad);
            c.angleRight = std::min(nativeFov.angleRight, innerRad);
        } else {
            c.angleLeft  = std::max(nativeFov.angleLeft, -innerRad);
            c.angleRight = std::min(nativeFov.angleRight, outerRad);
        }
    }

    // Never expand beyond native headset FOV and guard against inverted bounds
    c.angleLeft  = std::max(c.angleLeft,  nativeFov.angleLeft);
    c.angleRight = std::min(c.angleRight, nativeFov.angleRight);
    c.angleUp    = std::min(c.angleUp,    nativeFov.angleUp);
    c.angleDown  = std::max(c.angleDown,  nativeFov.angleDown);

    if (c.angleRight <= c.angleLeft + 0.10f) {
        c.angleLeft  = nativeFov.angleLeft;
        c.angleRight = nativeFov.angleRight;
    }
    if (c.angleUp <= c.angleDown + 0.10f) {
        c.angleUp   = nativeFov.angleUp;
        c.angleDown = nativeFov.angleDown;
    }

    const float natTanW = natTanR - natTanL;
    const float natTanH = natTanU - natTanD;
    const float crpTanW = std::tan(c.angleRight) - std::tan(c.angleLeft);
    const float crpTanH = std::tan(c.angleUp)    - std::tan(c.angleDown);

    out.cropped_fov   = c;
    out.cropped_h_deg = RadToDeg(c.angleRight - c.angleLeft);
    out.cropped_v_deg = RadToDeg(c.angleUp    - c.angleDown);
    out.width_ratio   = (natTanW > 1e-4f) ? std::clamp(crpTanW / natTanW, 0.35f, 1.0f) : 1.0f;
    out.height_ratio  = (natTanH > 1e-4f) ? std::clamp(crpTanH / natTanH, 0.35f, 1.0f) : 1.0f;
    out.pixel_savings_pct = std::clamp((1.0f - out.width_ratio * out.height_ratio) * 100.0f, 0.0f, 75.0f);
    return out;
}

inline void ComputePpdMatchedSwapchainDims(
    uint32_t nativeW,
    uint32_t nativeH,
    const FovCropResult& crop,
    const GogglesProfile& cfg,
    uint32_t maxW,
    uint32_t maxH,
    uint32_t& outW,
    uint32_t& outH) {
    const float extraScale = std::clamp(cfg.resolution_scale, 0.50f, 1.50f);
    const float scaleW = (cfg.scale_resolution ? crop.width_ratio  : 1.0f) * extraScale;
    const float scaleH = (cfg.scale_resolution ? crop.height_ratio : 1.0f) * extraScale;

    auto align16 = [](double v) -> uint32_t {
        uint32_t rounded = static_cast<uint32_t>(std::llround(v / 16.0)) * 16u;
        return std::max(rounded, 256u);
    };

    uint32_t w = align16(static_cast<double>(nativeW) * static_cast<double>(scaleW));
    uint32_t h = align16(static_cast<double>(nativeH) * static_cast<double>(scaleH));

    const uint32_t capW = (maxW >= 256u) ? maxW : 8192u;
    const uint32_t capH = (maxH >= 256u) ? maxH : 8192u;

    outW = std::clamp(w, 256u, capW);
    outH = std::clamp(h, 256u, capH);
}

} // namespace simgoggles
