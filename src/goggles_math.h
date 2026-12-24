#pragma once

#include <openxr/openxr.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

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
    bool  scale_resolution   = true;
    float resolution_scale   = 1.0f; // Uniform multiplier (0.50..1.50), default 1.00 = exact native center PPD
    float resolution_scale_x = 1.0f; // Optional independent horizontal multiplier (0.50..1.50)
    float resolution_scale_y = 1.0f; // Optional independent vertical multiplier (0.50..1.50)

    // Zero-cost IPD / World Scale override in xrLocateViews (70..130%, 100 = native 1:1 no-op)
    float world_scale_pct    = 100.0f;

    // Pure-OpenXR XR_KHR_visibility_mask rounded goggles Hidden Area Mesh (zero graphics hooks!)
    bool     goggles_ham_enabled = true;
    float    ham_corner_radius   = 0.28f; // Corner radius fraction of half-extent (0.05..0.45)
    uint32_t ham_segments        = 8u;    // Arc subdivisions per rounded corner (4..24)

    // Turbo frame pacing: 0=off, 1=inline deferred xrWaitFrame, 2=async worker-thread xrWaitFrame
    int   turbo_mode = 0;

    // Opt-in self-process OS scheduling boost (HIGH_PRIORITY_CLASS + 0.5ms timer + MMCSS Games; restored on exit)
    bool  cpu_boost = false;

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
    const float extraX = std::clamp(cfg.resolution_scale_x, 0.50f, 1.50f);
    const float extraY = std::clamp(cfg.resolution_scale_y, 0.50f, 1.50f);
    const float scaleW = (cfg.scale_resolution ? crop.width_ratio  : 1.0f) * extraX;
    const float scaleH = (cfg.scale_resolution ? crop.height_ratio : 1.0f) * extraY;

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

// Known HMD native left-eye OpenXR FOV profiles for exact 1:1 PPD scaling on very first launch
inline bool MatchHeadsetNativeLeftFov(const std::string& systemNameLower, XrFovf& outLeftFov) {
    if (systemNameLower.find("dream air") != std::string::npos) {
        outLeftFov = XrFovf{ -0.9613f, 0.7948f, 0.7775f, -0.7775f };
        return true;
    }
    if (systemNameLower.find("crystal super") != std::string::npos) {
        outLeftFov = XrFovf{ -1.0821f, 0.8727f, 0.8727f, -0.8727f };
        return true;
    }
    if (systemNameLower.find("quest 3") != std::string::npos) {
        outLeftFov = XrFovf{ -0.9425f, 0.7854f, 0.8378f, -0.8727f };
        return true;
    }
    if (systemNameLower.find("beyond") != std::string::npos) {
        outLeftFov = XrFovf{ -0.8901f, 0.7854f, 0.8029f, -0.8029f };
        return true;
    }
    return false;
}

// Zero-cost IPD / World Scale transform in xrLocateViews (100% = native no-op; >100% makes cockpit feel larger)
inline void ApplyWorldScale(XrView* views, uint32_t count, float worldScalePct) {
    if (!views || count < 2u || std::fabs(worldScalePct - 100.0f) < 0.05f) return;
    const float clamped = std::clamp(worldScalePct, 70.0f, 130.0f);
    const float ipdFactor = 100.0f / clamped;

    const XrVector3f& p0 = views[0].pose.position;
    const XrVector3f& p1 = views[1].pose.position;
    const float mx = 0.5f * (p0.x + p1.x);
    const float my = 0.5f * (p0.y + p1.y);
    const float mz = 0.5f * (p0.z + p1.z);

    views[0].pose.position.x = mx + (p0.x - mx) * ipdFactor;
    views[0].pose.position.y = my + (p0.y - my) * ipdFactor;
    views[0].pose.position.z = mz + (p0.z - mz) * ipdFactor;

    views[1].pose.position.x = mx + (p1.x - mx) * ipdFactor;
    views[1].pose.position.y = my + (p1.y - my) * ipdFactor;
    views[1].pose.position.z = mz + (p1.z - mz) * ipdFactor;
}

// Pure-OpenXR XR_KHR_visibility_mask rounded goggles mesh in exact tangent plane (z = -1)
// All triangles use strict counter-clockwise (CCW) winding with positive signed area.
inline bool BuildGogglesVisibilityMask(
    const XrFovf& croppedFov,
    XrVisibilityMaskTypeKHR maskType,
    float cornerRadiusFrac,
    uint32_t segmentsPerCorner,
    std::vector<XrVector2f>& outVertices,
    std::vector<uint32_t>& outIndices) {
    outVertices.clear();
    outIndices.clear();

    if (croppedFov.angleRight <= croppedFov.angleLeft + 0.05f ||
        croppedFov.angleUp    <= croppedFov.angleDown + 0.05f) {
        return false;
    }

    const float xMin = std::tan(croppedFov.angleLeft);
    const float xMax = std::tan(croppedFov.angleRight);
    const float yMin = std::tan(croppedFov.angleDown);
    const float yMax = std::tan(croppedFov.angleUp);

    const float frac = std::clamp(cornerRadiusFrac, 0.05f, 0.45f);
    const uint32_t segs = std::clamp(segmentsPerCorner, 4u, 24u);
    const float rx = (xMax - xMin) * 0.5f * frac;
    const float ry = (yMax - yMin) * 0.5f * frac;

    struct CornerSpec {
        float outerX, outerY;
        float centerX, centerY;
        float startAngle, endAngle;
    };
    const CornerSpec corners[4] = {
        { xMax, yMax, xMax - rx, yMax - ry, 0.0f,           0.5f * kPi }, // Top-Right
        { xMin, yMax, xMin + rx, yMax - ry, 0.5f * kPi,     kPi        }, // Top-Left
        { xMin, yMin, xMin + rx, yMin + ry, kPi,            1.5f * kPi }, // Bottom-Left
        { xMax, yMin, xMax - rx, yMin + ry, 1.5f * kPi,     2.0f * kPi }  // Bottom-Right
    };

    if (maskType == XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR) {
        outVertices.reserve(4u * (segs + 2u));
        outIndices.reserve(4u * segs * 3u);
        for (int c = 0; c < 4; ++c) {
            const uint32_t base = static_cast<uint32_t>(outVertices.size());
            outVertices.push_back(XrVector2f{ corners[c].outerX, corners[c].outerY });
            for (uint32_t s = 0; s <= segs; ++s) {
                const float t = static_cast<float>(s) / static_cast<float>(segs);
                const float a = corners[c].startAngle + t * (corners[c].endAngle - corners[c].startAngle);
                outVertices.push_back(XrVector2f{
                    corners[c].centerX + rx * std::cos(a),
                    corners[c].centerY + ry * std::sin(a)
                });
            }
            for (uint32_t s = 0; s < segs; ++s) {
                // CCW winding: (outerCorner, arc[s+1], arc[s]) has strictly positive 2D cross product!
                outIndices.push_back(base);
                outIndices.push_back(base + 2u + s);
                outIndices.push_back(base + 1u + s);
            }
        }
        return true;
    }

    // Build CCW rounded-rectangle perimeter for VISIBLE_TRIANGLE_MESH_KHR and LINE_LOOP_KHR
    std::vector<XrVector2f> perim;
    perim.reserve(4u * (segs + 1u));
    for (int c = 0; c < 4; ++c) {
        for (uint32_t s = 0; s <= segs; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(segs);
            const float a = corners[c].startAngle + t * (corners[c].endAngle - corners[c].startAngle);
            perim.push_back(XrVector2f{
                corners[c].centerX + rx * std::cos(a),
                corners[c].centerY + ry * std::sin(a)
            });
        }
    }

    if (maskType == XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR) {
        const uint32_t m = static_cast<uint32_t>(perim.size());
        outVertices.reserve(m + 1u);
        outVertices.push_back(XrVector2f{ 0.5f * (xMin + xMax), 0.5f * (yMin + yMax) });
        outVertices.insert(outVertices.end(), perim.begin(), perim.end());
        outIndices.reserve(m * 3u);
        for (uint32_t i = 0; i < m; ++i) {
            outIndices.push_back(0u);
            outIndices.push_back(1u + i);
            outIndices.push_back(1u + ((i + 1u) % m));
        }
        return true;
    }

    if (maskType == XR_VISIBILITY_MASK_TYPE_LINE_LOOP_KHR) {
        const uint32_t m = static_cast<uint32_t>(perim.size());
        outVertices = std::move(perim);
        outIndices.reserve(m);
        for (uint32_t i = 0; i < m; ++i) {
            outIndices.push_back(i);
        }
        return true;
    }

    return false;
}

inline float EstimateHamCornerSavingsPct(float cornerRadiusFrac) {
    const float f = std::clamp(cornerRadiusFrac, 0.05f, 0.45f);
    return (1.0f - 0.25f * kPi) * f * f * 100.0f;
}

} // namespace simgoggles
