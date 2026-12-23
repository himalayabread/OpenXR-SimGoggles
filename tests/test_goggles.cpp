// Unit + Dynamic OpenXR Loader Negotiation + Mock Runtime Integration Tests for OpenXR-SimGoggles

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include "../src/goggles_config.h"
#include "../src/goggles_math.h"
#include "../src/goggles_security.h"

#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;

#define EXPECT_TRUE(cond, msg) do { \
    if (!(cond)) { \
        std::cerr << "[FAIL] " << (msg) << " (line " << __LINE__ << ")\n"; \
        ++g_failures; \
    } else { \
        std::cout << "[PASS] " << (msg) << "\n"; \
    } \
} while (0)

// ============================================================================
// Mock OpenXR Runtime (validates real DLL negotiation, FOV crop & Turbo loop!)
// ============================================================================

struct MockRuntime {
    int wait_calls = 0;
    int begin_calls = 0;
    int end_calls = 0;
    int locate_calls = 0;
    int enum_views_calls = 0;
    bool in_frame = false;
    bool waited_frame = false;
    XrTime sim_time = 1000000000LL; // 1.0s
    XrDuration period = 11111111LL; // 90Hz
    XrTime last_end_display_time = 0;
    XrFovf native_left{ -0.9425f, 0.8378f, 0.7854f, -0.8378f };
    XrFovf native_right{ -0.8378f, 0.9425f, 0.7854f, -0.8378f };
};

MockRuntime g_mock;

XrResult XRAPI_CALL Mock_xrDestroyInstance(XrInstance) { return XR_SUCCESS; }

XrResult XRAPI_CALL Mock_xrEnumerateViewConfigurationViews(
    XrInstance, XrSystemId, XrViewConfigurationType, uint32_t cap, uint32_t* outCount, XrViewConfigurationView* views) {
    ++g_mock.enum_views_calls;
    if (outCount) *outCount = 2;
    if (views && cap >= 2) {
        for (int i = 0; i < 2; ++i) {
            views[i].recommendedImageRectWidth  = 3840;
            views[i].recommendedImageRectHeight = 3552;
            views[i].maxImageRectWidth          = 8192;
            views[i].maxImageRectHeight         = 8192;
        }
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrCreateSession(XrInstance, const XrSessionCreateInfo*, XrSession* session) {
    *session = reinterpret_cast<XrSession>(0x1234ULL);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrDestroySession(XrSession) { return XR_SUCCESS; }

XrResult XRAPI_CALL Mock_xrWaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* frameState) {
    ++g_mock.wait_calls;
    g_mock.waited_frame = true;
    g_mock.sim_time += g_mock.period;
    if (frameState) {
        frameState->predictedDisplayTime = g_mock.sim_time;
        frameState->predictedDisplayPeriod = g_mock.period;
        frameState->shouldRender = XR_TRUE;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrBeginFrame(XrSession, const XrFrameBeginInfo*) {
    ++g_mock.begin_calls;
    if (!g_mock.waited_frame || g_mock.in_frame) return XR_ERROR_CALL_ORDER_INVALID;
    g_mock.waited_frame = false;
    g_mock.in_frame = true;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrLocateViews(
    XrSession, const XrViewLocateInfo*, XrViewState* state, uint32_t cap, uint32_t* outCount, XrView* views) {
    ++g_mock.locate_calls;
    if (state) state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (outCount) *outCount = 2;
    if (views && cap >= 2) {
        views[0].fov = g_mock.native_left;
        views[1].fov = g_mock.native_right;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrEndFrame(XrSession, const XrFrameEndInfo* endInfo) {
    ++g_mock.end_calls;
    if (!g_mock.in_frame) return XR_ERROR_CALL_ORDER_INVALID;
    g_mock.in_frame = false;
    if (endInfo) g_mock.last_end_display_time = endInfo->displayTime;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrGetInstanceProcAddr(XrInstance, const char* name, PFN_xrVoidFunction* fn) {
    if (std::strcmp(name, "xrDestroyInstance") == 0)                 { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrDestroyInstance); return XR_SUCCESS; }
    if (std::strcmp(name, "xrEnumerateViewConfigurationViews") == 0) { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrEnumerateViewConfigurationViews); return XR_SUCCESS; }
    if (std::strcmp(name, "xrCreateSession") == 0)                   { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrCreateSession); return XR_SUCCESS; }
    if (std::strcmp(name, "xrDestroySession") == 0)                  { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrDestroySession); return XR_SUCCESS; }
    if (std::strcmp(name, "xrWaitFrame") == 0)                       { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrWaitFrame); return XR_SUCCESS; }
    if (std::strcmp(name, "xrBeginFrame") == 0)                      { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrBeginFrame); return XR_SUCCESS; }
    if (std::strcmp(name, "xrLocateViews") == 0)                     { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrLocateViews); return XR_SUCCESS; }
    if (std::strcmp(name, "xrEndFrame") == 0)                        { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrEndFrame); return XR_SUCCESS; }
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

XrResult XRAPI_CALL Mock_xrCreateApiLayerInstance(
    const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* instance) {
    *instance = reinterpret_cast<XrInstance>(0xABCDULL);
    return XR_SUCCESS;
}

void TestFovMath() {
    simgoggles::GogglesProfile cfg{};
    cfg.enabled = true;
    cfg.crop_enabled = true;
    cfg.crop_mode = simgoggles::CropMode::Percent;
    cfg.fov_outer_pct = 90.0f;
    cfg.fov_inner_pct = 100.0f;
    cfg.fov_up_pct    = 78.0f;
    cfg.fov_down_pct  = 82.0f;

    XrFovf leftEye{ -0.9425f, 0.8378f, 0.7854f, -0.8378f };
    XrFovf rightEye{ -0.8378f, 0.9425f, 0.7854f, -0.8378f };

    auto cL = simgoggles::ComputeFovCrop(leftEye, 0, cfg);
    auto cR = simgoggles::ComputeFovCrop(rightEye, 1, cfg);

    // Left eye preserves nasal (angleRight) and crops temporal (angleLeft)
    EXPECT_TRUE(std::fabs(cL.cropped_fov.angleRight - leftEye.angleRight) < 1e-4f, "Left eye inner FOV 100% preserved");
    EXPECT_TRUE(cL.cropped_fov.angleLeft > leftEye.angleLeft + 0.02f, "Left eye outer FOV cropped inward");
    // Right eye preserves nasal (angleLeft) and crops temporal (angleRight)
    EXPECT_TRUE(std::fabs(cR.cropped_fov.angleLeft - rightEye.angleLeft) < 1e-4f, "Right eye inner FOV 100% preserved");
    EXPECT_TRUE(cR.cropped_fov.angleRight < rightEye.angleRight - 0.02f, "Right eye outer FOV cropped inward");
    // Symmetry between left & right eyes
    EXPECT_TRUE(std::fabs(cL.width_ratio - cR.width_ratio) < 1e-4f, "Left/Right tangent width ratio symmetric");
    EXPECT_TRUE(cL.pixel_savings_pct > 20.0f && cL.pixel_savings_pct < 30.0f, "Est GPU pixel savings realistic (20%-30%)");

    // Verify 1:1 PPD preservation
    uint32_t outW = 0, outH = 0;
    simgoggles::ComputePpdMatchedSwapchainDims(3840, 3552, cL, cfg, 8192, 8192, outW, outH);
    const double natTanW = std::tan(leftEye.angleRight) - std::tan(leftEye.angleLeft);
    const double crpTanW = std::tan(cL.cropped_fov.angleRight) - std::tan(cL.cropped_fov.angleLeft);
    const double natPxPerTan = 3840.0 / natTanW;
    const double crpPxPerTan = static_cast<double>(outW) / crpTanW;
    const double ppdDriftPct = std::fabs(crpPxPerTan - natPxPerTan) / natPxPerTan * 100.0;
    EXPECT_TRUE((outW % 16 == 0) && (outH % 16 == 0), "Swapchain dims aligned to 16px");
    EXPECT_TRUE(ppdDriftPct < 0.6, "Center PPD preserved within <0.6% (1:1 sharpness)");
}

void TestEacDetection() {
    EXPECT_TRUE(simgoggles::IsAntiCheatProtectedSim("iracingsim64dx11.exe"), "Detects iRacing DX11 as EAC-protected");
    EXPECT_TRUE(simgoggles::IsAntiCheatProtectedSim("le mans ultimate.exe"), "Detects LMU as EAC-protected");
    EXPECT_TRUE(!simgoggles::IsAntiCheatProtectedSim("ams2avx.exe"), "AMS2 is not flagged as EAC-protected");
    EXPECT_TRUE(!simgoggles::IsAntiCheatProtectedSim("test_goggles.exe"), "Test harness is not flagged as EAC-protected");
}

void TestLiveDllHandshakeAndTurbo(const std::wstring& dllPath) {
    // Write isolated temp config activating test_goggles.exe with crop + turbo
    auto tmpIni = std::filesystem::temp_directory_path() / L"simgoggles_unit_test.ini";
    {
        std::ofstream f(tmpIni, std::ios::out | std::ios::trunc);
        f << "[default]\n"
          << "enabled = 0\n"
          << "session_log = 0\n\n"
          << "[test_goggles.exe]\n"
          << "enabled = 1\n"
          << "crop_enabled = 1\n"
          << "crop_mode = percent\n"
          << "fov_outer_pct = 90\n"
          << "fov_inner_pct = 100\n"
          << "fov_up_pct = 78\n"
          << "fov_down_pct = 82\n"
          << "scale_resolution = 1\n"
          << "resolution_scale = 1.0\n"
          << "turbo_mode = 1\n"
          << "session_log = 0\n";
    }
    SetEnvironmentVariableW(L"SIMGOGGLES_CONFIG_PATH", tmpIni.c_str());

    HMODULE hDll = LoadLibraryW(dllPath.c_str());
    EXPECT_TRUE(hDll != nullptr, "Loaded compiled OpenXR-SimGoggles.dll dynamically");
    if (!hDll) return;

    auto pNegotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(
        GetProcAddress(hDll, "xrNegotiateLoaderApiLayerInterface"));
    EXPECT_TRUE(pNegotiate != nullptr, "Exported xrNegotiateLoaderApiLayerInterface found");
    if (!pNegotiate) { FreeLibrary(hDll); return; }

    XrNegotiateLoaderInfo loaderInfo{};
    loaderInfo.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    loaderInfo.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    loaderInfo.structSize = sizeof(XrNegotiateLoaderInfo);
    loaderInfo.minInterfaceVersion = 1;
    loaderInfo.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loaderInfo.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loaderInfo.maxApiVersion = XR_MAKE_VERSION(1, 1, 0);

    XrNegotiateApiLayerRequest req{};
    req.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
    req.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
    req.structSize = sizeof(XrNegotiateApiLayerRequest);

    XrResult nr = pNegotiate(&loaderInfo, "XR_APILAYER_SIMGOGGLES_core", &req);
    EXPECT_TRUE(XR_SUCCEEDED(nr) && req.createApiLayerInstance && req.getInstanceProcAddr, "OpenXR 1.1 loader negotiation succeeded");

    XrApiLayerNextInfo nextInfo{};
    nextInfo.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
    nextInfo.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
    nextInfo.structSize = sizeof(XrApiLayerNextInfo);
    nextInfo.nextGetInstanceProcAddr = Mock_xrGetInstanceProcAddr;
    nextInfo.nextCreateApiLayerInstance = Mock_xrCreateApiLayerInstance;

    XrApiLayerCreateInfo layerCreateInfo{};
    layerCreateInfo.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
    layerCreateInfo.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
    layerCreateInfo.structSize = sizeof(XrApiLayerCreateInfo);
    layerCreateInfo.nextInfo = &nextInfo;

    XrInstanceCreateInfo ici{ XR_TYPE_INSTANCE_CREATE_INFO };
    XrInstance inst = XR_NULL_HANDLE;
    EXPECT_TRUE(XR_SUCCEEDED(req.createApiLayerInstance(&ici, &layerCreateInfo, &inst)), "Created API layer instance via mock runtime");

    PFN_xrEnumerateViewConfigurationViews pEnumViews = nullptr;
    PFN_xrCreateSession pCreateSess = nullptr;
    PFN_xrDestroySession pDestroySess = nullptr;
    PFN_xrWaitFrame pWaitFrame = nullptr;
    PFN_xrBeginFrame pBeginFrame = nullptr;
    PFN_xrLocateViews pLocateViews = nullptr;
    PFN_xrEndFrame pEndFrame = nullptr;
    PFN_xrDestroyInstance pDestroyInst = nullptr;

    req.getInstanceProcAddr(inst, "xrEnumerateViewConfigurationViews", reinterpret_cast<PFN_xrVoidFunction*>(&pEnumViews));
    req.getInstanceProcAddr(inst, "xrCreateSession", reinterpret_cast<PFN_xrVoidFunction*>(&pCreateSess));
    req.getInstanceProcAddr(inst, "xrDestroySession", reinterpret_cast<PFN_xrVoidFunction*>(&pDestroySess));
    req.getInstanceProcAddr(inst, "xrWaitFrame", reinterpret_cast<PFN_xrVoidFunction*>(&pWaitFrame));
    req.getInstanceProcAddr(inst, "xrBeginFrame", reinterpret_cast<PFN_xrVoidFunction*>(&pBeginFrame));
    req.getInstanceProcAddr(inst, "xrLocateViews", reinterpret_cast<PFN_xrVoidFunction*>(&pLocateViews));
    req.getInstanceProcAddr(inst, "xrEndFrame", reinterpret_cast<PFN_xrVoidFunction*>(&pEndFrame));
    req.getInstanceProcAddr(inst, "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&pDestroyInst));

    XrViewConfigurationView cfgViews[2]{ {XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW} };
    uint32_t vc = 0;
    EXPECT_TRUE(XR_SUCCEEDED(pEnumViews(inst, 1, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &vc, cfgViews)), "xrEnumerateViewConfigurationViews succeeded");
    EXPECT_TRUE(cfgViews[0].recommendedImageRectWidth < 3840 && cfgViews[0].recommendedImageRectHeight < 3552,
                "Recommended swapchain scaled down cleanly for FOV crop");

    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
    XrSession sess = XR_NULL_HANDLE;
    EXPECT_TRUE(XR_SUCCEEDED(pCreateSess(inst, &sci, &sess)), "xrCreateSession succeeded");

    // Simulate 5 frames: Frame 0 syncs with runtime, Frames 1..4 run full Turbo Mode!
    g_mock = MockRuntime{};
    for (int f = 0; f < 5; ++f) {
        XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
        XrFrameState fs{ XR_TYPE_FRAME_STATE };
        EXPECT_TRUE(XR_SUCCEEDED(pWaitFrame(sess, &wi, &fs)), f == 0 ? "Frame 0 sync waitFrame ok" : "Turbo frame waitFrame ok");
        if (f >= 1) {
            // In Turbo mode, wait_calls must NOT have incremented yet during xrWaitFrame!
            EXPECT_TRUE(g_mock.wait_calls == f, "Turbo deferred runtime xrWaitFrame until xrEndFrame");
        }

        XrFrameBeginInfo bi{ XR_TYPE_FRAME_BEGIN_INFO };
        EXPECT_TRUE(XR_SUCCEEDED(pBeginFrame(sess, &bi)), "xrBeginFrame ok");

        XrViewLocateInfo li{ XR_TYPE_VIEW_LOCATE_INFO };
        li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        li.displayTime = fs.predictedDisplayTime;
        XrViewState vs{ XR_TYPE_VIEW_STATE };
        XrView views[2]{ {XR_TYPE_VIEW}, {XR_TYPE_VIEW} };
        uint32_t outV = 0;
        EXPECT_TRUE(XR_SUCCEEDED(pLocateViews(sess, &li, &vs, 2, &outV, views)), "xrLocateViews ok");
        if (f == 0) {
            EXPECT_TRUE(views[0].fov.angleLeft > g_mock.native_left.angleLeft + 0.02f, "Live xrLocateViews cropped left-eye outer FOV");
            EXPECT_TRUE(views[0].fov.angleUp < g_mock.native_left.angleUp - 0.05f, "Live xrLocateViews cropped top visor FOV");
        }

        XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
        ei.displayTime = fs.predictedDisplayTime;
        EXPECT_TRUE(XR_SUCCEEDED(pEndFrame(sess, &ei)), "xrEndFrame succeeded (strict runtime state machine valid)");
    }

    EXPECT_TRUE(g_mock.wait_calls == 5 && g_mock.begin_calls == 5 && g_mock.end_calls == 5,
                "All 5 frames maintained exact 1:1 OpenXR wait/begin/end runtime ordering");

    pDestroySess(sess);
    pDestroyInst(inst);
    FreeLibrary(hDll);
    std::filesystem::remove(tmpIni);
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    std::wstring dllPath = (argc >= 2) ? argv[1] : L"build\\OpenXR-SimGoggles.dll";
    std::cout << "=== Running OpenXR-SimGoggles Test Suite ===\n";
    TestFovMath();
    TestEacDetection();
    TestLiveDllHandshakeAndTurbo(dllPath);
    std::cout << "=== Result: " << (g_failures == 0 ? "ALL TESTS PASSED" : "FAILURES DETECTED") << " ===\n";
    return g_failures == 0 ? 0 : 1;
}
