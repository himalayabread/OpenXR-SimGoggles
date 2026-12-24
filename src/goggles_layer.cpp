// OpenXR-SimGoggles v1.1.0 — Minimal, Open-Source, Anti-Cheat-Safe OpenXR 1.1 API Layer
// Features:
//   - Asymmetric/Tangent FOV Goggles Cropping + PPD-Matched Independent H/V Swapchain Scaling
//   - Pure-OpenXR XR_KHR_visibility_mask Rounded Goggles Hidden Area Mesh (zero graphics hooks!)
//   - xrGetSystemProperties Headset Auto-Match (Dream Air, Crystal Super, Quest 3, Beyond)
//   - Zero-Cost World Scale (IPD Scale) in xrLocateViews
//   - Inline (turbo_mode=1) & Async Worker-Thread (turbo_mode=2) Frame Pacing
//   - Opt-In Self-Process CPU Boost (HIGH_PRIORITY_CLASS + 0.5ms Timer + MMCSS Games, zero extra DLL imports)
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
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace simgoggles {

constexpr const char* kLayerVersion = "1.1.0";
constexpr const char* kLayerName    = "XR_APILAYER_SIMGOGGLES_core";

namespace {

// Self-process-only reversible OS scheduling boost using strictly dynamic ntdll/avrt lookup
// (adds ZERO static DLL imports and never touches any other process!)
class SelfProcessCpuBoost {
public:
    void Activate() {
        if (active_) return;
        orig_priority_ = GetPriorityClass(GetCurrentProcess());
        if (orig_priority_ != 0 && orig_priority_ != HIGH_PRIORITY_CLASS && orig_priority_ != REALTIME_PRIORITY_CLASS) {
            if (SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS)) {
                priority_changed_ = true;
            }
        }

        if (HMODULE hNt = GetModuleHandleW(L"ntdll.dll")) {
            using PfnNtSetTimerRes = LONG(NTAPI*)(ULONG, BOOLEAN, PULONG);
            auto pSet = reinterpret_cast<PfnNtSetTimerRes>(GetProcAddress(hNt, "NtSetTimerResolution"));
            if (pSet) {
                ULONG current = 0;
                if (pSet(5000u, TRUE, &current) == 0) {
                    timer_active_ = true;
                }
            }
        }

        h_avrt_ = LoadLibraryW(L"avrt.dll");
        if (h_avrt_) {
            using PfnAvSet = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
            auto pSetMm = reinterpret_cast<PfnAvSet>(GetProcAddress(h_avrt_, "AvSetMmThreadCharacteristicsW"));
            if (pSetMm) {
                DWORD taskIdx = 0;
                mmcss_handle_ = pSetMm(L"Games", &taskIdx);
                mmcss_thread_id_ = GetCurrentThreadId();
            }
        }
        active_ = true;
    }

    void Deactivate() {
        if (!active_) return;
        if (mmcss_handle_ && h_avrt_ && GetCurrentThreadId() == mmcss_thread_id_) {
            using PfnAvRev = BOOL(WINAPI*)(HANDLE);
            if (auto pRev = reinterpret_cast<PfnAvRev>(GetProcAddress(h_avrt_, "AvRevertMmThreadCharacteristics"))) {
                pRev(mmcss_handle_);
            }
            mmcss_handle_ = nullptr;
        }
        if (h_avrt_) {
            FreeLibrary(h_avrt_);
            h_avrt_ = nullptr;
        }
        if (timer_active_) {
            if (HMODULE hNt = GetModuleHandleW(L"ntdll.dll")) {
                using PfnNtSetTimerRes = LONG(NTAPI*)(ULONG, BOOLEAN, PULONG);
                if (auto pSet = reinterpret_cast<PfnNtSetTimerRes>(GetProcAddress(hNt, "NtSetTimerResolution"))) {
                    ULONG current = 0;
                    pSet(5000u, FALSE, &current);
                }
            }
            timer_active_ = false;
        }
        if (priority_changed_ && orig_priority_ != 0) {
            SetPriorityClass(GetCurrentProcess(), orig_priority_);
            priority_changed_ = false;
        }
        active_ = false;
    }

    bool IsActive() const { return active_; }

private:
    bool    active_ = false;
    bool    priority_changed_ = false;
    DWORD   orig_priority_ = 0;
    bool    timer_active_ = false;
    HMODULE h_avrt_ = nullptr;
    HANDLE  mmcss_handle_ = nullptr;
    DWORD   mmcss_thread_id_ = 0;
};

// Dedicated async xrWaitFrame pipeline worker for turbo_mode = 2.
// Runs ONLY next_wait_frame off the render thread; next_begin_frame / next_end_frame stay on the render thread!
class AsyncWaitWorker {
public:
    void Start(XrSession session, PFN_xrWaitFrame waitFn) {
        Stop();
        if (!session || !waitFn) return;
        std::lock_guard<std::mutex> lk(mu_);
        session_ = session;
        wait_fn_ = waitFn;
        stop_requested_ = false;
        request_pending_ = false;
        in_flight_ = false;
        result_ready_ = false;
        worker_ = std::thread([this]() { ThreadMain(); });
    }

    void Stop() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!worker_.joinable()) return;
            stop_requested_ = true;
            request_pending_ = false;
        }
        cv_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
        std::lock_guard<std::mutex> lk(mu_);
        session_ = XR_NULL_HANDLE;
        wait_fn_ = nullptr;
        result_ready_ = false;
    }

    bool IsRunning() const {
        return worker_.joinable();
    }

    void KickWait() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!worker_.joinable() || stop_requested_ || request_pending_ || in_flight_ || result_ready_) return;
            request_pending_ = true;
        }
        cv_.notify_one();
    }

    bool CollectWait(XrResult& outRes, XrFrameState& outState, LARGE_INTEGER& outQpc) {
        std::unique_lock<std::mutex> lk(mu_);
        if (!worker_.joinable()) return false;
        if (!request_pending_ && !in_flight_ && !result_ready_) {
            request_pending_ = true;
            cv_.notify_one();
        }
        cv_.wait(lk, [this]() { return result_ready_ || stop_requested_; });
        if (!result_ready_) return false;
        outRes = last_res_;
        outState = last_state_;
        outQpc = last_qpc_;
        result_ready_ = false;
        return true;
    }

private:
    void ThreadMain() {
        while (true) {
            XrSession sess = XR_NULL_HANDLE;
            PFN_xrWaitFrame fn = nullptr;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this]() { return stop_requested_ || request_pending_; });
                if (stop_requested_) return;
                sess = session_;
                fn = wait_fn_;
                request_pending_ = false;
                in_flight_ = true;
            }

            XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
            XrFrameState st{ XR_TYPE_FRAME_STATE };
            XrResult r = fn ? fn(sess, &wi, &st) : XR_ERROR_HANDLE_INVALID;
            LARGE_INTEGER qpc{};
            QueryPerformanceCounter(&qpc);

            {
                std::lock_guard<std::mutex> lk(mu_);
                last_res_ = r;
                last_state_ = st;
                last_qpc_ = qpc;
                in_flight_ = false;
                result_ready_ = true;
            }
            cv_.notify_all();
        }
    }

    std::mutex              mu_;
    std::condition_variable cv_;
    std::thread             worker_;
    XrSession               session_ = XR_NULL_HANDLE;
    PFN_xrWaitFrame         wait_fn_ = nullptr;
    bool                    stop_requested_ = false;
    bool                    request_pending_ = false;
    bool                    in_flight_ = false;
    bool                    result_ready_ = false;
    XrResult                last_res_ = XR_SUCCESS;
    XrFrameState            last_state_{ XR_TYPE_FRAME_STATE };
    LARGE_INTEGER           last_qpc_{};
};

struct LayerState {
    std::mutex mu;
    bool initialized = false;
    bool passthrough = true;

    XrInstance instance = XR_NULL_HANDLE;
    XrSession  session  = XR_NULL_HANDLE;

    PFN_xrGetInstanceProcAddr             next_gipa = nullptr;
    PFN_xrDestroyInstance                 next_destroy_instance = nullptr;
    PFN_xrGetSystemProperties             next_get_system_props = nullptr;
    PFN_xrEnumerateViewConfigurationViews next_enum_views = nullptr;
    PFN_xrCreateSession                   next_create_session = nullptr;
    PFN_xrDestroySession                  next_destroy_session = nullptr;
    PFN_xrWaitFrame                       next_wait_frame = nullptr;
    PFN_xrBeginFrame                      next_begin_frame = nullptr;
    PFN_xrLocateViews                     next_locate_views = nullptr;
    PFN_xrEndFrame                        next_end_frame = nullptr;
    PFN_xrGetVisibilityMaskKHR            next_get_vis_mask = nullptr;

    std::string           process_name;
    std::filesystem::path config_path;
    uint64_t              config_mtime = 0;
    GogglesProfile        cfg{};
    SignatureInfo         sig_info{};

    bool   cached_fov_saved_this_session = false;
    bool   has_cached_fov = false;
    XrFovf cached_left_fov{ -0.9425f, 0.8378f, 0.7854f, -0.8378f };
    XrFovf last_cropped_fov[2]{
        { -0.9425f, 0.8378f, 0.7854f, -0.8378f },
        { -0.8378f, 0.9425f, 0.7854f, -0.8378f }
    };
    bool   has_cropped_fov = false;

    LARGE_INTEGER    qpc_freq{};
    LARGE_INTEGER    last_rt_qpc{};
    XrTime           last_rt_display_time = 0;
    XrTime           last_returned_display_time = 0;
    XrDuration       last_rt_display_period = 11111111; // ~90Hz fallback
    bool             turbo_synced_once = false;
    std::deque<int>  wait_turbo_queue;   // 0=off, 1=inline, 2=async-worker
    std::deque<int>  active_turbo_queue;

    AsyncWaitWorker     async_wait_worker;
    SelfProcessCpuBoost cpu_boost_guard;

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
    g_state.has_cropped_fov = false;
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
                << "% world_scale=" << g_state.cfg.world_scale_pct << "%"
                << " ham=" << (g_state.cfg.goggles_ham_enabled ? 1 : 0)
                << " turbo=" << g_state.cfg.turbo_mode;
            AppendSessionLog(oss.str());
        }
    }
}

// ============================================================================
// Pure OpenXR 1.1 Hooked Functions
// ============================================================================

XrResult XRAPI_CALL Layer_xrGetSystemProperties(
    XrInstance instance,
    XrSystemId systemId,
    XrSystemProperties* properties) {
    XrResult res = g_state.next_get_system_props
        ? g_state.next_get_system_props(instance, systemId, properties)
        : XR_ERROR_FUNCTION_UNSUPPORTED;
    if (XR_FAILED(res) || !properties) return res;

    std::lock_guard<std::mutex> lock(g_state.mu);
    if (!g_state.has_cached_fov && properties->systemName[0] != '\0') {
        XrFovf matched{};
        std::string sysLower = ToLowerAscii(std::string(properties->systemName));
        if (MatchHeadsetNativeLeftFov(sysLower, matched)) {
            g_state.cached_left_fov = matched;
            if (g_state.cfg.session_log) {
                AppendSessionLog(std::string("Auto-matched native HMD FOV from xrGetSystemProperties: ") + properties->systemName);
            }
        }
    }
    return res;
}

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
            << ", scale_xy=" << g_state.cfg.resolution_scale_x << "x" << g_state.cfg.resolution_scale_y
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

    // Stop any previous worker outside g_state.mu to avoid lock inversion
    g_state.async_wait_worker.Stop();

    bool startWorker = false;
    bool enableCpuBoost = false;
    PFN_xrWaitFrame waitFn = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        ResetSessionStateLocked();
        g_state.session = *session;
        HotReloadIfModifiedLocked();
        startWorker = (!g_state.passthrough && g_state.cfg.enabled && g_state.cfg.turbo_mode == 2);
        enableCpuBoost = (!g_state.passthrough && g_state.cfg.enabled && g_state.cfg.cpu_boost);
        waitFn = g_state.next_wait_frame;
        if (g_state.cfg.session_log) {
            std::ostringstream oss;
            oss << "Session created (v" << kLayerVersion
                << " pure OpenXR, zero graphics hooks | ham=" << (g_state.cfg.goggles_ham_enabled ? 1 : 0)
                << " turbo=" << g_state.cfg.turbo_mode
                << " world_scale=" << g_state.cfg.world_scale_pct << "%"
                << " cpu_boost=" << (enableCpuBoost ? 1 : 0) << ")";
            AppendSessionLog(oss.str());
        }
    }

    if (enableCpuBoost) {
        g_state.cpu_boost_guard.Activate();
    }
    if (startWorker && waitFn) {
        g_state.async_wait_worker.Start(*session, waitFn);
    }
    return res;
}

XrResult XRAPI_CALL Layer_xrDestroySession(XrSession session) {
    bool isActiveSession = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        isActiveSession = (session == g_state.session);
    }
    if (isActiveSession) {
        g_state.async_wait_worker.Stop();
        g_state.cpu_boost_guard.Deactivate();
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (g_state.cfg.session_log) {
            std::ostringstream oss;
            oss << "Session destroyed after " << g_state.frame_counter << " frames";
            AppendSessionLog(oss.str());
        }
        ResetSessionStateLocked();
    }
    return g_state.next_destroy_session(session);
}

XrResult XRAPI_CALL Layer_xrGetVisibilityMaskKHR(
    XrSession session,
    XrViewConfigurationType viewConfigurationType,
    uint32_t viewIndex,
    XrVisibilityMaskTypeKHR visibilityMaskType,
    XrVisibilityMaskKHR* visibilityMask) {
    if (!visibilityMask || visibilityMask->type != XR_TYPE_VISIBILITY_MASK_KHR) {
        return XR_ERROR_VALIDATION_FAILURE;
    }

    bool useCustomHam = false;
    XrFovf eyeFov{};
    float cornerRad = 0.28f;
    uint32_t segs = 8u;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (!g_state.passthrough &&
            g_state.cfg.enabled &&
            g_state.cfg.goggles_ham_enabled &&
            viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO &&
            viewIndex < 2u) {
            useCustomHam = true;
            cornerRad = g_state.cfg.ham_corner_radius;
            segs = g_state.cfg.ham_segments;
            if (g_state.has_cropped_fov) {
                eyeFov = g_state.last_cropped_fov[viewIndex];
            } else {
                XrFovf approxNative = g_state.cached_left_fov;
                if (viewIndex == 1u) {
                    approxNative = XrFovf{
                        -g_state.cached_left_fov.angleRight,
                        -g_state.cached_left_fov.angleLeft,
                        g_state.cached_left_fov.angleUp,
                        g_state.cached_left_fov.angleDown
                    };
                }
                eyeFov = ComputeFovCrop(approxNative, viewIndex, g_state.cfg).cropped_fov;
            }
        }
    }

    if (!useCustomHam) {
        return g_state.next_get_vis_mask
            ? g_state.next_get_vis_mask(session, viewConfigurationType, viewIndex, visibilityMaskType, visibilityMask)
            : XR_ERROR_FUNCTION_UNSUPPORTED;
    }

    std::vector<XrVector2f> verts;
    std::vector<uint32_t> indices;
    if (!BuildGogglesVisibilityMask(eyeFov, visibilityMaskType, cornerRad, segs, verts, indices)) {
        return g_state.next_get_vis_mask
            ? g_state.next_get_vis_mask(session, viewConfigurationType, viewIndex, visibilityMaskType, visibilityMask)
            : XR_ERROR_VALIDATION_FAILURE;
    }

    const uint32_t vCount = static_cast<uint32_t>(verts.size());
    const uint32_t iCount = static_cast<uint32_t>(indices.size());
    visibilityMask->vertexCountOutput = vCount;
    visibilityMask->indexCountOutput  = iCount;

    if (visibilityMask->vertexCapacityInput == 0u || visibilityMask->indexCapacityInput == 0u) {
        return XR_SUCCESS;
    }
    if (visibilityMask->vertexCapacityInput < vCount || visibilityMask->indexCapacityInput < iCount) {
        return XR_ERROR_SIZE_INSUFFICIENT;
    }
    if (!visibilityMask->vertices || !visibilityMask->indices) {
        return XR_ERROR_VALIDATION_FAILURE;
    }

    std::memcpy(visibilityMask->vertices, verts.data(), vCount * sizeof(XrVector2f));
    std::memcpy(visibilityMask->indices, indices.data(), iCount * sizeof(uint32_t));
    return XR_SUCCESS;
}

XrResult XRAPI_CALL Layer_xrWaitFrame(
    XrSession session,
    const XrFrameWaitInfo* frameWaitInfo,
    XrFrameState* frameState) {
    int turboModeUsed = 0;
    XrTime synthDisplayTime = 0;
    XrDuration synthPeriod = 11111111;

    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if ((g_state.frame_counter % 60u) == 0u) {
            HotReloadIfModifiedLocked();
        }
        const bool canTurbo = (!g_state.passthrough &&
                               g_state.cfg.enabled &&
                               g_state.cfg.turbo_mode > 0 &&
                               g_state.turbo_synced_once &&
                               g_state.last_rt_display_time > 0);
        if (canTurbo) {
            turboModeUsed = (g_state.cfg.turbo_mode == 2 && g_state.async_wait_worker.IsRunning()) ? 2 : 1;
        }
        g_state.wait_turbo_queue.push_back(turboModeUsed);

        if (turboModeUsed > 0) {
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

    if (turboModeUsed > 0) {
        if (turboModeUsed == 2) {
            // Overlap runtime xrWaitFrame with game CPU frame preparation on the dedicated wait worker!
            g_state.async_wait_worker.KickWait();
        }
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
    int turboModeUsed = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (!g_state.wait_turbo_queue.empty()) {
            turboModeUsed = g_state.wait_turbo_queue.front();
            g_state.wait_turbo_queue.pop_front();
        }
        g_state.active_turbo_queue.push_back(turboModeUsed);
    }
    if (turboModeUsed > 0) {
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
    // Sanitize displayTime for strict OpenXR runtimes when Turbo synthesized a displayTime
    XrViewLocateInfo safeLocateInfo{};
    const XrViewLocateInfo* locatePtr = viewLocateInfo;
    if (viewLocateInfo && viewLocateInfo->displayTime <= 0) {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (g_state.last_rt_display_time > 0) {
            safeLocateInfo = *viewLocateInfo;
            safeLocateInfo.displayTime = g_state.last_rt_display_time;
            locatePtr = &safeLocateInfo;
        }
    }

    XrResult res = g_state.next_locate_views(
        session, locatePtr, viewState, viewCapacityInput, viewCountOutput, views);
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

    const uint32_t eyes = std::min<uint32_t>(std::min<uint32_t>(*viewCountOutput, viewCapacityInput), 2u);

    // Zero-cost IPD / World Scale override
    ApplyWorldScale(views, eyes, g_state.cfg.world_scale_pct);

    if (!g_state.cfg.crop_enabled) {
        for (uint32_t i = 0; i < eyes; ++i) g_state.last_cropped_fov[i] = views[i].fov;
        g_state.has_cropped_fov = (eyes >= 2u);
        return res;
    }

    for (uint32_t i = 0; i < eyes; ++i) {
        FovCropResult crop = ComputeFovCrop(views[i].fov, i, g_state.cfg);
        views[i].fov = crop.cropped_fov;
        g_state.last_cropped_fov[i] = crop.cropped_fov;
    }
    g_state.has_cropped_fov = (eyes >= 2u);
    return res;
}

XrResult XRAPI_CALL Layer_xrEndFrame(
    XrSession session,
    const XrFrameEndInfo* frameEndInfo) {
    int turboModeUsed = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (!g_state.active_turbo_queue.empty()) {
            turboModeUsed = g_state.active_turbo_queue.front();
            g_state.active_turbo_queue.pop_front();
        }
        ++g_state.frame_counter;
    }

    if (turboModeUsed > 0 && frameEndInfo) {
        XrResult wRes = XR_SUCCESS;
        XrFrameState rtState{ XR_TYPE_FRAME_STATE };
        LARGE_INTEGER tw1{};

        if (turboModeUsed == 2 && g_state.async_wait_worker.CollectWait(wRes, rtState, tw1)) {
            // Already awaited asynchronously during game frame rendering!
        } else {
            XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
            wRes = g_state.next_wait_frame(session, &wi, &rtState);
            QueryPerformanceCounter(&tw1);
        }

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
    g_state.async_wait_worker.Stop();
    g_state.cpu_boost_guard.Deactivate();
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
    if (std::strcmp(name, "xrGetSystemProperties") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrGetSystemProperties);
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
    if (std::strcmp(name, "xrGetVisibilityMaskKHR") == 0) {
        // Resolve runtime fn lazily if needed; serve our HAM whenever runtime supports XR_KHR_visibility_mask
        if (!g_state.next_get_vis_mask && g_state.next_gipa) {
            PFN_xrGetVisibilityMaskKHR rtFn = nullptr;
            if (XR_SUCCEEDED(g_state.next_gipa(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&rtFn))) && rtFn) {
                g_state.next_get_vis_mask = rtFn;
            }
        }
        if (g_state.next_get_vis_mask) {
            *function = reinterpret_cast<PFN_xrVoidFunction>(Layer_xrGetVisibilityMaskKHR);
            return XR_SUCCESS;
        }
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

    g_state.async_wait_worker.Stop();
    g_state.cpu_boost_guard.Deactivate();

    std::lock_guard<std::mutex> lock(g_state.mu);
    QueryPerformanceFrequency(&g_state.qpc_freq);
    ResetSessionStateLocked();
    g_state.instance = *instance;
    g_state.next_gipa = nextGipa;
    g_state.next_get_vis_mask = nullptr;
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
        nextGipa(*instance, "xrGetSystemProperties", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_get_system_props));
        nextGipa(*instance, "xrEnumerateViewConfigurationViews", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_enum_views));
        nextGipa(*instance, "xrCreateSession", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_create_session));
        nextGipa(*instance, "xrDestroySession", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_destroy_session));
        nextGipa(*instance, "xrWaitFrame", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_wait_frame));
        nextGipa(*instance, "xrBeginFrame", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_begin_frame));
        nextGipa(*instance, "xrLocateViews", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_locate_views));
        nextGipa(*instance, "xrEndFrame", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_end_frame));
        nextGipa(*instance, "xrGetVisibilityMaskKHR", reinterpret_cast<PFN_xrVoidFunction*>(&g_state.next_get_vis_mask));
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
