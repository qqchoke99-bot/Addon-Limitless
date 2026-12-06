#pragma once

#include <cstdint>
#include <span>
#include <string>

#include "client/render/ScopeLensD3D12.h"

namespace tacz::client::scopelens::core {

using ExecCmdListsFn      = void(__stdcall*)(void* queue, uint32_t numLists, void* const* lists);
using CoreBarrierFn       = void(__stdcall*)(void* cmdList, uint32_t numBarriers, void const* pBarriers);

struct WorldDepthFrameInfo {
    bool     depthValid           = false;
    bool     alreadyCopiedInClear = false;
    bool     fullAds              = false;
    bool     forceReadback        = false;
    void*    srcResPtr            = nullptr;
    uint32_t srcStatePlane0       = 0x10; // D3D12_RESOURCE_STATE_DEPTH_WRITE
    uint32_t srcStatePlane1       = 0x10;
    uint32_t srcW                 = 0;
    uint32_t srcH                 = 0;
    int      srcFmt               = 0;
    uint32_t srcSamples           = 1;
    uint32_t srcQuality           = 0;
    float    signedP22            = 0.0f;
    float    signedP32            = 0.0f;
    float    minValidSceneZ       = 0.0f;
    bool     flipDepthY           = false;
    int      diagBucket           = 0;
};

struct PassResult {
    bool        drawn       = false;
    uint32_t    bbIdx       = 0;
    uint32_t    width       = 0;
    uint32_t    height      = 0;
    int         format      = 0;
    uint32_t    slots       = 0;
    uint32_t    verts       = 0;
    uint64_t    firstTexKey = 0;
    std::string thermalDiag;
    std::string thermalDiagDetail;
    std::string thermalDiagBmpPath;
    std::string error;
};

bool queryComHookTargets(
    void*        devicePtr,
    void*        swapChainPtr,
    void*&       outExecCmdLists,
    void*&       outPresent,
    void*&       outPresent1,
    void*&       outDevCreateDsv,
    void*&       outCmdDrawInstanced,
    void*&       outCmdDrawIndexed,
    void*&       outCmdResourceBarrier,
    void*&       outCmdOMSetRT,
    void*&       outCmdClearDsv,
    void*&       outCmdCopyResource,
    std::string& outErr
);

bool     isDirectCommandQueue(void* queuePtr);
uint32_t getCurrentBackBufferIndex(void* swapChainPtr);
uint64_t getDsvHeapStartPtr(void* dsvHeapPtr);
uint32_t getDsvDescriptorIncrement(void* devicePtr);
bool     isSupportedDepthFormat(int fmt);
bool     depthFormatHasStencil(int fmt);
bool     queryResourceDesc(
    void*     resourcePtr,
    uint64_t& outW,
    uint32_t& outH,
    int&      outFmt,
    uint32_t& outSamples,
    uint32_t& outQuality,
    uint32_t& outFlags
);

void* prepareWorldDepthCopyForClear(void* devicePtr, void* directQueuePtr, void* srcResPtr);
void  recordDepthCopyBeforeClear(void* cmdListPtr, void* dstCopyPtr, void* srcDepthPtr, CoreBarrierFn origBarrier);
void  recordDepthCopyFromCopySource(void* cmdListPtr, void* dstCopyPtr, void* srcDepthPtr);

PassResult renderPass(
    void*                       devicePtr,
    void*                       swapChainPtr,
    void*                       directQueuePtr,
    ExecCmdListsFn              origExecCmdLists,
    std::span<DrawSlot const>   slots,
    WorldDepthFrameInfo const&  worldDepth
);

void onPreReset(void* directQueuePtr, bool swapChainReset);
void onWorldRelease();
void onShutdown(void* directQueuePtr);
std::string backendDiag();

} // namespace tacz::client::scopelens::core
