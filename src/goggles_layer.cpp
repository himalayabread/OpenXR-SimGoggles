// OpenXR-SimGoggles — Minimal, Open-Source, Anti-Cheat-Safe OpenXR 1.1 API Layer
// Features: Asymmetric/Tangent FOV Goggles Cropping + PPD-Matched Swapchain Scaling + Turbo Frame Pacing
// Zero D3D/Vulkan/Shader/Memory Hooking — Pure Khronos OpenXR 1.1 API Interception Only.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include "goggles_config.h"
#include "goggles_math.h"
#include "goggles_security.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>

namespace simgoggles {

constexpr const char* kLayerVersion = "1.0.0";
constexpr const char* kLayerName    = "XR_APILAYER_SIMGOGGLES_core";

namespace {

struct LayerState {
    std::mutex mu;
    bool initialized = false;
    bool passthrough = true;

    XrInstance instance = XR_NULL_HANDLE;
    XrSession  session  = XR_NULL_HANDLE;

    PFN_xrGetInstanceProcAddr             next_gipa = nullptr;
    PFN_xrDestroyInstance                 next_destroy_instance = nullptr;
    PFN_xrEnumerateViewConfigurationViews next_enum_views = nullptr;
    PFN_xrCreateSession                   next_create_session = nullptr;
    PFN_xrDestroySession                  next_destroy_session = nullptr;
    PFN_xrWaitFrame                       next_wait_frame = nullptr;
    PFN_xrBeginFrame                      next_begin_frame = nullptr;
    PFN_xrLocateViews                     next_locate_views = nullptr;
    PFN_xrEndFrame                        next_end_frame = nullptr;

    std::string           process_name;
    std::filesystem::path config_path;
    uint64_t              config_mtime = 0;
    GogglesProfile        cfg{};
    SignatureInfo         sig_info{};

    bool   cached_fov_saved_this_session = false;
    bool   has_cached_fov = false;
    XrFovf cached_left_fov{ -0.9425f, 0.8378f, 0.7854f, -0.8378f };

    LARGE_INTEGER    qpc_freq{};
    LARGE_INTEGER    last_rt_qpc{};
    XrTime           last_rt_display_time = 0;
    XrTime           last_returned_display_time = 0;
    XrDuration       last_rt_display_period = 11111111; // ~90Hz fallback
    bool             turbo_synced_once = false;
    std::deque<bool> wait_turbo_queue;
    std::deque<bool> active_turbo_queue;

    uint64_t frame_counter = 0;
};

LayerState g_state;

inline double QpcToMs(LARGE_INTEGER a, LARGE_INTEGER b) {
    if (g_state.qpc_freq.QuadPart <= 0) return 0.0;
    return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(g_state.qpc_freq.QuadPart);
}

inline std::filesystem::path ResolveActiveConfigPath(const std::wstring& dllPath) {
    wchar_t envBuf[MAX_PATH * 2]{};
    DWORD n = GetEnvironmentVariableW(L"SIMGOGGLES_CONFIG_PATH", envBuf, static_cast<DWORD>(std::size(envBuf)));
    if (n > 0 && n < std::size(envBuf)) {
        return std::filesystem::path(envBuf);
    }
    return ResolveConfigPath(dllPath);
}

void ResetSessionStateLocked() {
    g_state.session = XR_NULL_HANDLE;
    g_state.turbo_synced_once = false;
    g_state.last_rt_display_time = 0;
    g_state.last_returned_display_time = 0;
    g_state.last_rt_display_period = 11111111;
    g_state.wait_turbo_queue.clear();
    g_state.active_turbo_queue.clear();
    g_state.frame_counter = 0;
    g_state.cached_fov_saved_this_session = false;
}

void HotReloadIfModifiedLocked() {
    if (g_state.config_path.empty()) return;
    uint64_t mt = GetFileWriteTimeTicks(g_state.config_path);
    if (mt == 0 || mt == g_state.config_mtime) return;
    g_state.config_mtime = mt;

    bool found = false;
    GogglesProfile updated = LoadProfileForProcess(g_state.config_path, g_state.process_name, &found);
    if (found) {
        g_state.cfg = updated;
        if (g_state.cfg.session_log) {
            std::ostringstream oss;
            oss << "Hot-reloaded config: crop=" << (g_state.cfg.crop_enabled ? 1 : 0)
                << " outer=" << g_state.cfg.fov_outer_pct << "% inner=" << g_state.cfg.fov_inner_pct
                << "% up=" << g_state.cfg.fov_up_pct << "% down=" << g_state.cfg.fov_down_pct
                << "% turbo=" << (g_state.cfg.turbo_mode ? 1 : 0);
            AppendSessionLog(oss.str());
        }
    }
}

// ============================================================================
// Pure OpenXR 1.1 Hooked Functions
// ============================================================================

XrResult XRAPI_CALL Layer_xrEnumerateViewConfigurationViews(
    XrInstance instance,
    XrSystemId systemId,
    XrViewConfigurationType viewConfigurationType,
    uint32_t viewCapacityInput,
    uint32_t* viewCountOutput,
    XrViewConfigurationView* views) {
    XrResult res = g_state.next_enum_views(
        instance, systemId, viewConfigurationType, viewCapacityInput, viewCountOutput, views);
    if (XR_FAILED(res) || !views || viewCapacityInput == 0 || !viewCountOutput || *viewCountOutput == 0) {
        return res;
    }
    if (viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) {
        return res;
    }

    std::lock_guard<std::mutex> lock(g_state.mu);
    HotReloadIfModifiedLocked();
    if (g_state.passthrough || !g_state.cfg.enabled) {
        return res;
    }

    const uint32_t nativeW = views[0].recommendedImageRectWidth;
    const uint32_t nativeH = views[0].recommendedImageRectHeight;

    FovCropResult crop = ComputeFovCrop(g_state.cached_left_fov, 0, g_state.cfg);
    uint32_t outW = nativeW;
    uint32_t outH = nativeH;
    ComputePpdMatchedSwapchainDims(
        nativeW, nativeH, crop, g_state.cfg,
        views[0].maxImageRectWidth, views[0].maxImageRectHeight,
        outW, outH);

    const uint32_t count = std::min<uint32_t>(*viewCountOutput, viewCapacityInput);
    for (uint32_t i = 0; i < count; ++i) {
        views[i].recommendedImageRectWidth  = std::min(outW, views[i].maxImageRectWidth);
        views[i].recommendedImageRectHeight = std::min(outH, views[i].maxImageRectHeight);
    }

    if (g_state.cfg.session_log) {
        std::ostringstream oss;
        oss << "ViewConfig scaled: native=" << nativeW << "x" << nativeH
            << " -> active=" << outW << "x" << outH
            << " (crop_ratio=" << crop.width_ratio << "x" << crop.height_ratio
            << ", est_pixel_savings=" << crop.pixel_savings_pct << "%)";
        AppendSessionLog(oss.str());
    }
    return res;
}

XrResult XRAPI_CALL Layer_xrCreateSession(
    XrInstance instance,
    const XrSessionCreateInfo* createInfo,
    XrSession* session) {
    XrResult res = g_state.next_create_session(instance, createInfo, session);
    if (XR_FAILED(res) || !session) return res;

    std::lock_guard<std::mutex> lock(g_state.mu);
    ResetSessionStateLocked();
    g_state.session = *session;
    HotReloadIfModifiedLocked();
    if (g_state.cfg.session_log) {
        AppendSessionLog("Session created (pure OpenXR mode, zero graphics hooks)");
    }
    return res;
}

XrResult XRAPI_CALL Layer_xrDestroySession(XrSession session) {
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (session == g_state.session) {
            if (g_state.cfg.session_log) {
                std::ostringstream oss;
                oss << "Session destroyed after " << g_state.frame_counter << " frames";
                AppendSessionLog(oss.str());
            }
            ResetSessionStateLocked();
        }
    }
    return g_state.next_destroy_session(session);
}

XrResult XRAPI_CALL Layer_xrWaitFrame(
    XrSession session,
    const XrFrameWaitInfo* frameWaitInfo,
    XrFrameState* frameState) {
    bool useTurbo = false;
    XrTime synthDisplayTime = 0;
    XrDuration synthPeriod = 11111111;

    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if ((g_state.frame_counter % 60u) == 0u) {
            HotReloadIfModifiedLocked();
        }
        useTurbo = (!g_state.passthrough &&
                    g_state.cfg.enabled &&
                    g_state.cfg.turbo_mode &&
                    g_state.turbo_synced_once &&
                    g_state.last_rt_display_time > 0);
        g_state.wait_turbo_queue.push_back(useTurbo);

        if (useTurbo) {
            LARGE_INTEGER nowQpc{};
            QueryPerformanceCounter(&nowQpc);
            const double elapsedMs = std::clamp(QpcToMs(g_state.last_rt_qpc, nowQpc), 0.0, 50.0);
            const XrDuration elapsedNs = static_cast<XrDuration>(elapsedMs * 1e6);
            synthPeriod = (g_state.last_rt_display_period > 1000000) ? g_state.last_rt_display_period : 11111111;
            synthDisplayTime = g_state.last_rt_display_time + std::max(elapsedNs, synthPeriod);
            if (synthDisplayTime <= g_state.last_returned_display_time) {
                synthDisplayTime = g_state.last_returned_display_time + 1;
            }
            g_state.last_returned_display_time = synthDisplayTime;
        }
    }

    if (useTurbo) {
        if (frameState) {
            frameState->predictedDisplayTime   = synthDisplayTime;
            frameState->predictedDisplayPeriod = synthPeriod;
            frameState->shouldRender           = XR_TRUE;
        }
        return XR_SUCCESS;
    }

    XrResult res = g_state.next_wait_frame(session, frameWaitInfo, frameState);

    LARGE_INTEGER t1{};
    QueryPerformanceCounter(&t1);
    std::lock_guard<std::mutex> lock(g_state.mu);
    if (XR_SUCCEEDED(res) && frameState && frameState->predictedDisplayTime > 0) {
        g_state.last_rt_display_time = frameState->predictedDisplayTime;
        g_state.last_returned_display_time = std::max(g_state.last_returned_display_time, frameState->predictedDisplayTime);
        if (frameState->predictedDisplayPeriod > 1000000) {
            g_state.last_rt_display_period = frameState->predictedDisplayPeriod;
        }
        g_state.last_rt_qpc = t1;
        g_state.turbo_synced_once = (frameState->shouldRender == XR_TRUE);
    } else {
        g_state.turbo_synced_once = false;
    }
    return res;
}

XrResult XRAPI_CALL Layer_xrBeginFrame(
    XrSession session,
    const XrFrameBeginInfo* frameBeginInfo) {
    bool isTurbo = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (!g_state.wait_turbo_queue.empty()) {
            isTurbo = g_state.wait_turbo_queue.front();
            g_state.wait_turbo_queue.pop_front();
        }
        g_state.active_turbo_queue.push_back(isTurbo);
    }
    if (isTurbo) {
        return XR_SUCCESS;
    }
    return g_state.next_begin_frame(session, frameBeginInfo);
}

XrResult XRAPI_CALL Layer_xrLocateViews(
    XrSession session,
    const XrViewLocateInfo* viewLocateInfo,
    XrViewState* viewState,
    uint32_t viewCapacityInput,
    uint32_t* viewCountOutput,
    XrView* views) {
    XrResult res = g_state.next_locate_views(
        session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views);
    if (XR_FAILED(res) || !views || !viewCountOutput || *viewCountOutput < 2u) {
        return res;
    }
    if (viewLocateInfo && viewLocateInfo->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) {
        return res;
    }

    std::lock_guard<std::mutex> lock(g_state.mu);
    if (g_state.passthrough || !g_state.cfg.enabled) {
        return res;
    }

    // Cache exact measured native left-eye FOV once per session for future PPD-exact startup scaling
    if (!g_state.cached_fov_saved_this_session && viewCapacityInput >= 1u) {
        const XrFovf& measured = views[0].fov;
        const bool differs =
            !g_state.has_cached_fov ||
            std::fabs(measured.angleLeft  - g_state.cached_left_fov.angleLeft)  > 0.002f ||
            std::fabs(measured.angleRight - g_state.cached_left_fov.angleRight) > 0.002f ||
            std::fabs(measured.angleUp    - g_state.cached_left_fov.angleUp)    > 0.002f ||
            std::fabs(measured.angleDown  - g_state.cached_left_fov.angleDown)  > 0.002f;
        if (measured.angleRight > measured.angleLeft + 0.1f &&
            measured.angleUp > measured.angleDown + 0.1f) {
            g_state.cached_left_fov = measured;
            g_state.has_cached_fov = true;
            g_state.cached_fov_saved_this_session = true;
            if (differs) {
                SaveCachedHeadsetFov(measured);
            }
        }
    }

    if (!g_state.cfg.crop_enabled) {
        return res;
    }

    const uint32_t eyes = std::min<uint32_t>(std::min<uint32_t>(*viewCountOutput, viewCapacityInput), 2u);
    for (uint32_t i = 0; i < eyes; ++i) {
        FovCropResult crop = ComputeFovCrop(views[i].fov, i, g_state.cfg);
        views[i].fov = crop.cropped_fov;
    }
    return res;
}

XrResult XRAPI_CALL Layer_xrEndFrame(
    XrSession session,
    const XrFrameEndInfo* frameEndInfo) {
    bool isTurbo = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (!g_state.active_turbo_queue.empty()) {
            isTurbo = g_state.active_turbo_queue.front();
            g_state.active_turbo_queue.pop_front();
        }
        ++g_state.frame_counter;
    }

    if (isTurbo && frameEndInfo) {
        XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
        XrFrameState rtState{ XR_TYPE_FRAME_STATE };
        XrResult wRes = g_state.next_wait_frame(session, &wi, &rtState);

        LARGE_INTEGER tw1{};
        QueryPerformanceCounter(&tw1);
        {
            std::lock_guard<std::mutex> lock(g_state.mu);
            if (XR_SUCCEEDED(wRes) && rtState.predictedDisplayTime > 0) {
                g_state.last_rt_display_time = rtState.predictedDisplayTime;
                if (rtState.predictedDisplayPeriod > 1000000) {
                    g_state.last_rt_display_period = rtState.predictedDisplayPeriod;
                }
                g_state.last_rt_qpc = tw1;
            }
            if (XR_FAILED(wRes) || rtState.shouldRender == XR_FALSE) {
                g_state.turbo_synced_once = false;
            }
        }

        XrFrameBeginInfo bi{ XR_TYPE_FRAME_BEGIN_INFO };
        XrResult bRes = g_state.next_begin_frame(session, &bi);
        if (XR_FAILED(bRes)) {
            std::lock_guard<std::mutex> lock(g_state.mu);
            g_state.turbo_synced_once = false;
            return bRes;
        }

        XrFrameEndInfo patched = *frameEndInfo;
        if (XR_SUCCEEDED(wRes) && rtState.predictedDisplayTime > 0) {
            patched.displayTime = rtState.predictedDisplayTime;
        }
        if (XR_SUCCEEDED(wRes) && rtState.shouldRender == XR_FALSE) {
            patched.layerCount = 0;
            patched.layers = nullptr;
        }
        return g_state.next_end_frame(session, &patched);
    }

    return g_state.next_end_frame(session, frameEndInfo);
}

XrResult XRAPI_CALL Layer_xrDestroyInstance(XrInstance instance) {
    PFN_xrDestroyInstance nextDestroy = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        nextDestroy = g_state.next_destroy_instance;
        ResetSessionStateLocked();
        g_state.instance = XR_NULL_HANDLE;
        g_state.initialized = false;
        g_state.passthrough = true;
    }
    return nextDestroy ? nextDestroy(instance) : XR_SUCCESS;
}

XrResult XRAPI_CALL Layer_xrGetInstanceProcAddr(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function) {
    if (!name || !function) return XR_ERROR_VALIDATION_FAILURE;

    // Zero-overhead transparent passthrough when disabled or EAC-guarded!
    if (g_state.passthrough) {
        return g_state.next_gipa ? g_state.next_gipa(instance, name, function) : XR_ERROR_FUNCTION_UNSUPPORTED;
    }

    if (std::strcmp(name, "xrDestroyInstance") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrDestroyInstance);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrEnumerateViewConfigurationViews") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrEnumerateViewConfigurationViews);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrCreateSession") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrCreateSession);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrDestroySession") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrDestroySession);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrWaitFrame") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrWaitFrame);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrBeginFrame") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrBeginFrame);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrLocateViews") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrLocateViews);
        return XR_SUCCESS;
    }
    if (std::strcmp(name, "xrEndFrame") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrEndFrame);
        return XR_SUCCESS;
    }

    return g_state.next_gipa ? g_state.next_gipa(instance, name, function) : XR_ERROR_FUNCTION_UNSUPPORTED;
}

XrResult XRAPI_CALL Layer_xrCreateApiLayerInstance(
    const XrInstanceCreateInfo* info,
    const XrApiLayerCreateInfo* apiLayerInfo,
    XrInstance* instance) {
    if (!apiLayerInfo || !apiLayerInfo->nextInfo || !apiLayerInfo->nextInfo->nextCreateApiLayerInstance) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    XrApiLayerCreateInfo nextLayerInfo = *apiLayerInfo;
    nextLayerInfo.nextInfo = apiLayerInfo->nextInfo->next;

    PFN_xrGetInstanceProcAddr nextGipa = apiLayerInfo->nextInfo->nextGetInstanceProcAddr;
    XrResult res = apiLayerInfo->nextInfo->nextCreateApiLayerInstance(info, &nextLayerInfo, instance);
    if (XR_FAILED(res) || !instance) return res;

    std::lock_guard<std::mutex> lock(g_state.mu);
    QueryPerformanceFrequency(&g_state.qpc_freq);
    ResetSessionStateLocked();
    g_state.instance = *instance;
    g_state.next_gipa = nextGipa;
    g_state.process_name = GetCurrentProcessExeNameLower();

    std::wstring dllPath = GetModulePathFromAddress(reinterpret_cast<void*>(&Layer_xrCreateApiLayerInstance));
    g_state.sig_info = VerifyAuthenticodeSignature(dllPath);
    g_state.config_path = ResolveActiveConfigPath(dllPath);
    g_state.config_mtime = GetFileWriteTimeTicks(g_state.config_path);

    bool foundCfg = false;
    g_state.cfg = LoadProfileForProcess(g_state.config_path, g_state.process_name, &foundCfg);

    XrFovf cachedFov{};
    if (LoadCachedHeadsetFov(cachedFov)) {
        g_state.cached_left_fov = cachedFov;
        g_state.has_cached_fov = true;
    }

    const bool isEac = IsAntiCheatProtectedSim(g_state.process_name);
    const bool blockedByEacGuard = (isEac && g_state.cfg.require_signed_for_eac && !g_state.sig_info.is_trusted);

    g_state.passthrough = (!g_state.cfg.enabled || blockedByEacGuard);

    if (g_state.cfg.session_log) {
        ResetSessionLog();
        std::ostringstream oss;
        oss << kLayerName << " v" << kLayerVersion
            << " | proc=" << g_state.process_name
            << " | sig=" << g_state.sig_info.status_text
            << " | cfg_found=" << (foundCfg ? 1 : 0)
            << " | enabled=" << (g_state.cfg.enabled ? 1 : 0)
            << " | eac_sim=" << (isEac ? 1 : 0)
            << " | passthrough=" << (g_state.passthrough ? 1 : 0);
        AppendSessionLog(oss.str());
        if (blockedByEacGuard) {
            AppendSessionLog("EAC SAFETY GUARD: Unsigned DLL entered zero-hook passthrough for anti-cheat protected sim.");
        }
    }

    if (!g_state.passthrough && nextGipa) {
        nextGipa(*instance, "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_destroy_instance));
        nextGipa(*instance, "xrEnumerateViewConfigurationViews", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_enum_views));
        nextGipa(*instance, "xrCreateSession", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_create_session));
        nextGipa(*instance, "xrDestroySession", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_destroy_session));
        nextGipa(*instance, "xrWaitFrame", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_wait_frame));
        nextGipa(*instance, "xrBeginFrame", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_begin_frame));
        nextGipa(*instance, "xrLocateViews", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_locate_views));
        nextGipa(*instance, "xrEndFrame", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_end_frame));
    }

    g_state.initialized = true;
    return XR_SUCCESS;
}

} // namespace
} // namespace simgoggles

extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo* loaderInfo,
    const char* /*layerName*/,
    XrNegotiateApiLayerRequest* apiLayerRequest) {
    if (!loaderInfo || !apiLayerRequest) return XR_ERROR_INITIALIZATION_FAILED;
    if (loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        loaderInfo->structVersion != XR_LOADER_INFO_STRUCT_VERSION ||
        loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (apiLayerRequest->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST ||
        apiLayerRequest->structVersion != XR_API_LAYER_INFO_STRUCT_VERSION ||
        apiLayerRequest->structSize != sizeof(XrNegotiateApiLayerRequest)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION ||
        loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_API_LAYER_VERSION) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    apiLayerRequest->layerInterfaceVersion  = XR_CURRENT_LOADER_API_LAYER_VERSION;
    apiLayerRequest->layerApiVersion        = std::min(loaderInfo->maxApiVersion, XR_MAKE_VERSION(1, 1, 0));
    apiLayerRequest->getInstanceProcAddr    = simgoggles::Layer_xrGetInstanceProcAddr;
    apiLayerRequest->createApiLayerInstance = simgoggles::Layer_xrCreateApiLayerInstance;
    return XR_SUCCESS;
}
