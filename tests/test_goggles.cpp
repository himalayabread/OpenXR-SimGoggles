// Unit + Dynamic OpenXR Loader Negotiation + Mock Runtime Integration Tests for OpenXR-SimGoggles v1.1.0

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

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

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
// Mock OpenXR Runtime (validates v1.1.0 FOV crop, HAM, World Scale & Async Turbo!)
// ============================================================================

struct MockRuntime {
    std::atomic<int> wait_calls{ 0 };
    std::atomic<int> begin_calls{ 0 };
    std::atomic<int> end_calls{ 0 };
    std::atomic<int> locate_calls{ 0 };
    std::atomic<int> enum_views_calls{ 0 };
    std::atomic<int> sys_props_calls{ 0 };
    std::atomic<bool> in_frame{ false };
    std::atomic<bool> waited_frame{ false };
    std::atomic<XrTime> sim_time{ 1000000000LL };
    XrDuration period = 11111111LL; // 90Hz
    XrTime last_end_display_time = 0;
    XrFovf native_left{ -0.9613f, 0.7948f, 0.7775f, -0.7775f };
    XrFovf native_right{ -0.7948f, 0.9613f, 0.7775f, -0.7775f };
};

MockRuntime g_mock;

void ResetMockRuntime() {
    g_mock.wait_calls = 0;
    g_mock.begin_calls = 0;
    g_mock.end_calls = 0;
    g_mock.locate_calls = 0;
    g_mock.enum_views_calls = 0;
    g_mock.sys_props_calls = 0;
    g_mock.in_frame = false;
    g_mock.waited_frame = false;
    g_mock.sim_time = 1000000000LL;
    g_mock.last_end_display_time = 0;
}

XrResult XRAPI_CALL Mock_xrDestroyInstance(XrInstance) { return XR_SUCCESS; }

XrResult XRAPI_CALL Mock_xrGetSystemProperties(XrInstance, XrSystemId, XrSystemProperties* props) {
    ++g_mock.sys_props_calls;
    if (props) {
        strncpy_s(props->systemName, XR_MAX_SYSTEM_NAME_SIZE, "Pimax Dream Air", _TRUNCATE);
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrEnumerateViewConfigurationViews(
    XrInstance, XrSystemId, XrViewConfigurationType, uint32_t cap, uint32_t* outCount, XrViewConfigurationView* views) {
    ++g_mock.enum_views_calls;
    if (outCount) *outCount = 2;
    if (views && cap >= 2) {
        for (int i = 0; i < 2; ++i) {
            views[i].recommendedImageRectWidth  = 5190;
            views[i].recommendedImageRectHeight = 4168;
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

XrResult XRAPI_CALL Mock_xrGetVisibilityMaskKHR(
    XrSession, XrViewConfigurationType, uint32_t, XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR* mask) {
    if (mask) {
        mask->vertexCountOutput = 0;
        mask->indexCountOutput = 0;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrWaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* frameState) {
    ++g_mock.wait_calls;
    g_mock.waited_frame = true;
    const XrTime t = g_mock.sim_time.fetch_add(g_mock.period) + g_mock.period;
    if (frameState) {
        frameState->predictedDisplayTime = t;
        frameState->predictedDisplayPeriod = g_mock.period;
        frameState->shouldRender = XR_TRUE;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrBeginFrame(XrSession, const XrFrameBeginInfo*) {
    ++g_mock.begin_calls;
    if (!g_mock.waited_frame.load() || g_mock.in_frame.load()) return XR_ERROR_CALL_ORDER_INVALID;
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
        views[0].pose.position = XrVector3f{ -0.032f, 0.0f, 0.0f };
        views[1].pose.position = XrVector3f{  0.032f, 0.0f, 0.0f };
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrEndFrame(XrSession, const XrFrameEndInfo* endInfo) {
    ++g_mock.end_calls;
    if (!g_mock.in_frame.load()) return XR_ERROR_CALL_ORDER_INVALID;
    g_mock.in_frame = false;
    if (endInfo) g_mock.last_end_display_time = endInfo->displayTime;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Mock_xrGetInstanceProcAddr(XrInstance, const char* name, PFN_xrVoidFunction* fn) {
    if (std::strcmp(name, "xrDestroyInstance") == 0)                 { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrDestroyInstance); return XR_SUCCESS; }
    if (std::strcmp(name, "xrGetSystemProperties") == 0)             { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrGetSystemProperties); return XR_SUCCESS; }
    if (std::strcmp(name, "xrEnumerateViewConfigurationViews") == 0) { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrEnumerateViewConfigurationViews); return XR_SUCCESS; }
    if (std::strcmp(name, "xrCreateSession") == 0)                   { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrCreateSession); return XR_SUCCESS; }
    if (std::strcmp(name, "xrDestroySession") == 0)                  { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrDestroySession); return XR_SUCCESS; }
    if (std::strcmp(name, "xrGetVisibilityMaskKHR") == 0)            { *fn = reinterpret_cast<PFN_xrVoidFunction>(Mock_xrGetVisibilityMaskKHR); return XR_SUCCESS; }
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

void TestFovWorldScaleAndHamMath() {
    simgoggles::GogglesProfile cfg{};
    cfg.enabled = true;
    cfg.crop_enabled = true;
    cfg.crop_mode = simgoggles::CropMode::Percent;
    cfg.fov_outer_pct = 90.0f;
    cfg.fov_inner_pct = 100.0f;
    cfg.fov_up_pct    = 78.0f;
    cfg.fov_down_pct  = 82.0f;

    XrFovf leftEye{ -0.9613f, 0.7948f, 0.7775f, -0.7775f };
    XrFovf rightEye{ -0.7948f, 0.9613f, 0.7775f, -0.7775f };

    auto cL = simgoggles::ComputeFovCrop(leftEye, 0, cfg);
    auto cR = simgoggles::ComputeFovCrop(rightEye, 1, cfg);

    EXPECT_TRUE(std::fabs(cL.cropped_fov.angleRight - leftEye.angleRight) < 1e-4f, "Left eye inner FOV 100% preserved");
    EXPECT_TRUE(cL.cropped_fov.angleLeft > leftEye.angleLeft + 0.02f, "Left eye outer FOV cropped inward");
    EXPECT_TRUE(std::fabs(cR.cropped_fov.angleLeft - rightEye.angleLeft) < 1e-4f, "Right eye inner FOV 100% preserved");
    EXPECT_TRUE(std::fabs(cL.width_ratio - cR.width_ratio) < 1e-4f, "Left/Right tangent width ratio symmetric");
    EXPECT_TRUE(cL.pixel_savings_pct > 20.0f && cL.pixel_savings_pct < 32.0f, "Est GPU pixel savings realistic (20%-32%)");

    // Verify independent scale_x / scale_y + 1:1 PPD preservation
    uint32_t outW = 0, outH = 0;
    simgoggles::ComputePpdMatchedSwapchainDims(5190, 4168, cL, cfg, 8192, 8192, outW, outH);
    const double natTanW = std::tan(leftEye.angleRight) - std::tan(leftEye.angleLeft);
    const double crpTanW = std::tan(cL.cropped_fov.angleRight) - std::tan(cL.cropped_fov.angleLeft);
    const double ppdDriftPct = std::fabs((static_cast<double>(outW) / crpTanW) - (5190.0 / natTanW)) / (5190.0 / natTanW) * 100.0;
    EXPECT_TRUE((outW % 16 == 0) && (outH % 16 == 0), "Swapchain dims aligned to 16px");
    EXPECT_TRUE(ppdDriftPct < 0.5, "Center PPD preserved within <0.5% on Dream Air");

    // Verify Headset Auto-Match
    XrFovf matched{};
    EXPECT_TRUE(simgoggles::MatchHeadsetNativeLeftFov("pimax dream air", matched) && std::fabs(matched.angleLeft + 0.9613f) < 1e-4f,
                "Headset auto-match recognizes Pimax Dream Air exact FOV");

    // Verify World Scale IPD transform
    XrView wsViews[2]{ {XR_TYPE_VIEW}, {XR_TYPE_VIEW} };
    wsViews[0].pose.position = XrVector3f{ -0.032f, 0.0f, 0.0f };
    wsViews[1].pose.position = XrVector3f{  0.032f, 0.0f, 0.0f };
    simgoggles::ApplyWorldScale(wsViews, 2, 110.0f);
    const float newIpd = wsViews[1].pose.position.x - wsViews[0].pose.position.x;
    EXPECT_TRUE(std::fabs(newIpd - (0.064f / 1.10f)) < 1e-5f, "World scale 110% shrinks virtual IPD accurately");

    // Verify Hidden Area Mesh CCW winding & tangent-bounds containment
    std::vector<XrVector2f> verts;
    std::vector<uint32_t> idxs;
    EXPECT_TRUE(simgoggles::BuildGogglesVisibilityMask(cL.cropped_fov, XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, 0.28f, 8u, verts, idxs),
                "Built rounded goggles HIDDEN_TRIANGLE_MESH_KHR");
    EXPECT_TRUE(idxs.size() == 4u * 8u * 3u, "HAM hidden mesh has exact 32 triangles (8 per corner)");
    bool allCcw = true;
    for (size_t i = 0; i + 2 < idxs.size(); i += 3) {
        const auto& a = verts[idxs[i]];
        const auto& b = verts[idxs[i + 1]];
        const auto& c = verts[idxs[i + 2]];
        const float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (cross <= 0.0f) { allCcw = false; break; }
    }
    EXPECT_TRUE(allCcw, "All HAM hidden triangles strictly CCW positive area");

    std::vector<XrVector2f> visV;
    std::vector<uint32_t> visI;
    EXPECT_TRUE(simgoggles::BuildGogglesVisibilityMask(cL.cropped_fov, XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR, 0.28f, 8u, visV, visI),
                "Built rounded goggles VISIBLE_TRIANGLE_MESH_KHR");
    bool allVisCcw = true;
    for (size_t i = 0; i + 2 < visI.size(); i += 3) {
        const auto& a = visV[visI[i]];
        const auto& b = visV[visI[i + 1]];
        const auto& c = visV[visI[i + 2]];
        const float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (cross <= 0.0f) { allVisCcw = false; break; }
    }
    EXPECT_TRUE(allVisCcw, "All HAM visible fan triangles strictly CCW positive area");
}

void TestEacDetection() {
    EXPECT_TRUE(simgoggles::IsAntiCheatProtectedSim("iracingsim64dx11.exe"), "Detects iRacing DX11 as EAC-protected");
    EXPECT_TRUE(simgoggles::IsAntiCheatProtectedSim("le mans ultimate.exe"), "Detects LMU as EAC-protected");
    EXPECT_TRUE(!simgoggles::IsAntiCheatProtectedSim("ams2avx.exe"), "AMS2 is not flagged as EAC-protected");
    EXPECT_TRUE(!simgoggles::IsAntiCheatProtectedSim("test_goggles.exe"), "Test harness is not flagged as EAC-protected");
}

void TestLiveDllHandshakeHamAndAsyncTurbo(const std::wstring& dllPath) {
    auto tmpIni = std::filesystem::temp_directory_path() / L"simgoggles_unit_test_v11.ini";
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
          << "resolution_scale_x = 1.00\n"
          << "resolution_scale_y = 0.96\n"
          << "world_scale_pct = 105\n"
          << "goggles_ham_enabled = 1\n"
          << "ham_corner_radius = 0.28\n"
          << "ham_segments = 8\n"
          << "turbo_mode = 2\n"
          << "cpu_boost = 1\n"
          << "session_log = 0\n";
    }
    SetEnvironmentVariableW(L"SIMGOGGLES_CONFIG_PATH", tmpIni.c_str());

    HMODULE hDll = LoadLibraryW(dllPath.c_str());
    EXPECT_TRUE(hDll != nullptr, "Loaded compiled OpenXR-SimGoggles.dll v1.1.0 dynamically");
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

    PFN_xrGetSystemProperties pSysProps = nullptr;
    PFN_xrEnumerateViewConfigurationViews pEnumViews = nullptr;
    PFN_xrCreateSession pCreateSess = nullptr;
    PFN_xrDestroySession pDestroySess = nullptr;
    PFN_xrGetVisibilityMaskKHR pGetMask = nullptr;
    PFN_xrWaitFrame pWaitFrame = nullptr;
    PFN_xrBeginFrame pBeginFrame = nullptr;
    PFN_xrLocateViews pLocateViews = nullptr;
    PFN_xrEndFrame pEndFrame = nullptr;
    PFN_xrDestroyInstance pDestroyInst = nullptr;

    req.getInstanceProcAddr(inst, "xrGetSystemProperties", reinterpret_cast<PFN_xrVoidFunction*>(&pSysProps));
    req.getInstanceProcAddr(inst, "xrEnumerateViewConfigurationViews", reinterpret_cast<PFN_xrVoidFunction*>(&pEnumViews));
    req.getInstanceProcAddr(inst, "xrCreateSession", reinterpret_cast<PFN_xrVoidFunction*>(&pCreateSess));
    req.getInstanceProcAddr(inst, "xrDestroySession", reinterpret_cast<PFN_xrVoidFunction*>(&pDestroySess));
    req.getInstanceProcAddr(inst, "xrGetVisibilityMaskKHR", reinterpret_cast<PFN_xrVoidFunction*>(&pGetMask));
    req.getInstanceProcAddr(inst, "xrWaitFrame", reinterpret_cast<PFN_xrVoidFunction*>(&pWaitFrame));
    req.getInstanceProcAddr(inst, "xrBeginFrame", reinterpret_cast<PFN_xrVoidFunction*>(&pBeginFrame));
    req.getInstanceProcAddr(inst, "xrLocateViews", reinterpret_cast<PFN_xrVoidFunction*>(&pLocateViews));
    req.getInstanceProcAddr(inst, "xrEndFrame", reinterpret_cast<PFN_xrVoidFunction*>(&pEndFrame));
    req.getInstanceProcAddr(inst, "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&pDestroyInst));

    XrSystemProperties sp{ XR_TYPE_SYSTEM_PROPERTIES };
    EXPECT_TRUE(pSysProps && XR_SUCCEEDED(pSysProps(inst, 1, &sp)), "xrGetSystemProperties Dream Air auto-match succeeded");

    XrViewConfigurationView cfgViews[2]{ {XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW} };
    uint32_t vc = 0;
    EXPECT_TRUE(XR_SUCCEEDED(pEnumViews(inst, 1, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &vc, cfgViews)), "xrEnumerateViewConfigurationViews succeeded");
    EXPECT_TRUE(cfgViews[0].recommendedImageRectWidth < 5190 && cfgViews[0].recommendedImageRectHeight < 4168,
                "Recommended Dream Air swapchain scaled down cleanly with scale_x/scale_y");

    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
    XrSession sess = XR_NULL_HANDLE;
    EXPECT_TRUE(XR_SUCCEEDED(pCreateSess(inst, &sci, &sess)), "xrCreateSession (async turbo + cpu_boost) succeeded");

    // Verify XR_KHR_visibility_mask two-call idiom through the live DLL
    XrVisibilityMaskKHR maskQ{ XR_TYPE_VISIBILITY_MASK_KHR };
    EXPECT_TRUE(pGetMask && XR_SUCCEEDED(pGetMask(sess, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &maskQ)),
                "Live DLL xrGetVisibilityMaskKHR size query succeeded");
    EXPECT_TRUE(maskQ.vertexCountOutput == 40u && maskQ.indexCountOutput == 96u,
                "Live DLL HAM returned 40 vertices & 96 indices (32 corner triangles)");
    std::vector<XrVector2f> liveVerts(maskQ.vertexCountOutput);
    std::vector<uint32_t> liveIdxs(maskQ.indexCountOutput);
    maskQ.vertexCapacityInput = maskQ.vertexCountOutput;
    maskQ.indexCapacityInput  = maskQ.indexCountOutput;
    maskQ.vertices = liveVerts.data();
    maskQ.indices  = liveIdxs.data();
    EXPECT_TRUE(XR_SUCCEEDED(pGetMask(sess, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &maskQ)),
                "Live DLL xrGetVisibilityMaskKHR buffer fill succeeded");

    // Simulate 6 frames: Frame 0 syncs with runtime, Frames 1..5 run Async Worker-Thread Turbo (turbo_mode = 2)!
    ResetMockRuntime();
    for (int f = 0; f < 6; ++f) {
        XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
        XrFrameState fs{ XR_TYPE_FRAME_STATE };
        EXPECT_TRUE(XR_SUCCEEDED(pWaitFrame(sess, &wi, &fs)), f == 0 ? "Frame 0 sync waitFrame ok" : "Async Turbo waitFrame ok");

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
            const float ipd = views[1].pose.position.x - views[0].pose.position.x;
            EXPECT_TRUE(std::fabs(ipd - (0.064f / 1.05f)) < 1e-4f, "Live xrLocateViews applied world_scale_pct = 105%");
        }

        XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
        ei.displayTime = fs.predictedDisplayTime;
        EXPECT_TRUE(XR_SUCCEEDED(pEndFrame(sess, &ei)), "Async Turbo xrEndFrame succeeded (strict runtime order valid)");
    }

    EXPECT_TRUE(g_mock.wait_calls.load() == 6 && g_mock.begin_calls.load() == 6 && g_mock.end_calls.load() == 6,
                "All 6 frames maintained exact 1:1 OpenXR wait/begin/end ordering under Async Worker Turbo");

    pDestroySess(sess);
    pDestroyInst(inst);
    FreeLibrary(hDll);
    std::filesystem::remove(tmpIni);
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    std::wstring dllPath = (argc >= 2) ? argv[1] : L"build\\OpenXR-SimGoggles.dll";
    std::cout << "=== Running OpenXR-SimGoggles v1.1.0 Test Suite ===\n";
    TestFovWorldScaleAndHamMath();
    TestEacDetection();
    TestLiveDllHandshakeHamAndAsyncTurbo(dllPath);
    std::cout << "=== Result: " << (g_failures == 0 ? "ALL TESTS PASSED" : "FAILURES DETECTED") << " ===\n";
    return g_failures == 0 ? 0 : 1;
}
