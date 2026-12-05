#include "client/render/ScopeLensD3D12.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <fmt/format.h>

#include "ll/api/memory/Hook.h"
#include "mc/external/bgfx/ClearQuad.h"
#include "mc/external/bgfx/Context.h"
#include "mc/external/bgfx/Frame.h"
#include "mc/external/bgfx/RendererContextD3D12.h"
#include "mc/external/bgfx/TextVideoMemBlitter.h"
#include "mc/external/bgfx/bgfx.h"

#include "client/render/ScopeLensD3D12Core.h"
#include "mod/TaczMod.h"

namespace tacz::client::scopelens {
namespace {

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

using PresentFn        = long(__stdcall*)(void* swapChain, uint32_t syncInterval, uint32_t flags);
using Present1Fn       = long(__stdcall*)(void* swapChain, uint32_t syncInterval, uint32_t flags, void const* presentParams);
using DevCreateDsvFn   = void(__stdcall*)(void* dev, void* res, void const* pDesc, uint64_t destHandle);
using CmdDrawInstancedFn =
    void(__stdcall*)(void* cmdList, uint32_t vertCountPerInst, uint32_t instCount, uint32_t startVert, uint32_t startInst);
using CmdDrawIndexedFn =
    void(__stdcall*)(void* cmdList, uint32_t idxCountPerInst, uint32_t instCount, uint32_t startIdx, int32_t baseVert, uint32_t startInst);
using CmdResourceBarrierFn = void(__stdcall*)(void* cmdList, uint32_t numBarriers, void const* pBarriers);
using CmdOMSetRTFn         = void(__stdcall*)(
    void* cmdList, uint32_t numRtv, void const* pRtvs, int singleHandle, uint64_t const* pDsv
);
using CmdClearDsvFn = void(__stdcall*)(
    void* cmdList, uint64_t dsvPtr, uint32_t clearFlags, float depth, uint8_t stencil, uint32_t numRects, void const* pRects
);
using CmdCopyResFn = void(__stdcall*)(void* cmdList, void* dstRes, void* srcRes);

struct D3D12BarrierPod {
    uint32_t type;
    uint32_t flags;
    void*    resource;
    uint32_t subresource;
    uint32_t stateBefore;
    uint32_t stateAfter;
    uint32_t pad;
};
static_assert(sizeof(D3D12BarrierPod) == 32);

struct PendingFlipFrame {
    std::vector<DrawSlot>     slots;
    core::WorldDepthFrameInfo worldDepth{};
    void*                     devicePtr    = nullptr;
    void*                     swapChainPtr = nullptr;
    uint32_t                  frameNum     = 0;
    int                       lighting     = 0;
    bool                      arke         = false;
    bool                      fullAds      = false;
};

model::scope::ScopeLensFrameRing<PendingFlipFrame>         gFrameRing;
model::scope::ScopeLensFrameNumberRing<PendingFlipFrame, 8> gFrameNumRing;
std::mutex                                                  gStageMutex;
std::optional<PendingFlipFrame>                             gStagedMainFrame;
std::mutex                                                  gSyncMetaMutex;
bool                                                        gHasPrevRet          = false;
uint32_t                                                    gPrevRet             = 0;
std::thread::id                                             gFrameThreadId{};
uint32_t                                                    gCurPrePredRet       = 0;
bool                                                        gHasPrevSubmitSample = false;
uint32_t                                                    gPrevSubmitRNum      = 0;
uint32_t                                                    gPrevSubmitRefRet    = 0;
bool                                                        gDeltaCalibrated     = false;
int32_t                                                     gFrameDelta          = 0;
int32_t                                                     gCandDelta           = 0;
int                                                         gCandStreak          = 0;
uint32_t                                                    gConsecutiveMisses   = 0;
std::mutex                                                  gFlipMutex;
std::array<std::optional<PendingFlipFrame>, 4>              gPendingByBbIdx;

std::atomic<int>      gBackendOverride{static_cast<int>(BackendOverride::Auto)};
std::atomic<int>      gVisionOverride{static_cast<int>(VisionOverride::Auto)};
std::atomic<int>      gLightingMode{0};
std::atomic<bool>     gArkeActive{false};
std::atomic<bool>     gPermanentFailure{false};
std::atomic<bool>     gBgfxHooksInstalled{false};
std::atomic<bool>     gContextFrameHooked{false};
std::atomic<bool>     gComHooksInstalled{false};
std::atomic<bool>     gComHooksAttempted{false};
std::atomic<bool>     gQueueLogged{false};
std::atomic<bool>     gSubmitFrameLogged{false};
std::atomic<bool>     gConsumeLogged{false};
std::atomic<bool>     gPresentHookLogged{false};
std::atomic<bool>     gFallbackMatchLogged{false};
std::atomic<uint8_t>  gFirstPassBucketMask{0};
std::atomic<uint64_t> gPublishCount{0};
std::atomic<uint64_t> gPassCount{0};
std::atomic<uint64_t> gExactHits{0};
std::atomic<uint64_t> gFallbackHits{0};
std::atomic<uint64_t> gPresentHookCalls{0};
std::atomic<uint32_t> gLastConsumedBbIdx{0};
std::atomic<bool>     gLastFrameHadLens{false};
std::atomic<bool>     gThermalDebugBox{false};
std::atomic<void (*)()> gFrameEndCallback{nullptr};

// --- Thermal World Depth Capture State ---
struct TrackedDsvInfo {
    void*    res     = nullptr;
    uint32_t w       = 0;
    uint32_t h       = 0;
    int      fmt     = 0;
    uint32_t samples = 1;
    uint32_t quality = 0;
    uint32_t flags   = 0;
};
struct CmdDepthBarrier {
    void*    res         = nullptr;
    uint32_t subresource = 0;
    uint32_t stateAfter  = 0x10;
};
struct BbClearEvent {
    uint32_t drawsBefore = 0;
};
struct CmdListDepthTrace {
    uint64_t                               curDsvPtr = 0;
    std::unordered_map<uint64_t, uint32_t> drawsByDsv;
    std::unordered_map<uint64_t, uint32_t> clearFlagsByDsv;
    std::vector<CmdDepthBarrier>           barriers;
    std::vector<BbClearEvent>              bbClears;
    uint32_t                               bbTrailingDraws = 0;
    void*                                  vvCopiedRes     = nullptr;
};
struct TrackedResStates {
    uint32_t plane0 = 0x10; // D3D12_RESOURCE_STATE_DEPTH_WRITE
    uint32_t plane1 = 0x10;
};

std::mutex                                    gDsvMapMutex;
std::unordered_map<uint64_t, TrackedDsvInfo>  gDsvHandleToRes;
std::unordered_set<void*>                     gKnownDepthRes;

std::atomic<int>                              gThermalDepthGraceFrames{0};
std::atomic<bool>                             gThermalDepthCaptureActive{false};
std::atomic<void*>                            gTdClearCopySrc{nullptr};
std::atomic<void*>                            gTdClearCopyDst{nullptr};
std::atomic<uint64_t>                         gTdExpectedBbDsv{0};
std::atomic<void*>                            gTdVvCopyDst{nullptr};
std::atomic<void*>                            gTdVvExpectedBbDs{nullptr};
std::atomic<uint32_t>                         gTdVvCopyW{0};
std::atomic<uint32_t>                         gTdVvCopyH{0};
std::atomic<uint32_t>                         gTdVvCopySamples{0};
std::atomic<int>                              gTdVvCopyFmt{0};
std::atomic<void*>                            gTdLastVvWorldDepthRes{nullptr};
std::atomic<float>                            gThermalEntityProjY{0.0f};
std::atomic<float>                            gThermalFallbackP22{0.0f};
std::atomic<float>                            gThermalFallbackP32{0.0f};
std::atomic<uint8_t>                          gFirstDepthBucketMask{0};
std::mutex                                    gThermalDepthMutex;
std::unordered_map<void*, CmdListDepthTrace>  gTdCmds;
std::unordered_map<uint64_t, uint32_t>        gTdExecutedDrawsByDsv;
std::unordered_map<uint64_t, uint32_t>        gTdExecutedClearFlagsByDsv;
uint32_t                                      gTdBbDrawsSinceLastClear = 0;
uint32_t                                      gTdBbCapturedDraws       = 0;
void*                                         gTdVvCapturedRes         = nullptr;
std::unordered_map<void*, TrackedResStates>   gTdResStates;

// --- [probe-D] Strictly Read-Only D3D12 Depth Resource Telemetry (1 frame per bucket) ---
enum class DepthProbeEvKind : uint8_t { ClearDsv = 0, Barrier = 1, CopyRes = 2 };
struct DepthProbeEvent {
    DepthProbeEvKind kind      = DepthProbeEvKind::ClearDsv;
    uint32_t         drawIndex = 0;
    uint64_t         dsvPtr    = 0;
    uint32_t         arg0      = 0; // clearFlags or stateBefore
    uint32_t         arg1      = 0; // stencil or stateAfter
    float            depth     = 0.0f;
    void*            resPtr    = nullptr;
    void*            dstResPtr = nullptr;
    std::string      label;
};
std::atomic<bool>                                       gDepthProbeActive{false};
std::atomic<bool>                                       gDepthProbeManual{false};
std::atomic<bool>                                       gThermalReadbackManual{false};
std::atomic<uint8_t>                                    gDepthProbeBucketMask{0};
std::mutex                                              gDepthProbeMutex;
uint64_t                                                gDepthProbeDsvStart = 0;
uint32_t                                                gDepthProbeDsvInc   = 0;
uint32_t                                                gDepthProbeFrameNum = 0;
int                                                     gDepthProbeLighting = 0;
bool                                                    gDepthProbeArke     = false;
void*                                                   gDepthProbeBbDs     = nullptr;
std::unordered_map<void*, std::string>                  gTrackedDepthRes;
std::unordered_map<uint64_t, std::string>               gDepthProbeDsvLabels;
std::unordered_map<void*, uint32_t>                     gDepthProbeDraws;
std::unordered_map<void*, std::vector<DepthProbeEvent>> gDepthProbeEvents;

void clearPendingByBbIdxLocked() {
    for (auto& slot : gPendingByBbIdx) {
        slot.reset();
    }
}

void clearAllSyncState(bool resetCalibration) {
    {
        std::lock_guard lock(gStageMutex);
        gStagedMainFrame.reset();
    }
    gFrameNumRing.clear();
    gFrameRing.clear();
    if (resetCalibration) {
        std::lock_guard lock(gSyncMetaMutex);
        gHasPrevRet          = false;
        gPrevRet             = 0;
        gCurPrePredRet       = 0;
        gHasPrevSubmitSample = false;
        gPrevSubmitRNum      = 0;
        gPrevSubmitRefRet    = 0;
        gDeltaCalibrated     = false;
        gFrameDelta          = 0;
        gCandDelta           = 0;
        gCandStreak          = 0;
        gConsecutiveMisses   = 0;
    }
    {
        std::lock_guard lock(gFlipMutex);
        clearPendingByBbIdxLocked();
    }
}

std::atomic<void*> gActiveDevice{nullptr};
std::atomic<void*> gActiveSwapChain{nullptr};
std::atomic<void*> gDirectQueue{nullptr};

std::mutex                 gComInstallMutex;
void*                      gExecTarget         = nullptr;
void*                      gPresentTarget      = nullptr;
void*                      gPresent1Target     = nullptr;
void*                      gDevCreateDsvTarget = nullptr;
void*                      gCmdDrawInstTarget  = nullptr;
void*                      gCmdDrawIdxTarget   = nullptr;
void*                      gCmdBarrierTarget   = nullptr;
void*                      gCmdOMSetRTTarget   = nullptr;
void*                      gCmdClearDsvTarget  = nullptr;
void*                      gCmdCopyResTarget   = nullptr;
core::ExecCmdListsFn       gOrigExec           = nullptr;
PresentFn                  gOrigPresent        = nullptr;
Present1Fn                 gOrigPresent1       = nullptr;
DevCreateDsvFn             gOrigDevCreateDsv   = nullptr;
CmdDrawInstancedFn         gOrigCmdDrawInst    = nullptr;
CmdDrawIndexedFn           gOrigCmdDrawIdx     = nullptr;
CmdResourceBarrierFn       gOrigCmdBarrier     = nullptr;
CmdOMSetRTFn               gOrigCmdOMSetRT     = nullptr;
CmdClearDsvFn              gOrigCmdClearDsv    = nullptr;
CmdCopyResFn               gOrigCmdCopyRes     = nullptr;

thread_local bool tlInBgfxSubmit      = false;
thread_local bool tlInBgfxFlip        = false;
thread_local bool tlPresentedThisFlip = false;
thread_local bool tlInOurOwnSubmit    = false;
thread_local void* tlFlipSwapChain    = nullptr;

void __stdcall detourDevCreateDepthStencilView(void* dev, void* res, void const* pDesc, uint64_t destHandle) {
    if (gOrigDevCreateDsv) gOrigDevCreateDsv(dev, res, pDesc, destHandle);
    if (tlInOurOwnSubmit || destHandle == 0) return;
    if (!res) {
        std::lock_guard lock(gDsvMapMutex);
        gDsvHandleToRes.erase(destHandle);
        return;
    }
    uint64_t w = 0;
    uint32_t h = 0, s = 1, q = 0, fl = 0;
    int      fmt = 0;
    if (core::queryResourceDesc(res, w, h, fmt, s, q, fl)
        && ((fl & 0x2u) != 0 || core::isSupportedDepthFormat(fmt))) {
        std::lock_guard lock(gDsvMapMutex);
        gDsvHandleToRes[destHandle] = TrackedDsvInfo{
            res,
            static_cast<uint32_t>(w),
            h,
            fmt,
            std::max(1u, s),
            q,
            fl
        };
        gKnownDepthRes.insert(res);
    }
}

void __stdcall detourCmdOMSetRenderTargets(
    void* cmdList, uint32_t numRtv, void const* pRtvs, int singleHandle, uint64_t const* pDsv
) {
    if (tlInOurOwnSubmit) {
        if (gOrigCmdOMSetRT) gOrigCmdOMSetRT(cmdList, numRtv, pRtvs, singleHandle, pDsv);
        return;
    }
    if (gThermalDepthCaptureActive.load(std::memory_order_acquire)) {
        uint64_t const  dsvVal = pDsv ? *pDsv : 0ull;
        std::lock_guard lock(gThermalDepthMutex);
        if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
            gTdCmds[cmdList].curDsvPtr = dsvVal;
        }
    }
    if (gOrigCmdOMSetRT) gOrigCmdOMSetRT(cmdList, numRtv, pRtvs, singleHandle, pDsv);
}

void __stdcall detourCmdDrawInstanced(
    void* cmdList, uint32_t vertCountPerInst, uint32_t instCount, uint32_t startVert, uint32_t startInst
) {
    if (tlInOurOwnSubmit) {
        if (gOrigCmdDrawInst) gOrigCmdDrawInst(cmdList, vertCountPerInst, instCount, startVert, startInst);
        return;
    }
    if (gThermalDepthCaptureActive.load(std::memory_order_acquire)) {
        std::lock_guard lock(gThermalDepthMutex);
        if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
            auto& st = gTdCmds[cmdList];
            if (st.curDsvPtr != 0) {
                ++st.drawsByDsv[st.curDsvPtr];
                if (st.curDsvPtr == gTdExpectedBbDsv.load(std::memory_order_relaxed)) {
                    ++st.bbTrailingDraws;
                }
            }
        }
    }
    if (gDepthProbeActive.load(std::memory_order_relaxed)) {
        std::lock_guard lock(gDepthProbeMutex);
        if (gDepthProbeActive.load(std::memory_order_relaxed)) {
            ++gDepthProbeDraws[cmdList];
        }
    }
    if (gOrigCmdDrawInst) gOrigCmdDrawInst(cmdList, vertCountPerInst, instCount, startVert, startInst);
}

void __stdcall detourCmdDrawIndexedInstanced(
    void* cmdList, uint32_t idxCountPerInst, uint32_t instCount, uint32_t startIdx, int32_t baseVert, uint32_t startInst
) {
    if (tlInOurOwnSubmit) {
        if (gOrigCmdDrawIdx) gOrigCmdDrawIdx(cmdList, idxCountPerInst, instCount, startIdx, baseVert, startInst);
        return;
    }
    if (gThermalDepthCaptureActive.load(std::memory_order_acquire)) {
        std::lock_guard lock(gThermalDepthMutex);
        if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
            auto& st = gTdCmds[cmdList];
            if (st.curDsvPtr != 0) {
                ++st.drawsByDsv[st.curDsvPtr];
                if (st.curDsvPtr == gTdExpectedBbDsv.load(std::memory_order_relaxed)) {
                    ++st.bbTrailingDraws;
                }
            }
        }
    }
    if (gDepthProbeActive.load(std::memory_order_relaxed)) {
        std::lock_guard lock(gDepthProbeMutex);
        if (gDepthProbeActive.load(std::memory_order_relaxed)) {
            ++gDepthProbeDraws[cmdList];
        }
    }
    if (gOrigCmdDrawIdx) gOrigCmdDrawIdx(cmdList, idxCountPerInst, instCount, startIdx, baseVert, startInst);
}

void __stdcall detourCmdResourceBarrier(void* cmdList, uint32_t numBarriers, void const* pBarriers) {
    if (tlInOurOwnSubmit) {
        if (gOrigCmdBarrier) gOrigCmdBarrier(cmdList, numBarriers, pBarriers);
        return;
    }
    void*       vvCopySrc = nullptr;
    void* const vvDst     = gTdVvCopyDst.load(std::memory_order_acquire);
    if (gThermalDepthCaptureActive.load(std::memory_order_acquire) && pBarriers && numBarriers > 0) {
        auto const*                  barriers = static_cast<D3D12BarrierPod const*>(pBarriers);
        std::vector<CmdDepthBarrier> matched;
        {
            void* const     bbDs = gTdVvExpectedBbDs.load(std::memory_order_relaxed);
            std::lock_guard dsvLock(gDsvMapMutex);
            for (uint32_t i = 0; i < numBarriers; ++i) {
                if (barriers[i].type == 0u && barriers[i].flags != 1u && gKnownDepthRes.contains(barriers[i].resource)) {
                    matched.push_back(CmdDepthBarrier{
                        barriers[i].resource,
                        barriers[i].subresource,
                        barriers[i].stateAfter
                    });
                    if (vvCopySrc == nullptr && vvDst != nullptr && barriers[i].stateBefore == 0x10u
                        && (barriers[i].stateAfter & 0x800u) != 0u && barriers[i].resource != nullptr
                        && barriers[i].resource != bbDs) {
                        uint64_t bw = 0;
                        uint32_t bh = 0, bs = 1, bq = 0, bfl = 0;
                        int      bfmt = 0;
                        if (core::queryResourceDesc(barriers[i].resource, bw, bh, bfmt, bs, bq, bfl)
                            && static_cast<uint32_t>(bw) == gTdVvCopyW.load(std::memory_order_relaxed)
                            && bh == gTdVvCopyH.load(std::memory_order_relaxed)
                            && bfmt == gTdVvCopyFmt.load(std::memory_order_relaxed)
                            && std::max(1u, bs) == gTdVvCopySamples.load(std::memory_order_relaxed)) {
                            vvCopySrc = barriers[i].resource;
                        }
                    }
                }
            }
        }
        if (!matched.empty()) {
            std::lock_guard tdLock(gThermalDepthMutex);
            if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
                auto& dst = gTdCmds[cmdList].barriers;
                if (dst.size() < 2048u) {
                    dst.insert(dst.end(), matched.begin(), matched.end());
                }
            }
        }
    }
    if (gDepthProbeActive.load(std::memory_order_relaxed) && pBarriers && numBarriers > 0) {
        auto const* barriers = static_cast<D3D12BarrierPod const*>(pBarriers);
        std::lock_guard lock(gDepthProbeMutex);
        if (gDepthProbeActive.load(std::memory_order_relaxed)) {
            uint32_t const draws = gDepthProbeDraws[cmdList];
            auto&          vec   = gDepthProbeEvents[cmdList];
            for (uint32_t i = 0; i < numBarriers && vec.size() < 256; ++i) {
                if (barriers[i].type != 0u) continue;
                auto it = gTrackedDepthRes.find(barriers[i].resource);
                if (it != gTrackedDepthRes.end()) {
                    vec.push_back(DepthProbeEvent{
                        DepthProbeEvKind::Barrier,
                        draws,
                        0,
                        barriers[i].stateBefore,
                        barriers[i].stateAfter,
                        0.0f,
                        barriers[i].resource,
                        nullptr,
                        it->second
                    });
                }
            }
        }
    }
    if (gOrigCmdBarrier) gOrigCmdBarrier(cmdList, numBarriers, pBarriers);
    if (vvCopySrc != nullptr && vvDst != nullptr) {
        struct VvCopyGuard {
            ~VvCopyGuard() { tlInOurOwnSubmit = false; }
        } const copyGuard;
        tlInOurOwnSubmit = true;
        core::recordDepthCopyFromCopySource(cmdList, vvDst, vvCopySrc);
        std::lock_guard tdLock(gThermalDepthMutex);
        if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
            gTdCmds[cmdList].vvCopiedRes = vvCopySrc;
        }
    }
}

void __stdcall detourCmdClearDepthStencilView(
    void* cmdList, uint64_t dsvPtr, uint32_t clearFlags, float depth, uint8_t stencil, uint32_t numRects, void const* pRects
) {
    if (tlInOurOwnSubmit) {
        if (gOrigCmdClearDsv) gOrigCmdClearDsv(cmdList, dsvPtr, clearFlags, depth, stencil, numRects, pRects);
        return;
    }
    if (gThermalDepthCaptureActive.load(std::memory_order_acquire)) {
        {
            std::lock_guard tdLock(gThermalDepthMutex);
            if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
                gTdCmds[cmdList].clearFlagsByDsv[dsvPtr] |= clearFlags;
            }
        }
        if ((clearFlags & 1u) != 0 && numRects == 0) {
            void* resForDsv = nullptr;
            {
                std::lock_guard dsvLock(gDsvMapMutex);
                if (auto it = gDsvHandleToRes.find(dsvPtr); it != gDsvHandleToRes.end()) {
                    resForDsv = it->second.res;
                }
            }
            void* const expectedSrc = gTdClearCopySrc.load(std::memory_order_acquire);
            void* const copyDst     = gTdClearCopyDst.load(std::memory_order_acquire);
            if (resForDsv != nullptr && resForDsv == expectedSrc && copyDst != nullptr) {
                {
                    std::lock_guard tdLock(gThermalDepthMutex);
                    if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
                        auto& st = gTdCmds[cmdList];
                        st.bbClears.push_back(BbClearEvent{st.bbTrailingDraws});
                        st.bbTrailingDraws = 0;
                    }
                }
                struct ClearCopyGuard {
                    ~ClearCopyGuard() { tlInOurOwnSubmit = false; }
                } const copyGuard;
                tlInOurOwnSubmit = true;
                core::recordDepthCopyBeforeClear(cmdList, copyDst, resForDsv, gOrigCmdBarrier);
            }
        }
    }
    if (gDepthProbeActive.load(std::memory_order_relaxed)) {
        std::lock_guard lock(gDepthProbeMutex);
        if (gDepthProbeActive.load(std::memory_order_relaxed)) {
            uint32_t const draws = gDepthProbeDraws[cmdList];
            auto&          vec   = gDepthProbeEvents[cmdList];
            if (vec.size() < 256) {
                vec.push_back(DepthProbeEvent{
                    DepthProbeEvKind::ClearDsv,
                    draws,
                    dsvPtr,
                    clearFlags,
                    static_cast<uint32_t>(stencil),
                    depth,
                    nullptr,
                    nullptr,
                    std::string{}
                });
            }
        }
    }
    if (gOrigCmdClearDsv) gOrigCmdClearDsv(cmdList, dsvPtr, clearFlags, depth, stencil, numRects, pRects);
}

void __stdcall detourCmdCopyResource(void* cmdList, void* dstRes, void* srcRes) {
    if (!tlInOurOwnSubmit && gDepthProbeActive.load(std::memory_order_relaxed) && (dstRes || srcRes)) {
        std::lock_guard lock(gDepthProbeMutex);
        if (gDepthProbeActive.load(std::memory_order_relaxed)
            && (gTrackedDepthRes.contains(srcRes) || gTrackedDepthRes.contains(dstRes))) {
            uint32_t const draws = gDepthProbeDraws[cmdList];
            auto&          vec   = gDepthProbeEvents[cmdList];
            if (vec.size() < 256) {
                auto describeRes = [&](void* r) -> std::string {
                    if (!r) return "null";
                    if (auto it = gTrackedDepthRes.find(r); it != gTrackedDepthRes.end()) {
                        return fmt::format("{}({})", fmt::ptr(r), it->second);
                    }
                    uint64_t w = 0;
                    uint32_t h = 0, s = 1, q = 0, fl = 0;
                    int      fmt = 0;
                    if (core::queryResourceDesc(r, w, h, fmt, s, q, fl)) {
                        return fmt::format("{}({}x{},f={},s={})", fmt::ptr(r), w, h, fmt, s);
                    }
                    return fmt::format("{}", fmt::ptr(r));
                };
                std::string label = fmt::format("dst={} <- src={}", describeRes(dstRes), describeRes(srcRes));
                vec.push_back(DepthProbeEvent{
                    DepthProbeEvKind::CopyRes,
                    draws,
                    0,
                    0,
                    0,
                    0.0f,
                    srcRes,
                    dstRes,
                    std::move(label)
                });
            }
        }
    }
    if (gOrigCmdCopyRes) gOrigCmdCopyRes(cmdList, dstRes, srcRes);
}

void __stdcall detourExecuteCommandLists(void* queue, uint32_t numLists, void* const* lists) {
    if ((tlInBgfxSubmit || tlInBgfxFlip) && !tlInOurOwnSubmit && queue
        && queue != gDirectQueue.load(std::memory_order_relaxed) && core::isDirectCommandQueue(queue)) {
        void* const prev = gDirectQueue.exchange(queue, std::memory_order_acq_rel);
        if (prev != queue && !gQueueLogged.exchange(true, std::memory_order_acq_rel)) {
            logger().info("[scope-lens-d3d12] captured direct command queue ptr={}", fmt::ptr(queue));
        }
    }
    if (gThermalDepthCaptureActive.load(std::memory_order_acquire) && !tlInOurOwnSubmit && lists && numLists > 0) {
        std::lock_guard tdLock(gThermalDepthMutex);
        if (gThermalDepthCaptureActive.load(std::memory_order_relaxed)) {
            for (uint32_t i = 0; i < numLists; ++i) {
                void* const cl = lists[i];
                auto it = gTdCmds.find(cl);
                if (it == gTdCmds.end()) continue;
                for (auto const& kv : it->second.drawsByDsv) {
                    gTdExecutedDrawsByDsv[kv.first] += kv.second;
                }
                for (auto const& kv : it->second.clearFlagsByDsv) {
                    gTdExecutedClearFlagsByDsv[kv.first] |= kv.second;
                }
                for (auto const& ev : it->second.bbClears) {
                    gTdBbDrawsSinceLastClear += ev.drawsBefore;
                    gTdBbCapturedDraws        = gTdBbDrawsSinceLastClear;
                    gTdBbDrawsSinceLastClear  = 0;
                }
                gTdBbDrawsSinceLastClear += it->second.bbTrailingDraws;
                if (it->second.vvCopiedRes != nullptr) {
                    gTdVvCapturedRes       = it->second.vvCopiedRes;
                    it->second.vvCopiedRes = nullptr;
                }
                for (auto const& b : it->second.barriers) {
                    auto& st = gTdResStates[b.res];
                    if (b.subresource == 0xFFFFFFFFu) {
                        st.plane0 = b.stateAfter;
                        st.plane1 = b.stateAfter;
                    } else if (b.subresource == 0u) {
                        st.plane0 = b.stateAfter;
                    } else if (b.subresource == 1u) {
                        st.plane1 = b.stateAfter;
                    }
                }
                it->second.drawsByDsv.clear();
                it->second.clearFlagsByDsv.clear();
                it->second.bbClears.clear();
                it->second.bbTrailingDraws = 0;
                it->second.barriers.clear();
            }
        }
    }
    if (gDepthProbeActive.load(std::memory_order_acquire) && !tlInOurOwnSubmit && lists && numLists > 0) {
        std::lock_guard lock(gDepthProbeMutex);
        if (gDepthProbeActive.load(std::memory_order_relaxed)) {
            uint32_t totalDraws  = 0;
            uint32_t loggedLines = 0;
            for (uint32_t i = 0; i < numLists; ++i) {
                void* const    cl    = lists[i];
                uint32_t const draws = gDepthProbeDraws.count(cl) ? gDepthProbeDraws[cl] : 0u;
                auto const     itEv  = gDepthProbeEvents.find(cl);
                if (itEv != gDepthProbeEvents.end() && !itEv->second.empty()) {
                    for (auto const& ev : itEv->second) {
                        if (loggedLines >= 128) break;
                        ++loggedLines;
                        if (ev.kind == DepthProbeEvKind::ClearDsv) {
                            int64_t slotIdx = -1;
                            if (gDepthProbeDsvStart != 0 && gDepthProbeDsvInc != 0
                                && ev.dsvPtr >= gDepthProbeDsvStart) {
                                uint64_t const delta = ev.dsvPtr - gDepthProbeDsvStart;
                                if ((delta % gDepthProbeDsvInc) == 0 && (delta / gDepthProbeDsvInc) < 512) {
                                    slotIdx = static_cast<int64_t>(delta / gDepthProbeDsvInc);
                                }
                            }
                            auto const resIt = gDepthProbeDsvLabels.find(ev.dsvPtr);
                            std::string const resInfo =
                                (resIt != gDepthProbeDsvLabels.end()) ? fmt::format(" res={}", resIt->second) : std::string{};
                            logger().info(
                                "[probe-D] frame={} l={} arke={} list={}/{} draw={} ClearDSV dsv=0x{:x} slot={} flags=0x{:x} depth={:.3f} stencil={}{}",
                                gDepthProbeFrameNum,
                                gDepthProbeLighting,
                                gDepthProbeArke,
                                i,
                                numLists,
                                totalDraws + ev.drawIndex,
                                static_cast<unsigned long long>(ev.dsvPtr),
                                slotIdx,
                                ev.arg0,
                                ev.depth,
                                ev.arg1,
                                resInfo
                            );
                        } else if (ev.kind == DepthProbeEvKind::CopyRes) {
                            logger().info(
                                "[probe-D] frame={} l={} arke={} list={}/{} draw={} CopyRes {}",
                                gDepthProbeFrameNum,
                                gDepthProbeLighting,
                                gDepthProbeArke,
                                i,
                                numLists,
                                totalDraws + ev.drawIndex,
                                ev.label
                            );
                        } else {
                            logger().info(
                                "[probe-D] frame={} l={} arke={} list={}/{} draw={} Barrier res={}({}) state=0x{:x}->0x{:x}",
                                gDepthProbeFrameNum,
                                gDepthProbeLighting,
                                gDepthProbeArke,
                                i,
                                numLists,
                                totalDraws + ev.drawIndex,
                                fmt::ptr(ev.resPtr),
                                ev.label,
                                ev.arg0,
                                ev.arg1
                            );
                        }
                    }
                    itEv->second.clear();
                }
                gDepthProbeDraws[cl] = 0;
                totalDraws += draws;
            }
            logger().info(
                "[probe-D] summary frame={} l={} arke={} queue={} lists={} totalDraws={} bbDs={} trackedDepth={}",
                gDepthProbeFrameNum,
                gDepthProbeLighting,
                gDepthProbeArke,
                fmt::ptr(queue),
                numLists,
                totalDraws,
                fmt::ptr(gDepthProbeBbDs),
                gTrackedDepthRes.size()
            );
            uint32_t trackedLogged = 0;
            for (auto const& kv : gTrackedDepthRes) {
                if (trackedLogged >= 32) break;
                ++trackedLogged;
                logger().info("[probe-D] tracked res={} label={}", fmt::ptr(kv.first), kv.second);
            }
        }
    }
    if (gOrigExec) gOrigExec(queue, numLists, lists);
}

void runPendingPass(void* scPtr, char const* via) {
    if (gPermanentFailure.load(std::memory_order_relaxed)) return;
    if (static_cast<BackendOverride>(gBackendOverride.load(std::memory_order_relaxed)) == BackendOverride::ForceB1
        || static_cast<BackendOverride>(gBackendOverride.load(std::memory_order_relaxed)) == BackendOverride::Off) {
        std::lock_guard lock(gFlipMutex);
        clearPendingByBbIdxLocked();
        return;
    }

    uint32_t const                bbIdx = core::getCurrentBackBufferIndex(scPtr) % 4u;
    std::optional<PendingFlipFrame> job;
    {
        std::lock_guard lock(gFlipMutex);
        if (gPendingByBbIdx[bbIdx]) {
            job = std::move(gPendingByBbIdx[bbIdx]);
            gPendingByBbIdx[bbIdx].reset();
        }
    }
    if (!gPresentHookLogged.exchange(true, std::memory_order_acq_rel)) {
        logger().info(
            "[scope-lens-d3d12] first-present-hook via={} sc={} bbIdx={} inFlip={} hasPending={}",
            via,
            fmt::ptr(scPtr),
            bbIdx,
            tlInBgfxFlip,
            job.has_value()
        );
    }
    if (!job || job->slots.empty() || job->swapChainPtr != scPtr) return;
    void* const queuePtr = gDirectQueue.load(std::memory_order_acquire);
    if (!queuePtr || !job->devicePtr) return;

    struct OwnGuard {
        ~OwnGuard() { tlInOurOwnSubmit = false; }
    } const ownGuard;
    tlInOurOwnSubmit = true;

    auto const res = core::renderPass(job->devicePtr, scPtr, queuePtr, gOrigExec, job->slots, job->worldDepth);
    if (!res.error.empty()) {
        logger().error("[scope-lens-d3d12] pass failed ({}): {}", via, res.error);
        if (res.error.find("D3DCompile") != std::string::npos
            || res.error.find("CreateGraphicsPipelineState") != std::string::npos
            || res.error.find("RootSignature") != std::string::npos) {
            gPermanentFailure.store(true, std::memory_order_release);
        }
        return;
    }
    if (!res.drawn) return;

    if (!res.thermalDiag.empty()) {
        logger().info("[scope-lens-d3d12] first-thermal-readback {}", res.thermalDiag);
    }
    if (!res.thermalDiagDetail.empty()) {
        logger().info("[scope-lens-d3d12] thermal-diag-detail {}", res.thermalDiagDetail);
    }
    if (!res.thermalDiagBmpPath.empty()) {
        logger().info("[scope-lens-d3d12] thermal-diag-bmp saved={}", res.thermalDiagBmpPath);
    }

    gPassCount.fetch_add(1, std::memory_order_relaxed);
    int const     bucket = (job->lighting == 0 && job->arke) ? 3 : job->lighting;
    uint8_t const bit    = (bucket >= 0 && bucket <= 3) ? static_cast<uint8_t>(1u << bucket) : 0u;
    if (bit != 0 && (gFirstPassBucketMask.fetch_or(bit, std::memory_order_acq_rel) & bit) == 0) {
        logger().info(
            "[scope-lens-d3d12] first-pass lighting={} arke={} via={} frame={} bbIdx={} {}x{} fmt={} slots={} verts={} texKey={}",
            job->lighting,
            job->arke,
            via,
            job->frameNum,
            res.bbIdx,
            res.width,
            res.height,
            res.format,
            res.slots,
            res.verts,
            res.firstTexKey
        );
    }
}

long __stdcall detourPresent(void* sc, uint32_t syncInterval, uint32_t flags) {
    // DXGI_PRESENT_TEST = 0x1
    if ((flags & 1u) == 0u && sc && sc == gActiveSwapChain.load(std::memory_order_acquire)) {
        gPresentHookCalls.fetch_add(1, std::memory_order_relaxed);
        runPendingPass(sc, "Present");
    }
    return gOrigPresent ? gOrigPresent(sc, syncInterval, flags) : 0;
}

long __stdcall detourPresent1(void* sc, uint32_t syncInterval, uint32_t flags, void const* presentParams) {
    if ((flags & 1u) == 0u && sc && sc == gActiveSwapChain.load(std::memory_order_acquire)) {
        gPresentHookCalls.fetch_add(1, std::memory_order_relaxed);
        runPendingPass(sc, "Present1");
    }
    return gOrigPresent1 ? gOrigPresent1(sc, syncInterval, flags, presentParams) : 0;
}

void installComHooksOnce(void* devicePtr, void* swapChainPtr) {
    if (gComHooksInstalled.load(std::memory_order_acquire)
        || gComHooksAttempted.load(std::memory_order_acquire)
        || !devicePtr
        || !swapChainPtr) {
        return;
    }
    std::lock_guard lock(gComInstallMutex);
    if (gComHooksAttempted.exchange(true, std::memory_order_acq_rel)) return;

    void*       execTgt        = nullptr;
    void*       presentTgt     = nullptr;
    void*       present1Tgt    = nullptr;
    void*       devCreateDsvTgt = nullptr;
    void*       cmdDrawInstTgt = nullptr;
    void*       cmdDrawIdxTgt  = nullptr;
    void*       cmdBarrierTgt  = nullptr;
    void*       cmdOMSetRTTgt  = nullptr;
    void*       cmdClearDsvTgt = nullptr;
    void*       cmdCopyResTgt  = nullptr;
    std::string err;
    if (!core::queryComHookTargets(
            devicePtr,
            swapChainPtr,
            execTgt,
            presentTgt,
            present1Tgt,
            devCreateDsvTgt,
            cmdDrawInstTgt,
            cmdDrawIdxTgt,
            cmdBarrierTgt,
            cmdOMSetRTTgt,
            cmdClearDsvTgt,
            cmdCopyResTgt,
            err
        )) {
        logger().error("[scope-lens-d3d12] queryComHookTargets failed: {}", err);
        gPermanentFailure.store(true, std::memory_order_release);
        return;
    }

    int const rcExec = ll::memory::hook(
        execTgt,
        reinterpret_cast<ll::memory::FuncPtr>(&detourExecuteCommandLists),
        reinterpret_cast<ll::memory::FuncPtr*>(&gOrigExec),
        ll::memory::HookPriority::Normal
    );
    int const rcPres = ll::memory::hook(
        presentTgt,
        reinterpret_cast<ll::memory::FuncPtr>(&detourPresent),
        reinterpret_cast<ll::memory::FuncPtr*>(&gOrigPresent),
        ll::memory::HookPriority::Normal
    );
    int rcPres1 = -1;
    if (present1Tgt && present1Tgt != presentTgt) {
        rcPres1 = ll::memory::hook(
            present1Tgt,
            reinterpret_cast<ll::memory::FuncPtr>(&detourPresent1),
            reinterpret_cast<ll::memory::FuncPtr*>(&gOrigPresent1),
            ll::memory::HookPriority::Normal
        );
    }
    int const rcCreateDsv = devCreateDsvTgt
        ? ll::memory::hook(
              devCreateDsvTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourDevCreateDepthStencilView),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigDevCreateDsv),
              ll::memory::HookPriority::Normal
          )
        : -1;

    int const rcDrawInst = cmdDrawInstTgt
        ? ll::memory::hook(
              cmdDrawInstTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourCmdDrawInstanced),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigCmdDrawInst),
              ll::memory::HookPriority::Normal
          )
        : -1;
    int const rcDrawIdx = (cmdDrawIdxTgt && cmdDrawIdxTgt != cmdDrawInstTgt)
        ? ll::memory::hook(
              cmdDrawIdxTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourCmdDrawIndexedInstanced),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigCmdDrawIdx),
              ll::memory::HookPriority::Normal
          )
        : -1;
    int const rcBarrier = (cmdBarrierTgt && cmdBarrierTgt != cmdDrawInstTgt && cmdBarrierTgt != cmdDrawIdxTgt)
        ? ll::memory::hook(
              cmdBarrierTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourCmdResourceBarrier),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigCmdBarrier),
              ll::memory::HookPriority::Normal
          )
        : -1;
    int const rcOMSetRT = (cmdOMSetRTTgt && cmdOMSetRTTgt != cmdBarrierTgt)
        ? ll::memory::hook(
              cmdOMSetRTTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourCmdOMSetRenderTargets),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigCmdOMSetRT),
              ll::memory::HookPriority::Normal
          )
        : -1;
    int const rcClearDsv = (cmdClearDsvTgt && cmdClearDsvTgt != cmdBarrierTgt && cmdClearDsvTgt != cmdOMSetRTTgt)
        ? ll::memory::hook(
              cmdClearDsvTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourCmdClearDepthStencilView),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigCmdClearDsv),
              ll::memory::HookPriority::Normal
          )
        : -1;
    int const rcCopyRes = (cmdCopyResTgt && cmdCopyResTgt != cmdDrawInstTgt && cmdCopyResTgt != cmdDrawIdxTgt
                           && cmdCopyResTgt != cmdBarrierTgt && cmdCopyResTgt != cmdOMSetRTTgt
                           && cmdCopyResTgt != cmdClearDsvTgt)
        ? ll::memory::hook(
              cmdCopyResTgt,
              reinterpret_cast<ll::memory::FuncPtr>(&detourCmdCopyResource),
              reinterpret_cast<ll::memory::FuncPtr*>(&gOrigCmdCopyRes),
              ll::memory::HookPriority::Normal
          )
        : -1;

    gExecTarget         = (rcExec == 0) ? execTgt : nullptr;
    gPresentTarget      = (rcPres == 0) ? presentTgt : nullptr;
    gPresent1Target     = (rcPres1 == 0) ? present1Tgt : nullptr;
    gDevCreateDsvTarget = (rcCreateDsv == 0) ? devCreateDsvTgt : nullptr;
    gCmdDrawInstTarget  = (rcDrawInst == 0) ? cmdDrawInstTgt : nullptr;
    gCmdDrawIdxTarget   = (rcDrawIdx == 0) ? cmdDrawIdxTgt : nullptr;
    gCmdBarrierTarget   = (rcBarrier == 0) ? cmdBarrierTgt : nullptr;
    gCmdOMSetRTTarget   = (rcOMSetRT == 0) ? cmdOMSetRTTgt : nullptr;
    gCmdClearDsvTarget  = (rcClearDsv == 0) ? cmdClearDsvTgt : nullptr;
    gCmdCopyResTarget   = (rcCopyRes == 0) ? cmdCopyResTgt : nullptr;

    bool const ok = (gExecTarget != nullptr && (gPresentTarget != nullptr || gPresent1Target != nullptr));
    gComHooksInstalled.store(ok, std::memory_order_release);
    if (!ok) {
        gPermanentFailure.store(true, std::memory_order_release);
    }
    logger().info(
        "[scope-lens-d3d12] COM hooks exec={} present={} present1={} createDsv={} cmdProbe(draw={},idx={},bar={},omrt={},dsv={},copy={}) ok={}",
        gExecTarget != nullptr,
        gPresentTarget != nullptr,
        gPresent1Target != nullptr,
        gDevCreateDsvTarget != nullptr,
        gCmdDrawInstTarget != nullptr,
        gCmdDrawIdxTarget != nullptr,
        gCmdBarrierTarget != nullptr,
        gCmdOMSetRTTarget != nullptr,
        gCmdClearDsvTarget != nullptr,
        gCmdCopyResTarget != nullptr,
        ok
    );
}

void uninstallComHooks() {
    std::lock_guard lock(gComInstallMutex);
    gDepthProbeActive.store(false, std::memory_order_release);
    gThermalDepthCaptureActive.store(false, std::memory_order_release);
    if (gCmdCopyResTarget) {
        ll::memory::unhook(gCmdCopyResTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourCmdCopyResource));
        gCmdCopyResTarget = nullptr;
        gOrigCmdCopyRes   = nullptr;
    }
    if (gCmdClearDsvTarget) {
        ll::memory::unhook(gCmdClearDsvTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourCmdClearDepthStencilView));
        gCmdClearDsvTarget = nullptr;
        gOrigCmdClearDsv   = nullptr;
    }
    if (gCmdOMSetRTTarget) {
        ll::memory::unhook(gCmdOMSetRTTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourCmdOMSetRenderTargets));
        gCmdOMSetRTTarget = nullptr;
        gOrigCmdOMSetRT   = nullptr;
    }
    if (gCmdBarrierTarget) {
        ll::memory::unhook(gCmdBarrierTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourCmdResourceBarrier));
        gCmdBarrierTarget = nullptr;
        gOrigCmdBarrier   = nullptr;
    }
    if (gCmdDrawIdxTarget) {
        ll::memory::unhook(gCmdDrawIdxTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourCmdDrawIndexedInstanced));
        gCmdDrawIdxTarget = nullptr;
        gOrigCmdDrawIdx   = nullptr;
    }
    if (gCmdDrawInstTarget) {
        ll::memory::unhook(gCmdDrawInstTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourCmdDrawInstanced));
        gCmdDrawInstTarget = nullptr;
        gOrigCmdDrawInst   = nullptr;
    }
    if (gDevCreateDsvTarget) {
        ll::memory::unhook(
            gDevCreateDsvTarget,
            reinterpret_cast<ll::memory::FuncPtr>(&detourDevCreateDepthStencilView)
        );
        gDevCreateDsvTarget = nullptr;
        gOrigDevCreateDsv   = nullptr;
    }
    if (gPresent1Target) {
        ll::memory::unhook(gPresent1Target, reinterpret_cast<ll::memory::FuncPtr>(&detourPresent1));
        gPresent1Target = nullptr;
        gOrigPresent1   = nullptr;
    }
    if (gPresentTarget) {
        ll::memory::unhook(gPresentTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourPresent));
        gPresentTarget = nullptr;
        gOrigPresent   = nullptr;
    }
    if (gExecTarget) {
        ll::memory::unhook(gExecTarget, reinterpret_cast<ll::memory::FuncPtr>(&detourExecuteCommandLists));
        gExecTarget = nullptr;
        gOrigExec   = nullptr;
    }
    gComHooksInstalled.store(false, std::memory_order_release);
}

LL_TYPE_INSTANCE_HOOK(
    LensBgfxContextFrameHook,
    ll::memory::HookPriority::Normal,
    bgfx::Context,
    &bgfx::Context::frame,
    uint,
    uint _flags
) {
    PendingFlipFrame staged;
    {
        std::lock_guard lock(gStageMutex);
        if (gStagedMainFrame) {
            staged = std::move(*gStagedMainFrame);
            gStagedMainFrame.reset();
        }
    }
    if (auto* cb = gFrameEndCallback.load(std::memory_order_relaxed)) {
        cb();
    }

    uint32_t predRet   = 0;
    uint32_t pubKey    = 0;
    bool     published = false;
    {
        std::lock_guard lock(gSyncMetaMutex);
        gFrameThreadId = std::this_thread::get_id();
        predRet        = gHasPrevRet ? (gPrevRet + 1u) : 0u;
        gCurPrePredRet = predRet;
        if (gHasPrevRet && gDeltaCalibrated) {
            pubKey = predRet + static_cast<uint32_t>(gFrameDelta);
            gFrameNumRing.publish(pubKey, predRet, std::move(staged));
            published = true;
        }
    }

    uint const actualRet = origin(_flags);

    {
        std::lock_guard lock(gSyncMetaMutex);
        gPrevRet    = actualRet;
        gHasPrevRet = true;
        if (published && actualRet != predRet) {
            gFrameNumRing.rekey(pubKey, actualRet + static_cast<uint32_t>(gFrameDelta));
        }
    }
    return actualRet;
}

LL_TYPE_INSTANCE_HOOK(
    LensBgfxSubmitHook,
    ll::memory::HookPriority::Low,
    bgfx::d3d12::RendererContextD3D12,
    &bgfx::d3d12::RendererContextD3D12::$submit,
    void,
    bgfx::Frame*               _render,
    bgfx::ClearQuad&           _clearQuad,
    bgfx::TextVideoMemBlitter& _textVideoMemBlitter
) {
    gActiveDevice.store(this->m_device, std::memory_order_release);
    gActiveSwapChain.store(this->m_swapChain, std::memory_order_release);
    if (this->m_device && this->m_swapChain) {
        installComHooksOnce(this->m_device, this->m_swapChain);
    }

    struct SubmitGuard {
        bool prev;
        explicit SubmitGuard() : prev(tlInBgfxSubmit) { tlInBgfxSubmit = true; }
        ~SubmitGuard() { tlInBgfxSubmit = prev; }
    } const guard;

    bool armedDepthProbe = false;
    if (_render && gCmdBarrierTarget && gCmdClearDsvTarget && !gDepthProbeActive.load(std::memory_order_relaxed)) {
        bool const manual   = gDepthProbeManual.exchange(false, std::memory_order_acq_rel);
        int const  lighting = gLightingMode.load(std::memory_order_relaxed);
        bool const arke     = gArkeActive.load(std::memory_order_relaxed);
        int const  bucket   = (lighting == 0 && arke) ? 3 : lighting;
        bool       autoArm  = false;
        if (gLastFrameHadLens.load(std::memory_order_relaxed) && (bucket == 0 || bucket == 2 || bucket == 3)) {
            uint8_t const bit = static_cast<uint8_t>(1u << bucket);
            if ((gDepthProbeBucketMask.fetch_or(bit, std::memory_order_acq_rel) & bit) == 0) {
                autoArm = true;
            }
        }
        if (manual || autoArm) {
            std::vector<std::pair<uint64_t, TrackedDsvInfo>> dsvSnapshot;
            {
                std::lock_guard dsvLock(gDsvMapMutex);
                dsvSnapshot.assign(gDsvHandleToRes.begin(), gDsvHandleToRes.end());
            }
            std::lock_guard probeLock(gDepthProbeMutex);
            gTrackedDepthRes.clear();
            gDepthProbeDsvLabels.clear();
            gDepthProbeDraws.clear();
            gDepthProbeEvents.clear();
            gDepthProbeFrameNum = _render->m_frameNum;
            gDepthProbeLighting = lighting;
            gDepthProbeArke     = arke;
            gDepthProbeBbDs     = this->m_backBufferDepthStencil;
            gDepthProbeDsvStart = core::getDsvHeapStartPtr(this->m_dsvDescriptorHeap);
            gDepthProbeDsvInc   = core::getDsvDescriptorIncrement(this->m_device);
            if (this->m_backBufferDepthStencil) {
                uint64_t w = 0;
                uint32_t h = 0, s = 0, q = 0, fl = 0;
                int      fmt = 0;
                core::queryResourceDesc(this->m_backBufferDepthStencil, w, h, fmt, s, q, fl);
                gTrackedDepthRes.emplace(
                    this->m_backBufferDepthStencil,
                    fmt::format("BB_DS({}x{},fmt={},s={})", w, h, fmt, s)
                );
            }
            auto&       iface = static_cast<bgfx::RendererContextI&>(*this);
            auto const* vtbl  = *reinterpret_cast<void* const* const*>(&iface);
            using GetInternalFn = uint64(__fastcall*)(void*, uint16_t);
            if (vtbl) {
                if (bgfx::Context* ctx = bgfx::s_ctx()) {
                    auto const& res = this->m_resolution.get();
                    for (uint16_t fbh = 0; fbh < 128; ++fbh) {
                        auto const& fbRef = ctx->m_frameBufferRef[fbh].get();
                        uint16_t    th[8]{};
                        std::memcpy(th, &fbRef.un.get().m_th, sizeof(th));
                        for (int a = 0; a < 8; ++a) {
                            if (th[a] == 0xFFFFu || th[a] == 0 || th[a] >= 4096) continue;
                            uint64 const rawRes = reinterpret_cast<GetInternalFn>(vtbl[33])(&iface, th[a]);
                            void* const  resPtr = reinterpret_cast<void*>(rawRes);
                            if (!resPtr || gTrackedDepthRes.count(resPtr)) continue;
                            uint64_t w = 0;
                            uint32_t h = 0, s = 0, q = 0, fl = 0;
                            int      fmt = 0;
                            if (core::queryResourceDesc(resPtr, w, h, fmt, s, q, fl)
                                && ((fl & 0x2u) != 0 || fmt == 39 || fmt == 40 || fmt == 44 || fmt == 45 || fmt == 55)
                                && w >= res.width / 2 && h >= res.height / 2) {
                                gTrackedDepthRes.emplace(
                                    resPtr,
                                    fmt::format("fbh={},th={}({}x{},fmt={},s={},fl=0x{:x})", fbh, th[a], w, h, fmt, s, fl)
                                );
                            }
                        }
                    }
                }
            }
            auto const& resProbe = this->m_resolution.get();
            for (auto const& [dsvHandle, info] : dsvSnapshot) {
                if (!info.res || info.w < resProbe.width / 2 || info.h < resProbe.height / 2) continue;
                auto it = gTrackedDepthRes.find(info.res);
                if (it == gTrackedDepthRes.end()) {
                    it = gTrackedDepthRes.emplace(
                        info.res,
                        fmt::format(
                            "dsv=0x{:x}({}x{},fmt={},s={},fl=0x{:x})",
                            static_cast<unsigned long long>(dsvHandle),
                            info.w,
                            info.h,
                            info.fmt,
                            info.samples,
                            info.flags
                        )
                    ).first;
                }
                gDepthProbeDsvLabels[dsvHandle] = fmt::format("{}({})", fmt::ptr(info.res), it->second);
            }
            gDepthProbeActive.store(true, std::memory_order_release);
            armedDepthProbe = true;
        }
    }

    int const  lighting       = gLightingMode.load(std::memory_order_relaxed);
    bool const arke           = gArkeActive.load(std::memory_order_relaxed);
    bool const captureThermal = _render
                             && gCmdBarrierTarget != nullptr
                             && gCmdClearDsvTarget != nullptr
                             && gCmdOMSetRTTarget != nullptr
                             && (gThermalDepthGraceFrames.load(std::memory_order_acquire) > 0);
    float    viewSignedP22 = gThermalFallbackP22.load(std::memory_order_relaxed);
    float    viewSignedP32 = gThermalFallbackP32.load(std::memory_order_relaxed);
    uint16_t bestViewFbh   = 0xFFFFu;
    int      bestViewIdx   = -1;
    if (captureThermal) {
        int curGrace = gThermalDepthGraceFrames.load(std::memory_order_relaxed);
        if (curGrace > 0) gThermalDepthGraceFrames.compare_exchange_strong(curGrace, curGrace - 1);

        auto const& res       = this->m_resolution.get();
        float const tgtProjY  = gThermalEntityProjY.load(std::memory_order_relaxed);
        float       bestDiff  = 1e9f;
        bool        foundView = false;
        for (int vi = 0; vi < 256; ++vi) {
            auto const& view = _render->m_view[vi].get();
            struct RawRect {
                uint16_t x, y, w, h;
            } rect{};
            std::memcpy(&rect, &view.m_rect.get(), sizeof(rect));
            if (rect.w < res.width / 2 || rect.h < res.height / 2) continue;
            float proj[16]{};
            std::memcpy(proj, &view.m_proj.get(), sizeof(proj));
            if (!std::isfinite(proj[5]) || !std::isfinite(proj[10]) || !std::isfinite(proj[14])
                || std::abs(proj[15]) >= 1e-4f || std::abs(std::abs(proj[11]) - 1.0f) >= 0.01f
                || std::abs(proj[14]) <= 1e-5f) {
                continue;
            }
            float const diff = (tgtProjY != 0.0f) ? std::abs(std::abs(proj[5]) - std::abs(tgtProjY)) : 0.0f;
            if (!foundView || (tgtProjY != 0.0f && diff + 1e-3f < bestDiff)) {
                foundView     = true;
                bestDiff      = diff;
                bestViewIdx   = vi;
                viewSignedP22 = (proj[11] < 0.0f) ? proj[10] : -proj[10];
                viewSignedP32 = proj[14];
                std::memcpy(&bestViewFbh, &view.m_fbh.get(), sizeof(bestViewFbh));
            }
        }

        // Seed BB_DS (slot 0) and any bgfx framebuffer depth attachments into DSV/depth tracking.
        uint64_t const bbDsvStart = core::getDsvHeapStartPtr(this->m_dsvDescriptorHeap);
        TrackedDsvInfo bbInfo{};
        if (this->m_backBufferDepthStencil) {
            uint64_t w = 0;
            uint32_t h = 0, s = 1, q = 0, fl = 0;
            int      fmt = 0;
            if (core::queryResourceDesc(this->m_backBufferDepthStencil, w, h, fmt, s, q, fl)) {
                bbInfo = TrackedDsvInfo{
                    this->m_backBufferDepthStencil,
                    static_cast<uint32_t>(w),
                    h,
                    fmt,
                    std::max(1u, s),
                    q,
                    fl
                };
            }
        }
        auto const& resPre     = this->m_resolution.get();
        float const bbAspectPre = (resPre.height > 0)
            ? (static_cast<float>(resPre.width) / static_cast<float>(resPre.height))
            : 1.0f;
        void* vvSampleRes = nullptr;
        {
            std::lock_guard dsvLock(gDsvMapMutex);
            if (bbDsvStart != 0 && bbInfo.res != nullptr) {
                gDsvHandleToRes[bbDsvStart] = bbInfo;
                gKnownDepthRes.insert(bbInfo.res);
            }
            if (lighting == 2 && !arke) {
                void* const prevVv = gTdLastVvWorldDepthRes.load(std::memory_order_relaxed);
                if (prevVv != nullptr && prevVv != this->m_backBufferDepthStencil && gKnownDepthRes.contains(prevVv)) {
                    uint64_t pw = 0;
                    uint32_t ph = 0, ps = 1, pq = 0, pfl = 0;
                    int      pfmt = 0;
                    if (core::queryResourceDesc(prevVv, pw, ph, pfmt, ps, pq, pfl)
                        && core::isSupportedDepthFormat(pfmt) && pw >= resPre.width / 2 && ph >= resPre.height / 2) {
                        float const pAspect = (ph > 0) ? (static_cast<float>(pw) / static_cast<float>(ph)) : 0.0f;
                        if (std::abs(pAspect - bbAspectPre) <= 0.08f) {
                            vvSampleRes = prevVv;
                        }
                    }
                }
            }
            auto&         iface = static_cast<bgfx::RendererContextI&>(*this);
            auto const*   vtbl  = *reinterpret_cast<void* const* const*>(&iface);
            using GetInternalFn = uint64(__fastcall*)(void*, uint16_t);
            if (vtbl) {
                if (bgfx::Context* ctx = bgfx::s_ctx()) {
                    for (uint16_t fbh = 0; fbh < 128; ++fbh) {
                        auto const& fbRef = ctx->m_frameBufferRef[fbh].get();
                        uint16_t    th[8]{};
                        std::memcpy(th, &fbRef.un.get().m_th, sizeof(th));
                        for (int a = 0; a < 8; ++a) {
                            if (th[a] == 0xFFFFu || th[a] == 0 || th[a] >= 4096) continue;
                            uint64 const rawRes = reinterpret_cast<GetInternalFn>(vtbl[33])(&iface, th[a]);
                            void* const  resPtr = reinterpret_cast<void*>(rawRes);
                            if (!resPtr) continue;
                            bool const alreadyKnown = gKnownDepthRes.contains(resPtr);
                            bool const needVvPick   = (lighting == 2 && !arke && vvSampleRes == nullptr
                                                       && resPtr != this->m_backBufferDepthStencil);
                            if (alreadyKnown && !needVvPick) continue;
                            uint64_t w = 0;
                            uint32_t h = 0, s = 1, q = 0, fl = 0;
                            int      fmt = 0;
                            if (core::queryResourceDesc(resPtr, w, h, fmt, s, q, fl)
                                && ((fl & 0x2u) != 0 || core::isSupportedDepthFormat(fmt))
                                && w >= resPre.width / 2 && h >= resPre.height / 2) {
                                gKnownDepthRes.insert(resPtr);
                                if (needVvPick && core::isSupportedDepthFormat(fmt)) {
                                    float const aspect = (h > 0) ? (static_cast<float>(w) / static_cast<float>(h)) : 0.0f;
                                    if (std::abs(aspect - bbAspectPre) <= 0.08f) {
                                        vvSampleRes = resPtr;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        bool const expectClearCopy = (lighting == 0 && !arke);
        void*      clearDst        = nullptr;
        if (expectClearCopy && this->m_backBufferDepthStencil && this->m_device) {
            clearDst = core::prepareWorldDepthCopyForClear(
                this->m_device,
                gDirectQueue.load(std::memory_order_acquire),
                this->m_backBufferDepthStencil
            );
        }
        void*    vvCopyDst = nullptr;
        uint32_t vvW = 0, vvH = 0, vvS = 1;
        int      vvFmt = 0;
        if (lighting == 2 && !arke && vvSampleRes != nullptr && this->m_device) {
            uint64_t w = 0;
            uint32_t h = 0, s = 1, q = 0, fl = 0;
            int      fmt = 0;
            if (core::queryResourceDesc(vvSampleRes, w, h, fmt, s, q, fl) && core::isSupportedDepthFormat(fmt)) {
                vvCopyDst = core::prepareWorldDepthCopyForClear(
                    this->m_device,
                    gDirectQueue.load(std::memory_order_acquire),
                    vvSampleRes
                );
                if (vvCopyDst != nullptr) {
                    vvW   = static_cast<uint32_t>(w);
                    vvH   = h;
                    vvS   = std::max(1u, s);
                    vvFmt = fmt;
                }
            }
        }
        {
            std::lock_guard tdLock(gThermalDepthMutex);
            gTdCmds.clear();
            gTdExecutedDrawsByDsv.clear();
            gTdExecutedClearFlagsByDsv.clear();
            gTdBbDrawsSinceLastClear = 0;
            gTdBbCapturedDraws       = 0;
            gTdVvCapturedRes         = nullptr;
        }
        gTdExpectedBbDsv.store(expectClearCopy ? bbDsvStart : 0ull, std::memory_order_release);
        gTdClearCopySrc.store(expectClearCopy ? this->m_backBufferDepthStencil : nullptr, std::memory_order_release);
        gTdClearCopyDst.store(clearDst, std::memory_order_release);
        gTdVvCopyW.store(vvW, std::memory_order_relaxed);
        gTdVvCopyH.store(vvH, std::memory_order_relaxed);
        gTdVvCopySamples.store(vvS, std::memory_order_relaxed);
        gTdVvCopyFmt.store(vvFmt, std::memory_order_relaxed);
        gTdVvExpectedBbDs.store(this->m_backBufferDepthStencil, std::memory_order_relaxed);
        gTdVvCopyDst.store(vvCopyDst, std::memory_order_release);
        gThermalDepthCaptureActive.store(true, std::memory_order_release);
    }

    origin(_render, _clearQuad, _textVideoMemBlitter);

    core::WorldDepthFrameInfo capturedWorldDepth{};
    if (captureThermal) {
        gThermalDepthCaptureActive.store(false, std::memory_order_release);
        gTdVvCopyDst.store(nullptr, std::memory_order_release);
        std::unordered_map<uint64_t, uint32_t>      drawsByDsv;
        std::unordered_map<uint64_t, uint32_t>      clearFlagsByDsv;
        std::unordered_map<void*, TrackedResStates> resStates;
        uint32_t                                    bbCapturedDraws = 0;
        void*                                       vvCapturedRes   = nullptr;
        {
            std::lock_guard tdLock(gThermalDepthMutex);
            drawsByDsv.swap(gTdExecutedDrawsByDsv);
            clearFlagsByDsv.swap(gTdExecutedClearFlagsByDsv);
            resStates       = gTdResStates;
            bbCapturedDraws = gTdBbCapturedDraws;
            vvCapturedRes   = gTdVvCapturedRes;
            gTdVvCapturedRes = nullptr;
            gTdCmds.clear();
        }

        auto const& res             = this->m_resolution.get();
        float const bbAspect        = (res.height > 0) ? (static_cast<float>(res.width) / static_cast<float>(res.height)) : 1.0f;
        bool const  expectClearCopy = (lighting == 0 && !arke);
        bool const  copiedClr       = expectClearCopy && (bbCapturedDraws > 0u);
        uint64_t const bbDsvStart   = core::getDsvHeapStartPtr(this->m_dsvDescriptorHeap);

        uint64_t       bestDsv      = 0;
        uint32_t       bestDsvDraws = 0;
        TrackedDsvInfo bestInfo{};
        std::string    candsStr;
        if (expectClearCopy && copiedClr && this->m_backBufferDepthStencil) {
            uint64_t w = 0;
            uint32_t h = 0, s = 1, q = 0, fl = 0;
            int      fmt = 0;
            if (core::queryResourceDesc(this->m_backBufferDepthStencil, w, h, fmt, s, q, fl)
                && core::isSupportedDepthFormat(fmt)) {
                bestInfo = TrackedDsvInfo{
                    this->m_backBufferDepthStencil,
                    static_cast<uint32_t>(w),
                    h,
                    fmt,
                    std::max(1u, s),
                    q,
                    fl
                };
                bestDsv      = bbDsvStart;
                bestDsvDraws = bbCapturedDraws;
                float const fbP22 = gThermalFallbackP22.load(std::memory_order_relaxed);
                float const fbP32 = gThermalFallbackP32.load(std::memory_order_relaxed);
                if (std::abs(fbP32) > 1e-6f) {
                    viewSignedP22 = fbP22;
                    viewSignedP32 = fbP32;
                }
            }
        }
        bool copiedVvBarrier = false;
        if (lighting == 2 && !arke && vvCapturedRes != nullptr && !copiedClr) {
            uint64_t w = 0;
            uint32_t h = 0, s = 1, q = 0, fl = 0;
            int      fmt = 0;
            if (core::queryResourceDesc(vvCapturedRes, w, h, fmt, s, q, fl) && core::isSupportedDepthFormat(fmt)) {
                bestInfo = TrackedDsvInfo{
                    vvCapturedRes,
                    static_cast<uint32_t>(w),
                    h,
                    fmt,
                    std::max(1u, s),
                    q,
                    fl
                };
                copiedVvBarrier = true;
                gTdLastVvWorldDepthRes.store(vvCapturedRes, std::memory_order_release);
            }
        }

        int bestRank = -1;
        {
            std::lock_guard dsvLock(gDsvMapMutex);
            size_t          loggedCands = 0;
            for (auto const& kv : drawsByDsv) {
                auto it = gDsvHandleToRes.find(kv.first);
                if (it == gDsvHandleToRes.end()) continue;
                auto const& info = it->second;
                if (!info.res || !core::isSupportedDepthFormat(info.fmt)) continue;
                if (info.w < res.width / 2 || info.h < res.height / 2) continue;
                float const aspect = (info.h > 0) ? (static_cast<float>(info.w) / static_cast<float>(info.h)) : 0.0f;
                if (std::abs(aspect - bbAspect) > 0.08f) continue;

                uint32_t const cf = clearFlagsByDsv.count(kv.first) ? clearFlagsByDsv[kv.first] : 0u;
                uint32_t       p0 = 0x10u;
                if (auto stIt = resStates.find(info.res); stIt != resStates.end()) {
                    p0 = stIt->second.plane0;
                }
                if (loggedCands < 6u) {
                    if (!candsStr.empty()) candsStr += ",";
                    candsStr += fmt::format(
                        "0x{:x}({} f={} s={} d={} cf={} st=0x{:x})",
                        static_cast<unsigned long long>(kv.first),
                        fmt::ptr(info.res),
                        info.fmt,
                        info.samples,
                        kv.second,
                        cf,
                        p0
                    );
                    ++loggedCands;
                }

                if (copiedVvBarrier) {
                    if (info.res == vvCapturedRes && kv.second > bestDsvDraws) {
                        bestDsv      = kv.first;
                        bestDsvDraws = kv.second;
                    }
                    continue;
                }
                if (bestInfo.res == this->m_backBufferDepthStencil && copiedClr && expectClearCopy) {
                    continue;
                }

                bool const isOffscreen   = (info.res != this->m_backBufferDepthStencil);
                bool const isD24S8       = (info.fmt == 44 || info.fmt == 45);
                bool const hasStencilClr = (cf & 0x2u) != 0u;
                bool const isShaderRead  = (p0 & (0x40u | 0x80u)) != 0u;
                int        rank          = 0;
                if (arke) {
                    if (isOffscreen && isD24S8 && hasStencilClr && isShaderRead) rank = 5;
                    else if (isOffscreen && isD24S8 && isShaderRead) rank = 4;
                    else if (isOffscreen && isD24S8 && hasStencilClr) rank = 3;
                    else if (isOffscreen && isD24S8) rank = 2;
                    else if (isOffscreen) rank = 1;
                    else rank = 0;
                } else {
                    rank = isOffscreen ? 2 : 1;
                }
                if (rank > bestRank || (rank == bestRank && kv.second > bestDsvDraws)) {
                    bestRank     = rank;
                    bestDsvDraws = kv.second;
                    bestDsv      = kv.first;
                    bestInfo     = info;
                }
            }
        }

        if (!bestInfo.res && bestViewFbh != 0xFFFFu && bestViewFbh < 128u) {
            auto&         iface = static_cast<bgfx::RendererContextI&>(*this);
            auto const*   vtbl  = *reinterpret_cast<void* const* const*>(&iface);
            using GetInternalFn = uint64(__fastcall*)(void*, uint16_t);
            if (vtbl) {
                if (bgfx::Context* ctx = bgfx::s_ctx()) {
                    auto const& fbRef = ctx->m_frameBufferRef[bestViewFbh].get();
                    uint16_t    th[8]{};
                    std::memcpy(th, &fbRef.un.get().m_th, sizeof(th));
                    for (int a = 0; a < 8; ++a) {
                        if (th[a] == 0xFFFFu || th[a] == 0 || th[a] >= 4096) continue;
                        uint64 const rawRes = reinterpret_cast<GetInternalFn>(vtbl[33])(&iface, th[a]);
                        void* const  resPtr = reinterpret_cast<void*>(rawRes);
                        if (!resPtr) continue;
                        uint64_t w = 0;
                        uint32_t h = 0, s = 1, q = 0, fl = 0;
                        int      fmt = 0;
                        if (core::queryResourceDesc(resPtr, w, h, fmt, s, q, fl)
                            && core::isSupportedDepthFormat(fmt) && w >= res.width / 2 && h >= res.height / 2) {
                            bestInfo = TrackedDsvInfo{
                                resPtr,
                                static_cast<uint32_t>(w),
                                h,
                                fmt,
                                std::max(1u, s),
                                q,
                                fl
                            };
                            break;
                        }
                    }
                }
            }
        }
        if (!bestInfo.res && copiedClr && this->m_backBufferDepthStencil) {
            uint64_t w = 0;
            uint32_t h = 0, s = 1, q = 0, fl = 0;
            int      fmt = 0;
            if (core::queryResourceDesc(this->m_backBufferDepthStencil, w, h, fmt, s, q, fl)
                && core::isSupportedDepthFormat(fmt)) {
                bestInfo = TrackedDsvInfo{
                    this->m_backBufferDepthStencil,
                    static_cast<uint32_t>(w),
                    h,
                    fmt,
                    std::max(1u, s),
                    q,
                    fl
                };
            }
        }

        if (arke && bestInfo.res != nullptr) {
            float const fbP22 = gThermalFallbackP22.load(std::memory_order_relaxed);
            float const fbP32 = gThermalFallbackP32.load(std::memory_order_relaxed);
            model::scope::adjustThermalDepthProjectionForArke(
                viewSignedP22, viewSignedP32, fbP22, fbP32, viewSignedP22, viewSignedP32
            );
            capturedWorldDepth.minValidSceneZ = 0.565f;
            capturedWorldDepth.flipDepthY     = true;
        }

        int const depthBucket = (lighting == 0 && arke) ? 3 : lighting;
        if (bestInfo.res && std::abs(viewSignedP32) > 1e-6f) {
            capturedWorldDepth.depthValid = true;
            capturedWorldDepth.alreadyCopiedInClear =
                (copiedClr && (bestInfo.res == this->m_backBufferDepthStencil)) || copiedVvBarrier;
            capturedWorldDepth.srcResPtr  = bestInfo.res;
            capturedWorldDepth.srcW       = bestInfo.w;
            capturedWorldDepth.srcH       = bestInfo.h;
            capturedWorldDepth.srcFmt     = bestInfo.fmt;
            capturedWorldDepth.srcSamples = bestInfo.samples;
            capturedWorldDepth.srcQuality = bestInfo.quality;
            capturedWorldDepth.signedP22  = viewSignedP22;
            capturedWorldDepth.signedP32  = viewSignedP32;
            capturedWorldDepth.diagBucket = depthBucket;
            if (auto stIt = resStates.find(bestInfo.res); stIt != resStates.end()) {
                capturedWorldDepth.srcStatePlane0 = stIt->second.plane0;
                capturedWorldDepth.srcStatePlane1 = stIt->second.plane1;
            }
        }

        uint8_t const depthBit = (depthBucket >= 0 && depthBucket <= 3) ? static_cast<uint8_t>(1u << depthBucket) : 0u;
        if (depthBit != 0 && (gFirstDepthBucketMask.fetch_or(depthBit, std::memory_order_acq_rel) & depthBit) == 0) {
            logger().info(
                "[scope-lens-d3d12] first-thermal-depth l={} arke={} valid={} copiedInClear={} res={} "
                "{}x{} fmt={} s={} dsv=0x{:x} draws={} state=0x{:x}/0x{:x} P22={:.6f} P32={:.6f} view={} fbh={} cands=[{}]",
                lighting,
                arke,
                capturedWorldDepth.depthValid,
                capturedWorldDepth.alreadyCopiedInClear,
                fmt::ptr(capturedWorldDepth.srcResPtr),
                capturedWorldDepth.srcW,
                capturedWorldDepth.srcH,
                capturedWorldDepth.srcFmt,
                capturedWorldDepth.srcSamples,
                static_cast<unsigned long long>(bestDsv),
                bestDsvDraws,
                capturedWorldDepth.srcStatePlane0,
                capturedWorldDepth.srcStatePlane1,
                capturedWorldDepth.signedP22,
                capturedWorldDepth.signedP32,
                bestViewIdx,
                bestViewFbh,
                candsStr
            );
        }
    }

    if (armedDepthProbe) {
        gDepthProbeActive.store(false, std::memory_order_release);
        std::lock_guard probeLock(gDepthProbeMutex);
        gTrackedDepthRes.clear();
        gDepthProbeDsvLabels.clear();
        gDepthProbeDraws.clear();
        gDepthProbeEvents.clear();
    }

    bool                            exactHit = false;
    std::optional<PendingFlipFrame> pending;
    if (gContextFrameHooked.load(std::memory_order_acquire) && _render) {
        uint32_t const  rNum = _render->m_frameNum;
        std::lock_guard syncLock(gSyncMetaMutex);
        if (!gDeltaCalibrated) {
            if (gHasPrevRet) {
                bool const     sameThread = (std::this_thread::get_id() == gFrameThreadId);
                uint32_t const refRet     = sameThread ? gCurPrePredRet : gPrevRet;
                bool const     stepped    = gHasPrevSubmitSample
                    && (rNum == gPrevSubmitRNum + 1u)
                    && (refRet == gPrevSubmitRefRet + 1u);
                gPrevSubmitRNum      = rNum;
                gPrevSubmitRefRet    = refRet;
                gHasPrevSubmitSample = true;
                if (stepped) {
                    int32_t const d = static_cast<int32_t>(rNum - refRet);
                    if (std::abs(d) <= 2) {
                        if (gCandStreak > 0 && d == gCandDelta) {
                            ++gCandStreak;
                        } else {
                            gCandDelta  = d;
                            gCandStreak = 1;
                        }
                        if (gCandStreak >= 3) {
                            gFrameDelta        = gCandDelta;
                            gDeltaCalibrated   = true;
                            gConsecutiveMisses = 0;
                            gFrameNumRing.clear();
                            logger().info(
                                "[scope-lens-d3d12] frame-sync calibrated rNum={} refRet={} delta={} singleThreaded={}",
                                rNum,
                                refRet,
                                gFrameDelta,
                                sameThread
                            );
                        }
                    }
                }
            }
        } else {
            pending = gFrameNumRing.consumeExact(rNum);
            if (pending) {
                exactHit           = true;
                gConsecutiveMisses = 0;
            } else if (gFrameNumRing.size() > 0) {
                if (++gConsecutiveMisses >= 8) {
                    gDeltaCalibrated     = false;
                    gCandStreak          = 0;
                    gHasPrevSubmitSample = false;
                    gConsecutiveMisses   = 0;
                    gFrameNumRing.clear();
                    logger().warn(
                        "[scope-lens-d3d12] frame-sync recalibrating rNum={} prevDelta={}",
                        rNum,
                        gFrameDelta
                    );
                }
            }
        }
    } else {
        pending = gFrameRing.consumeExactOrLatest(static_cast<void const*>(_render), exactHit);
    }

    uint32_t const bbIdx = this->m_swapChain
        ? (core::getCurrentBackBufferIndex(this->m_swapChain) % 4u)
        : (this->m_backBufferColorIdx % 4u);
    gLastConsumedBbIdx.store(bbIdx, std::memory_order_relaxed);
    std::lock_guard lock(gFlipMutex);
    gLastFrameHadLens.store(pending && !pending->slots.empty(), std::memory_order_relaxed);
    if (pending && !pending->slots.empty() && this->m_device && this->m_swapChain) {
        capturedWorldDepth.fullAds = pending->fullAds;
        if (gThermalReadbackManual.exchange(false, std::memory_order_acq_rel)) {
            capturedWorldDepth.forceReadback = true;
        }
        pending->worldDepth    = capturedWorldDepth;
        pending->devicePtr     = this->m_device;
        pending->swapChainPtr  = this->m_swapChain;
        pending->frameNum      = _render ? _render->m_frameNum : 0;
        gPendingByBbIdx[bbIdx] = std::move(pending);
        if (exactHit) {
            gExactHits.fetch_add(1, std::memory_order_relaxed);
        } else {
            gFallbackHits.fetch_add(1, std::memory_order_relaxed);
            if (!gFallbackMatchLogged.exchange(true, std::memory_order_acq_rel)) {
                logger().info(
                    "[scope-lens-d3d12] frame-key-fallback renderPtr={} bbIdx={} frame={}",
                    fmt::ptr(_render),
                    bbIdx,
                    _render ? _render->m_frameNum : 0
                );
            }
        }
        if (!gConsumeLogged.exchange(true, std::memory_order_acq_rel)) {
            logger().info(
                "[scope-lens-d3d12] first-consume renderPtr={} exact={} bbIdx={} frame={}",
                fmt::ptr(_render),
                exactHit,
                bbIdx,
                _render ? _render->m_frameNum : 0
            );
        }
    } else {
        gPendingByBbIdx[bbIdx].reset();
    }
}

LL_TYPE_INSTANCE_HOOK(
    LensBgfxFlipHook,
    ll::memory::HookPriority::Normal,
    bgfx::d3d12::RendererContextD3D12,
    &bgfx::d3d12::RendererContextD3D12::$flip,
    void
) {
    struct FlipGuard {
        bool  prevInFlip;
        bool  prevPresented;
        void* prevSc;
        explicit FlipGuard(void* sc)
        : prevInFlip(tlInBgfxFlip),
          prevPresented(tlPresentedThisFlip),
          prevSc(tlFlipSwapChain) {
            tlInBgfxFlip        = true;
            tlPresentedThisFlip = false;
            tlFlipSwapChain     = sc;
        }
        ~FlipGuard() {
            tlInBgfxFlip        = prevInFlip;
            tlPresentedThisFlip = prevPresented;
            tlFlipSwapChain     = prevSc;
        }
    } const guard(this->m_swapChain);

    origin();
}

LL_TYPE_INSTANCE_HOOK(
    LensBgfxPreResetHook,
    ll::memory::HookPriority::Normal,
    bgfx::d3d12::RendererContextD3D12,
    &bgfx::d3d12::RendererContextD3D12::preReset,
    void,
    bool _swapChainReset
) {
    gTdClearCopySrc.store(nullptr, std::memory_order_release);
    gTdClearCopyDst.store(nullptr, std::memory_order_release);
    gTdExpectedBbDsv.store(0ull, std::memory_order_release);
    gTdVvCopyDst.store(nullptr, std::memory_order_release);
    gTdVvExpectedBbDs.store(nullptr, std::memory_order_release);
    gTdLastVvWorldDepthRes.store(nullptr, std::memory_order_release);
    if (_swapChainReset) {
        gFirstDepthBucketMask.store(0, std::memory_order_release);
        {
            std::lock_guard dsvLock(gDsvMapMutex);
            gDsvHandleToRes.clear();
            gKnownDepthRes.clear();
        }
        std::lock_guard tdLock(gThermalDepthMutex);
        gTdResStates.clear();
    }
    clearAllSyncState(_swapChainReset);
    core::onPreReset(gDirectQueue.load(std::memory_order_acquire), _swapChainReset);
    if (_swapChainReset) {
        gActiveSwapChain.store(nullptr, std::memory_order_release);
    }
    origin(_swapChainReset);
}

LL_TYPE_INSTANCE_HOOK(
    LensBgfxPostResetHook,
    ll::memory::HookPriority::Normal,
    bgfx::d3d12::RendererContextD3D12,
    &bgfx::d3d12::RendererContextD3D12::postReset,
    void,
    bool _swapChainReset
) {
    origin(_swapChainReset);
    gActiveDevice.store(this->m_device, std::memory_order_release);
    gActiveSwapChain.store(this->m_swapChain, std::memory_order_release);
}

LL_TYPE_INSTANCE_HOOK(
    LensBgfxShutdownHook,
    ll::memory::HookPriority::Normal,
    bgfx::d3d12::RendererContextD3D12,
    &bgfx::d3d12::RendererContextD3D12::$shutdown,
    void
) {
    gTdClearCopySrc.store(nullptr, std::memory_order_release);
    gTdClearCopyDst.store(nullptr, std::memory_order_release);
    gTdExpectedBbDsv.store(0ull, std::memory_order_release);
    gTdVvCopyDst.store(nullptr, std::memory_order_release);
    gTdVvExpectedBbDs.store(nullptr, std::memory_order_release);
    gTdLastVvWorldDepthRes.store(nullptr, std::memory_order_release);
    {
        std::lock_guard dsvLock(gDsvMapMutex);
        gDsvHandleToRes.clear();
        gKnownDepthRes.clear();
    }
    {
        std::lock_guard tdLock(gThermalDepthMutex);
        gTdResStates.clear();
    }
    clearAllSyncState(true);
    core::onShutdown(gDirectQueue.load(std::memory_order_acquire));
    gDirectQueue.store(nullptr, std::memory_order_release);
    gActiveDevice.store(nullptr, std::memory_order_release);
    gActiveSwapChain.store(nullptr, std::memory_order_release);
    origin();
}

} // namespace

void enable() {
    if (gBgfxHooksInstalled.load(std::memory_order_acquire)) return;
    bool const s  = LensBgfxSubmitHook::hook() == 0;
    bool const f  = LensBgfxFlipHook::hook() == 0;
    bool const pr = LensBgfxPreResetHook::hook() == 0;
    bool const po = LensBgfxPostResetHook::hook() == 0;
    bool const sh = LensBgfxShutdownHook::hook() == 0;
    bool const cf = LensBgfxContextFrameHook::hook() == 0;
    gContextFrameHooked.store(cf, std::memory_order_release);
    gBgfxHooksInstalled.store(s && f && pr && po && sh, std::memory_order_release);
    logger().info(
        "[scope-lens-d3d12] bgfx hooks submit={} flip={} preReset={} postReset={} shutdown={} frame={}",
        s,
        f,
        pr,
        po,
        sh,
        cf
    );
}

void disable() {
    clearAllSyncState(true);
    uninstallComHooks();
    if (gContextFrameHooked.exchange(false, std::memory_order_acq_rel)) {
        LensBgfxContextFrameHook::unhook();
    }
    if (gBgfxHooksInstalled.exchange(false, std::memory_order_acq_rel)) {
        LensBgfxShutdownHook::unhook();
        LensBgfxPostResetHook::unhook();
        LensBgfxPreResetHook::unhook();
        LensBgfxFlipHook::unhook();
        LensBgfxSubmitHook::unhook();
    }
    core::onShutdown(gDirectQueue.load(std::memory_order_acquire));
    gDirectQueue.store(nullptr, std::memory_order_release);
    gActiveDevice.store(nullptr, std::memory_order_release);
    gActiveSwapChain.store(nullptr, std::memory_order_release);
}

void releaseWorld() {
    clearAllSyncState(false);
    gLastFrameHadLens.store(false, std::memory_order_relaxed);
    gThermalDepthGraceFrames.store(0, std::memory_order_relaxed);
    gFirstDepthBucketMask.store(0, std::memory_order_relaxed);
    gDepthProbeBucketMask.store(0, std::memory_order_relaxed);
    core::onWorldRelease();
}

void onRenderFrameState(int lighting, bool arkeActive) {
    int const  prevLighting = gLightingMode.exchange(lighting, std::memory_order_relaxed);
    bool const prevArke     = gArkeActive.exchange(arkeActive, std::memory_order_relaxed);
    if (prevLighting != lighting || prevArke != arkeActive) {
        int const     bucket = (lighting == 0 && arkeActive) ? 3 : lighting;
        uint8_t const bit    = (bucket >= 0 && bucket <= 3) ? static_cast<uint8_t>(1u << bucket) : 0u;
        if (bit != 0) {
            gFirstDepthBucketMask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_acq_rel);
        }
    }
}

bool isD3D12Ready() {
    auto const ov = static_cast<BackendOverride>(gBackendOverride.load(std::memory_order_relaxed));
    if (ov == BackendOverride::ForceB1 || ov == BackendOverride::Off) return false;
    if (gPermanentFailure.load(std::memory_order_acquire)) return false;
    return gBgfxHooksInstalled.load(std::memory_order_acquire)
        && gComHooksInstalled.load(std::memory_order_acquire)
        && gActiveDevice.load(std::memory_order_acquire) != nullptr
        && gActiveSwapChain.load(std::memory_order_acquire) != nullptr
        && gDirectQueue.load(std::memory_order_acquire) != nullptr;
}

BackendOverride getBackendOverride() {
    return static_cast<BackendOverride>(gBackendOverride.load(std::memory_order_relaxed));
}

void setBackendOverride(BackendOverride mode) {
    gBackendOverride.store(static_cast<int>(mode), std::memory_order_release);
    if (mode == BackendOverride::Auto || mode == BackendOverride::ForceD3D12) {
        // Re-allow pass if user explicitly tests D3D12 again (unless COM hooks never installed).
    }
}

VisionOverride getVisionOverride() {
    return static_cast<VisionOverride>(gVisionOverride.load(std::memory_order_relaxed));
}

void setVisionOverride(VisionOverride mode) {
    gVisionOverride.store(static_cast<int>(mode), std::memory_order_release);
}

bool isThermalVisionOverride() {
    auto const mode = getVisionOverride();
    return mode == VisionOverride::ThermalWhiteHot || mode == VisionOverride::ThermalBlackHot
        || mode == VisionOverride::ThermalIronbow;
}

void setThermalDebugBox(bool enabled) {
    gThermalDebugBox.store(enabled, std::memory_order_release);
}

bool getThermalDebugBox() {
    return gThermalDebugBox.load(std::memory_order_acquire);
}

bool submitFrame(std::vector<DrawSlot>&& slots) {
    if (slots.empty() || !isD3D12Ready()) return false;

    size_t totalVerts = 0;
    for (auto const& s : slots) totalVerts += s.verts.size();
    bool const useFrameHook = gContextFrameHooked.load(std::memory_order_acquire);
    if (!gSubmitFrameLogged.exchange(true, std::memory_order_acq_rel)) {
        logger().info(
            "[scope-lens-d3d12] first-submitFrame slots={} verts={} frameHook={}",
            slots.size(),
            totalVerts,
            useFrameHook
        );
    }

    PendingFlipFrame payload;
    payload.slots    = std::move(slots);
    payload.lighting = gLightingMode.load(std::memory_order_relaxed);
    payload.arke     = gArkeActive.load(std::memory_order_relaxed);
    for (auto const& s : payload.slots) {
        if (s.mode == DrawMode::OpticalLens && s.visionMode >= 3) {
            payload.fullAds = s.fullAds;
            gThermalDepthGraceFrames.store(4, std::memory_order_release);
            if (s.entityProjY != 0.0f) {
                gThermalEntityProjY.store(s.entityProjY, std::memory_order_relaxed);
            }
            if (std::abs(s.fallbackProjP32) > 1e-6f) {
                gThermalFallbackP22.store(s.fallbackProjP22, std::memory_order_relaxed);
                gThermalFallbackP32.store(s.fallbackProjP32, std::memory_order_relaxed);
            }
            break;
        }
    }

    if (useFrameHook) {
        std::lock_guard lock(gStageMutex);
        gStagedMainFrame = std::move(payload);
    } else {
        static int kFallbackKey = 0;
        gFrameRing.publish(static_cast<void const*>(&kFallbackKey), std::move(payload));
    }
    gPublishCount.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool hasStagedFrame() {
    if (!isD3D12Ready() || !gContextFrameHooked.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(gStageMutex);
    return gStagedMainFrame.has_value() && !gStagedMainFrame->slots.empty();
}

bool appendPostHudSlots(std::vector<DrawSlot>&& slots) {
    if (slots.empty() || !isD3D12Ready() || !gContextFrameHooked.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(gStageMutex);
    if (!gStagedMainFrame || gStagedMainFrame->slots.empty()) return false;
    gStagedMainFrame->slots.reserve(gStagedMainFrame->slots.size() + slots.size());
    for (auto& s : slots) {
        if (s.verts.empty()) continue;
        s.stencilRef = 0;
        gStagedMainFrame->slots.push_back(std::move(s));
    }
    return true;
}

void registerFrameEndCallback(void (*fn)()) {
    gFrameEndCallback.store(fn, std::memory_order_release);
}

void requestDepthProbe() {
    gDepthProbeManual.store(true, std::memory_order_release);
    gThermalReadbackManual.store(true, std::memory_order_release);
    int const     lighting = gLightingMode.load(std::memory_order_relaxed);
    bool const    arke     = gArkeActive.load(std::memory_order_relaxed);
    int const     bucket   = (lighting == 0 && arke) ? 3 : lighting;
    uint8_t const bit      = (bucket >= 0 && bucket <= 3) ? static_cast<uint8_t>(1u << bucket) : 0u;
    if (bit != 0) {
        gFirstDepthBucketMask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_acq_rel);
    }
}

std::string statusSummary() {
    char const* ovName = "auto";
    switch (getBackendOverride()) {
    case BackendOverride::ForceD3D12: ovName = "d3d12"; break;
    case BackendOverride::ForceB1: ovName = "b1"; break;
    case BackendOverride::Off: ovName = "off"; break;
    default: break;
    }
    char const* visName = "auto";
    switch (getVisionOverride()) {
    case VisionOverride::Normal: visName = "normal"; break;
    case VisionOverride::Nvg: visName = "nvg"; break;
    case VisionOverride::Nvw: visName = "nvw"; break;
    case VisionOverride::ThermalWhiteHot: visName = "whitehot"; break;
    case VisionOverride::ThermalBlackHot: visName = "blackhot"; break;
    case VisionOverride::ThermalIronbow: visName = "ironbow"; break;
    default: break;
    }
    bool    cal   = false;
    int32_t delta = 0;
    {
        std::lock_guard lock(gSyncMetaMutex);
        cal   = gDeltaCalibrated;
        delta = gFrameDelta;
    }
    return fmt::format(
        "ready={} override={} vis={} fail={} bgfx={} frameHook={} cal={} delta={} com={} queue={} sc={} pub={} exact={} fallback={} presCalls={} passes={} lastBb={} lighting={} arke={} ({})",
        isD3D12Ready(),
        ovName,
        visName,
        gPermanentFailure.load(std::memory_order_relaxed),
        gBgfxHooksInstalled.load(std::memory_order_relaxed),
        gContextFrameHooked.load(std::memory_order_relaxed),
        cal,
        delta,
        gComHooksInstalled.load(std::memory_order_relaxed),
        gDirectQueue.load(std::memory_order_relaxed) != nullptr,
        gActiveSwapChain.load(std::memory_order_relaxed) != nullptr,
        gPublishCount.load(std::memory_order_relaxed),
        gExactHits.load(std::memory_order_relaxed),
        gFallbackHits.load(std::memory_order_relaxed),
        gPresentHookCalls.load(std::memory_order_relaxed),
        gPassCount.load(std::memory_order_relaxed),
        gLastConsumedBbIdx.load(std::memory_order_relaxed),
        gLightingMode.load(std::memory_order_relaxed),
        gArkeActive.load(std::memory_order_relaxed),
        core::backendDiag()
    );
}

} // namespace tacz::client::scopelens
