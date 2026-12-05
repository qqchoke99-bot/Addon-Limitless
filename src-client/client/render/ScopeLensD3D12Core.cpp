#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "client/render/ScopeLensD3D12Core.h"
#include "model/ScopeLensPass.h"

namespace tacz::client::scopelens::core {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint32_t kFrameSlots          = 3;
constexpr uint32_t kSceneCopySrvSlot    = 0;
constexpr uint32_t kThermalMaskSrvSlot  = 1;
constexpr uint32_t kWorldDepthSrvSlot   = 2;
constexpr uint32_t kWorldDepthMsSrvSlot = 3;
constexpr uint32_t kFirstCachedSrvSlot  = 4;
constexpr uint32_t kMaxSrvSlots         = 512;
constexpr uint32_t kMaxRtvSlots         = 5;
constexpr uint32_t kThermalMaskRtvSlot  = 4;
constexpr uint32_t kMaxVerticesPerPass  = 131072;
constexpr size_t   kVbBytes             = sizeof(model::scope::ScopeLensClipVertex) * kMaxVerticesPerPass;

using PfnD3D12SerializeRootSignature = HRESULT(WINAPI*)(
    D3D12_ROOT_SIGNATURE_DESC const* pRootSignature,
    D3D_ROOT_SIGNATURE_VERSION       Version,
    ID3DBlob**                       ppBlob,
    ID3DBlob**                       ppErrorBlob
);

using PfnD3DCompile = HRESULT(WINAPI*)(
    LPCVOID               pSrcData,
    SIZE_T                SrcDataSize,
    LPCSTR                pSourceName,
    D3D_SHADER_MACRO const* pDefines,
    ID3DInclude*          pInclude,
    LPCSTR                pEntrypoint,
    LPCSTR                pTarget,
    UINT                  Flags1,
    UINT                  Flags2,
    ID3DBlob**            ppCode,
    ID3DBlob**            ppErrorMsgs
);

struct FrameSlotState {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Resource>         vbUpload;
    uint8_t*                       vbMapped   = nullptr;
    uint64_t                       fenceValue = 0;
};

struct CachedTexture {
    ComPtr<ID3D12Resource> resource;
    uint32_t               srvSlot  = 0;
    uint64_t               lastUsed = 0;
};

struct PendingStaging {
    ComPtr<ID3D12Resource> buffer;
    uint64_t               fenceValue = 0;
};

struct BackendState {
    std::mutex mutex;

    ID3D12Device*             boundDevice    = nullptr;
    ComPtr<ID3D12Device>      device;
    ComPtr<ID3D12Fence>       fence;
    HANDLE                    fenceEvent     = nullptr;
    uint64_t                  nextFenceValue = 1;
    uint64_t                  lastSubmittedFence = 0;
    uint32_t                  frameIndex     = 0;
    std::array<FrameSlotState, kFrameSlots> frames{};

    ComPtr<ID3D12GraphicsCommandList> cmdList;
    ComPtr<ID3D12DescriptorHeap>      rtvHeap;
    ComPtr<ID3D12DescriptorHeap>      srvHeap;
    ComPtr<ID3D12DescriptorHeap>      dsvHeap;
    uint32_t                          rtvInc = 0;
    uint32_t                          srvInc = 0;

    std::array<void const*, kMaxRtvSlots> cachedRtvPtr{};
    std::array<DXGI_FORMAT, kMaxRtvSlots> cachedRtvFmt{};

    ComPtr<ID3DBlob>                             vsBlob;
    ComPtr<ID3DBlob>                             vsDepthBlob;
    ComPtr<ID3DBlob>                             vsThermalBlob;
    ComPtr<ID3DBlob>                             psBlob;
    ComPtr<ID3DBlob>                             psOpticalBlob;
    ComPtr<ID3DBlob>                             psReticleBlob;
    ComPtr<ID3DBlob>                             psDepthCutoutBlob;
    ComPtr<ID3DBlob>                             psMaskNoopBlob;
    ComPtr<ID3DBlob>                             psThermalWhiteBlob;
    ComPtr<ID3DBlob>                             psThermalMaskBlob;
    ComPtr<ID3DBlob>                             psThermalMaskMsBlob;
    ComPtr<ID3D12RootSignature>                  rootSig;
    std::unordered_map<int, ComPtr<ID3D12PipelineState>> psoByFmt;

    ComPtr<ID3D12Resource>                       sceneCopy;
    uint32_t                                     sceneCopyWidth  = 0;
    uint32_t                                     sceneCopyHeight = 0;
    DXGI_FORMAT                                  sceneCopyFormat = DXGI_FORMAT_UNKNOWN;
    D3D12_RESOURCE_STATES                        sceneCopyState  = D3D12_RESOURCE_STATE_COPY_DEST;

    ComPtr<ID3D12Resource>                       thermalMask;
    uint32_t                                     thermalWidth              = 0;
    uint32_t                                     thermalHeight             = 0;
    D3D12_RESOURCE_STATES                        thermalState              = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    uint8_t                                      thermalReadbackBucketMask = 0;

    ComPtr<ID3D12Resource>                       worldDepthCopy;
    uint32_t                                     worldDepthW       = 0;
    uint32_t                                     worldDepthH       = 0;
    int                                          worldDepthSrcFmt  = 0;
    DXGI_FORMAT                                  worldDepthCopyFmt = DXGI_FORMAT_UNKNOWN;
    uint32_t                                     worldDepthSamples = 1;
    uint32_t                                     worldDepthQuality = 0;

    ComPtr<ID3D12Resource>                       depthStencil;
    uint32_t                                     dsvWidth        = 0;
    uint32_t                                     dsvHeight       = 0;

    std::unordered_map<uint64_t, CachedTexture> textures;
    std::array<bool, kMaxSrvSlots>              srvUsed{};
    uint64_t                                    texUseSeq            = 0;
    bool                                        pendingClearTextures = false;
    std::vector<PendingStaging>                 pendingStaging;

    HMODULE d3dCompilerMod = nullptr;
};

BackendState& state() {
    static BackendState s;
    return s;
}

std::string hrMsg(char const* what, HRESULT hr) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s (hr=0x%08X)", what, static_cast<unsigned>(hr));
    return std::string(buf);
}

DXGI_FORMAT toValidRtvFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return fmt;
    }
}

bool resolveDepthFormats(int rawFmt, DXGI_FORMAT& copyFmt, DXGI_FORMAT& srvFmt, bool& hasStencil) {
    switch (rawFmt) {
    case 44: // DXGI_FORMAT_R24G8_TYPELESS
    case 45: // DXGI_FORMAT_D24_UNORM_S8_UINT
        copyFmt    = DXGI_FORMAT_R24G8_TYPELESS;
        srvFmt     = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        hasStencil = true;
        return true;
    case 39: // DXGI_FORMAT_R32_TYPELESS
    case 40: // DXGI_FORMAT_D32_FLOAT
        copyFmt    = DXGI_FORMAT_R32_TYPELESS;
        srvFmt     = DXGI_FORMAT_R32_FLOAT;
        hasStencil = false;
        return true;
    case 19: // DXGI_FORMAT_R32G8X24_TYPELESS
    case 20: // DXGI_FORMAT_D32_FLOAT_S8X24_UINT
        copyFmt    = DXGI_FORMAT_R32G8X24_TYPELESS;
        srvFmt     = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        hasStencil = true;
        return true;
    case 53: // DXGI_FORMAT_R16_TYPELESS
    case 55: // DXGI_FORMAT_D16_UNORM
        copyFmt    = DXGI_FORMAT_R16_TYPELESS;
        srvFmt     = DXGI_FORMAT_R16_UNORM;
        hasStencil = false;
        return true;
    default:
        copyFmt    = DXGI_FORMAT_UNKNOWN;
        srvFmt     = DXGI_FORMAT_UNKNOWN;
        hasStencil = false;
        return false;
    }
}

void writeNullDepthSrvsLocked(BackendState& s, DXGI_FORMAT fmt2d, DXGI_FORMAT fmtMs) {
    if (!s.device || !s.srvHeap) return;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu2 = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpu2.ptr += static_cast<SIZE_T>(kWorldDepthSrvSlot) * s.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv2{};
    srv2.Format                  = fmt2d;
    srv2.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv2.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv2.Texture2D.MipLevels     = 1;
    s.device->CreateShaderResourceView(nullptr, &srv2, cpu2);

    D3D12_CPU_DESCRIPTOR_HANDLE cpu3 = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpu3.ptr += static_cast<SIZE_T>(kWorldDepthMsSrvSlot) * s.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv3{};
    srv3.Format                  = fmtMs;
    srv3.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2DMS;
    srv3.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    s.device->CreateShaderResourceView(nullptr, &srv3, cpu3);
}

void markReservedSrvSlots(BackendState& s) {
    s.srvUsed.fill(false);
    s.srvUsed[kSceneCopySrvSlot]    = true;
    s.srvUsed[kThermalMaskSrvSlot]  = true;
    s.srvUsed[kWorldDepthSrvSlot]   = true;
    s.srvUsed[kWorldDepthMsSrvSlot] = true;
}

void releaseDeviceResourcesLocked(BackendState& s) {
    s.textures.clear();
    s.srvUsed.fill(false);
    s.depthStencil.Reset();
    s.dsvWidth        = 0;
    s.dsvHeight       = 0;
    s.worldDepthCopy.Reset();
    s.worldDepthW       = 0;
    s.worldDepthH       = 0;
    s.worldDepthSrcFmt  = 0;
    s.worldDepthCopyFmt = DXGI_FORMAT_UNKNOWN;
    s.worldDepthSamples = 1;
    s.worldDepthQuality = 0;
    s.thermalMask.Reset();
    s.thermalWidth              = 0;
    s.thermalHeight             = 0;
    s.thermalState              = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    s.thermalReadbackBucketMask = 0;
    s.sceneCopy.Reset();
    s.sceneCopyWidth  = 0;
    s.sceneCopyHeight = 0;
    s.sceneCopyFormat = DXGI_FORMAT_UNKNOWN;
    s.sceneCopyState  = D3D12_RESOURCE_STATE_COPY_DEST;
    s.pendingStaging.clear();
    s.psoByFmt.clear();
    s.rootSig.Reset();
    s.cmdList.Reset();
    s.dsvHeap.Reset();
    s.srvHeap.Reset();
    s.rtvHeap.Reset();
    s.cachedRtvPtr.fill(nullptr);
    s.cachedRtvFmt.fill(DXGI_FORMAT_UNKNOWN);
    for (auto& f : s.frames) {
        if (f.vbUpload && f.vbMapped) {
            f.vbUpload->Unmap(0, nullptr);
            f.vbMapped = nullptr;
        }
        f.vbUpload.Reset();
        f.allocator.Reset();
        f.fenceValue = 0;
    }
    s.fence.Reset();
    if (s.fenceEvent) {
        CloseHandle(s.fenceEvent);
        s.fenceEvent = nullptr;
    }
    s.device.Reset();
    s.boundDevice        = nullptr;
    s.nextFenceValue     = 1;
    s.lastSubmittedFence = 0;
    s.frameIndex         = 0;
    s.pendingClearTextures = false;
}

void waitFenceValueLocked(BackendState& s, uint64_t val) {
    if (!s.fence || val == 0) return;
    if (s.fence->GetCompletedValue() >= val) return;
    if (s.fenceEvent) {
        s.fence->SetEventOnCompletion(val, s.fenceEvent);
        WaitForSingleObject(s.fenceEvent, 2000);
    }
}

void drainQueueLocked(BackendState& s, ID3D12CommandQueue* queue) {
    if (!queue || !s.fence) return;
    uint64_t const val = s.nextFenceValue++;
    if (SUCCEEDED(queue->Signal(s.fence.Get(), val))) {
        s.lastSubmittedFence = val;
        waitFenceValueLocked(s, val);
    }
    s.pendingStaging.clear();
}

bool ensureCompiledShadersLocked(BackendState& s, std::string& outErr) {
    if (s.vsBlob && s.vsDepthBlob && s.vsThermalBlob && s.psBlob && s.psOpticalBlob && s.psReticleBlob
        && s.psDepthCutoutBlob && s.psMaskNoopBlob && s.psThermalWhiteBlob && s.psThermalMaskBlob
        && s.psThermalMaskMsBlob) {
        return true;
    }
    if (!s.d3dCompilerMod) {
        s.d3dCompilerMod = GetModuleHandleW(L"d3dcompiler_47.dll");
        if (!s.d3dCompilerMod) {
            s.d3dCompilerMod = LoadLibraryW(L"d3dcompiler_47.dll");
        }
    }
    if (!s.d3dCompilerMod) {
        outErr = "LoadLibrary(d3dcompiler_47.dll) failed";
        return false;
    }
    auto* pD3DCompile = reinterpret_cast<PfnD3DCompile>(GetProcAddress(s.d3dCompilerMod, "D3DCompile"));
    if (!pD3DCompile) {
        outErr = "D3DCompile symbol not found";
        return false;
    }

    auto compileStage = [&](char const* entry, char const* target, ComPtr<ID3DBlob>& outBlob) -> bool {
        ComPtr<ID3DBlob> errBlob;
        HRESULT const    hr = pD3DCompile(
            model::scope::kScopeLensHlsl,
            std::strlen(model::scope::kScopeLensHlsl),
            "scope_lens.hlsl",
            nullptr,
            nullptr,
            entry,
            target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0,
            &outBlob,
            &errBlob
        );
        if (FAILED(hr) || !outBlob) {
            std::string detail = errBlob ? std::string(
                static_cast<char const*>(errBlob->GetBufferPointer()),
                errBlob->GetBufferSize()
            ) : std::string();
            outErr = hrMsg(entry, hr) + (detail.empty() ? std::string() : (": " + detail));
            return false;
        }
        return true;
    };

    if (!s.vsBlob && !compileStage("VSMain", "vs_5_0", s.vsBlob)) return false;
    if (!s.vsDepthBlob && !compileStage("VSMainDepth", "vs_5_0", s.vsDepthBlob)) return false;
    if (!s.vsThermalBlob && !compileStage("VSMainThermal", "vs_5_0", s.vsThermalBlob)) return false;
    if (!s.psBlob && !compileStage("PSMain", "ps_5_0", s.psBlob)) return false;
    if (!s.psOpticalBlob && !compileStage("PSOpticalLens", "ps_5_0", s.psOpticalBlob)) return false;
    if (!s.psReticleBlob && !compileStage("PSReticle", "ps_5_0", s.psReticleBlob)) return false;
    if (!s.psDepthCutoutBlob && !compileStage("PSAlphaCutoutDepth", "ps_5_0", s.psDepthCutoutBlob)) return false;
    if (!s.psMaskNoopBlob && !compileStage("PSMaskNoop", "ps_5_0", s.psMaskNoopBlob)) return false;
    if (!s.psThermalWhiteBlob && !compileStage("PSThermalWhite", "ps_5_0", s.psThermalWhiteBlob)) return false;
    if (!s.psThermalMaskBlob && !compileStage("PSThermalMask", "ps_5_0", s.psThermalMaskBlob)) return false;
    if (!s.psThermalMaskMsBlob && !compileStage("PSThermalMaskMS", "ps_5_0", s.psThermalMaskMsBlob)) return false;
    return true;
}

bool ensureDeviceObjectsLocked(BackendState& s, ID3D12Device* devPtr, std::string& outErr) {
    if (!devPtr) {
        outErr = "null device";
        return false;
    }
    if (s.boundDevice == devPtr && s.device && s.fence && s.cmdList && s.rootSig && s.rtvHeap && s.srvHeap
        && s.dsvHeap) {
        return true;
    }
    if (s.boundDevice != devPtr) {
        releaseDeviceResourcesLocked(s);
    }

    if (!ensureCompiledShadersLocked(s, outErr)) return false;

    s.device      = devPtr;
    s.boundDevice = devPtr;

    HRESULT hr = s.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence));
    if (FAILED(hr)) {
        outErr = hrMsg("CreateFence", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }
    s.fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!s.fenceEvent) {
        outErr = "CreateEventW failed";
        releaseDeviceResourcesLocked(s);
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.NumDescriptors = kMaxRtvSlots;
    rtvDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hr                     = s.device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&s.rtvHeap));
    if (FAILED(hr)) {
        outErr = hrMsg("CreateDescriptorHeap(RTV)", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }
    s.rtvInc = s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.NumDescriptors = kMaxSrvSlots;
    srvDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr                     = s.device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&s.srvHeap));
    if (FAILED(hr)) {
        outErr = hrMsg("CreateDescriptorHeap(SRV)", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }
    s.srvInc = s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    markReservedSrvSlots(s);
    writeNullDepthSrvsLocked(s, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS);

    D3D12_DESCRIPTOR_HEAP_DESC dsvDesc{};
    dsvDesc.NumDescriptors = 1;
    dsvDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hr                     = s.device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&s.dsvHeap));
    if (FAILED(hr)) {
        outErr = hrMsg("CreateDescriptorHeap(DSV)", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }

    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC vbDesc{};
    vbDesc.Dimension          = D3D12_RESOURCE_DIMENSION_BUFFER;
    vbDesc.Width              = kVbBytes;
    vbDesc.Height             = 1;
    vbDesc.DepthOrArraySize   = 1;
    vbDesc.MipLevels          = 1;
    vbDesc.SampleDesc.Count   = 1;
    vbDesc.Layout             = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    for (uint32_t i = 0; i < kFrameSlots; ++i) {
        hr = s.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.frames[i].allocator));
        if (FAILED(hr)) {
            outErr = hrMsg("CreateCommandAllocator", hr);
            releaseDeviceResourcesLocked(s);
            return false;
        }
        hr = s.device->CreateCommittedResource(
            &uploadHeap,
            D3D12_HEAP_FLAG_NONE,
            &vbDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr,
            IID_PPV_ARGS(&s.frames[i].vbUpload)
        );
        if (FAILED(hr)) {
            outErr = hrMsg("CreateCommittedResource(VB)", hr);
            releaseDeviceResourcesLocked(s);
            return false;
        }
        D3D12_RANGE readRange{0, 0};
        void*       mapped = nullptr;
        hr                 = s.frames[i].vbUpload->Map(0, &readRange, &mapped);
        if (FAILED(hr) || !mapped) {
            outErr = hrMsg("Map(VB)", hr);
            releaseDeviceResourcesLocked(s);
            return false;
        }
        s.frames[i].vbMapped = static_cast<uint8_t*>(mapped);
    }

    hr = s.device->CreateCommandList(
        0,
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        s.frames[0].allocator.Get(),
        nullptr,
        IID_PPV_ARGS(&s.cmdList)
    );
    if (FAILED(hr)) {
        outErr = hrMsg("CreateCommandList", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }
    s.cmdList->Close();

    D3D12_DESCRIPTOR_RANGE srvRangeAux{};
    srvRangeAux.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRangeAux.NumDescriptors                    = 1;
    srvRangeAux.BaseShaderRegister                = 0;
    srvRangeAux.RegisterSpace                     = 0;
    srvRangeAux.OffsetInDescriptorsFromTableStart = 0;

    D3D12_DESCRIPTOR_RANGE srvRangeScene{};
    srvRangeScene.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRangeScene.NumDescriptors                    = 4;
    srvRangeScene.BaseShaderRegister                = 1;
    srvRangeScene.RegisterSpace                     = 0;
    srvRangeScene.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER rootParams[3]{};
    rootParams[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rootParams[0].Constants.ShaderRegister = 0;
    rootParams[0].Constants.RegisterSpace  = 0;
    rootParams[0].Constants.Num32BitValues = 16;
    rootParams[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;

    rootParams[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[1].DescriptorTable.NumDescriptorRanges = 1;
    rootParams[1].DescriptorTable.pDescriptorRanges   = &srvRangeAux;
    rootParams[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

    rootParams[2].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[2].DescriptorTable.NumDescriptorRanges = 1;
    rootParams[2].DescriptorTable.pDescriptorRanges   = &srvRangeScene;
    rootParams[2].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    samplers[0].Filter           = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplers[0].AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].ComparisonFunc   = D3D12_COMPARISON_FUNC_NEVER;
    samplers[0].MaxLOD           = D3D12_FLOAT32_MAX;
    samplers[0].ShaderRegister   = 0;
    samplers[0].RegisterSpace    = 0;
    samplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    samplers[1].Filter           = D3D12_FILTER_MIN_MAG_MIP_POINT;
    samplers[1].AddressU         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[1].AddressV         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[1].AddressW         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[1].ComparisonFunc   = D3D12_COMPARISON_FUNC_NEVER;
    samplers[1].MaxLOD           = D3D12_FLOAT32_MAX;
    samplers[1].ShaderRegister   = 1;
    samplers[1].RegisterSpace    = 0;
    samplers[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters     = 3;
    rsDesc.pParameters       = rootParams;
    rsDesc.NumStaticSamplers = 2;
    rsDesc.pStaticSamplers   = samplers;
    rsDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    HMODULE d3d12Mod = GetModuleHandleW(L"d3d12.dll");
    if (!d3d12Mod) d3d12Mod = LoadLibraryW(L"d3d12.dll");
    auto* pSerialize = d3d12Mod
        ? reinterpret_cast<PfnD3D12SerializeRootSignature>(GetProcAddress(d3d12Mod, "D3D12SerializeRootSignature"))
        : nullptr;
    if (!pSerialize) {
        outErr = "D3D12SerializeRootSignature not found";
        releaseDeviceResourcesLocked(s);
        return false;
    }

    ComPtr<ID3DBlob> rsBlob;
    ComPtr<ID3DBlob> rsErr;
    hr = pSerialize(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr);
    if (FAILED(hr) || !rsBlob) {
        outErr = hrMsg("SerializeRootSignature", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }
    hr = s.device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&s.rootSig));
    if (FAILED(hr)) {
        outErr = hrMsg("CreateRootSignature", hr);
        releaseDeviceResourcesLocked(s);
        return false;
    }

    return true;
}

ID3D12PipelineState* ensurePsoLocked(
    BackendState& s,
    DXGI_FORMAT   rtvFmt,
    DrawMode      mode,
    bool          hasDsv,
    bool          useStencil,
    bool          hasAlphaTex,
    bool          depthMsaa,
    std::string&  outErr
) {
    int const key = (static_cast<int>(rtvFmt) << 7)
                  | ((static_cast<int>(mode) & 7) << 4)
                  | (depthMsaa ? 8 : 0)
                  | (hasDsv ? 4 : 0)
                  | (useStencil ? 2 : 0)
                  | (hasAlphaTex ? 1 : 0);
    if (auto it = s.psoByFmt.find(key); it != s.psoByFmt.end() && it->second) {
        return it->second.Get();
    }

    D3D12_INPUT_ELEMENT_DESC const elems[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = s.rootSig.Get();
    psoDesc.InputLayout    = {elems, 2};

    psoDesc.BlendState.AlphaToCoverageEnable  = FALSE;
    psoDesc.BlendState.IndependentBlendEnable = FALSE;
    auto& rt0                                 = psoDesc.BlendState.RenderTarget[0];
    rt0.LogicOpEnable                         = FALSE;

    psoDesc.SampleMask                    = UINT_MAX;
    psoDesc.RasterizerState.FillMode      = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode      = D3D12_CULL_MODE_NONE;
    psoDesc.PrimitiveTopologyType         = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets              = 1;
    psoDesc.RTVFormats[0]                 = rtvFmt;
    psoDesc.DSVFormat                     = hasDsv ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
    psoDesc.SampleDesc.Count              = 1;

    if (mode == DrawMode::RingDepthMask) {
        psoDesc.VS                            = {s.vsDepthBlob->GetBufferPointer(), s.vsDepthBlob->GetBufferSize()};
        psoDesc.PS                            = hasAlphaTex
            ? D3D12_SHADER_BYTECODE{s.psDepthCutoutBlob->GetBufferPointer(), s.psDepthCutoutBlob->GetBufferSize()}
            : D3D12_SHADER_BYTECODE{s.psMaskNoopBlob->GetBufferPointer(), s.psMaskNoopBlob->GetBufferSize()};
        rt0.BlendEnable                       = FALSE;
        rt0.RenderTargetWriteMask             = 0;
        psoDesc.RasterizerState.DepthClipEnable = TRUE;
        psoDesc.DepthStencilState.DepthEnable   = TRUE;
        psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        psoDesc.DepthStencilState.DepthFunc     = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        psoDesc.DepthStencilState.StencilEnable = FALSE;
    } else if (mode == DrawMode::OcularStencilMask) {
        psoDesc.VS                            = {s.vsDepthBlob->GetBufferPointer(), s.vsDepthBlob->GetBufferSize()};
        psoDesc.PS                            = {s.psMaskNoopBlob->GetBufferPointer(), s.psMaskNoopBlob->GetBufferSize()};
        rt0.BlendEnable                       = FALSE;
        rt0.RenderTargetWriteMask             = 0;
        psoDesc.RasterizerState.DepthClipEnable = TRUE;
        psoDesc.DepthStencilState.DepthEnable   = TRUE;
        psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        psoDesc.DepthStencilState.DepthFunc     = D3D12_COMPARISON_FUNC_LESS;
        psoDesc.DepthStencilState.StencilEnable = TRUE;
        psoDesc.DepthStencilState.StencilReadMask  = 0xFF;
        psoDesc.DepthStencilState.StencilWriteMask = 0xFF;
        psoDesc.DepthStencilState.FrontFace        = {
            D3D12_STENCIL_OP_KEEP,
            D3D12_STENCIL_OP_KEEP,
            D3D12_STENCIL_OP_REPLACE,
            D3D12_COMPARISON_FUNC_ALWAYS
        };
        psoDesc.DepthStencilState.BackFace = psoDesc.DepthStencilState.FrontFace;
    } else if (mode == DrawMode::ThermalEntityMask) {
        psoDesc.VS                            = {s.vsThermalBlob->GetBufferPointer(), s.vsThermalBlob->GetBufferSize()};
        psoDesc.PS                            = depthMsaa
            ? D3D12_SHADER_BYTECODE{s.psThermalMaskMsBlob->GetBufferPointer(), s.psThermalMaskMsBlob->GetBufferSize()}
            : D3D12_SHADER_BYTECODE{s.psThermalMaskBlob->GetBufferPointer(), s.psThermalMaskBlob->GetBufferSize()};
        rt0.BlendEnable                       = FALSE;
        rt0.RenderTargetWriteMask             = D3D12_COLOR_WRITE_ENABLE_ALL;
        psoDesc.DSVFormat                     = DXGI_FORMAT_UNKNOWN;
        psoDesc.RasterizerState.DepthClipEnable = TRUE;
        psoDesc.DepthStencilState.DepthEnable   = FALSE;
        psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        psoDesc.DepthStencilState.StencilEnable = FALSE;
    } else {
        psoDesc.VS = {s.vsBlob->GetBufferPointer(), s.vsBlob->GetBufferSize()};
        if (mode == DrawMode::OpticalLens) {
            psoDesc.PS = {s.psOpticalBlob->GetBufferPointer(), s.psOpticalBlob->GetBufferSize()};
            rt0.BlendEnable = FALSE;
        } else if (mode == DrawMode::ReticleAlpha) {
            psoDesc.PS = {s.psReticleBlob->GetBufferPointer(), s.psReticleBlob->GetBufferSize()};
            rt0.BlendEnable    = TRUE;
            rt0.SrcBlend       = D3D12_BLEND_SRC_ALPHA;
            rt0.DestBlend      = D3D12_BLEND_INV_SRC_ALPHA;
            rt0.BlendOp        = D3D12_BLEND_OP_ADD;
            rt0.SrcBlendAlpha  = D3D12_BLEND_ZERO;
            rt0.DestBlendAlpha = D3D12_BLEND_ONE;
            rt0.BlendOpAlpha   = D3D12_BLEND_OP_ADD;
        } else {
            psoDesc.PS = {s.psBlob->GetBufferPointer(), s.psBlob->GetBufferSize()};
            rt0.BlendEnable    = TRUE;
            rt0.SrcBlend       = D3D12_BLEND_DEST_COLOR;
            rt0.DestBlend      = D3D12_BLEND_ZERO;
            rt0.BlendOp        = D3D12_BLEND_OP_ADD;
            rt0.SrcBlendAlpha  = D3D12_BLEND_ZERO;
            rt0.DestBlendAlpha = D3D12_BLEND_ONE;
            rt0.BlendOpAlpha   = D3D12_BLEND_OP_ADD;
        }
        rt0.RenderTargetWriteMask             = D3D12_COLOR_WRITE_ENABLE_ALL;
        psoDesc.RasterizerState.DepthClipEnable = FALSE;
        psoDesc.DepthStencilState.DepthEnable   = FALSE;
        psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        if (useStencil) {
            psoDesc.DepthStencilState.StencilEnable    = TRUE;
            psoDesc.DepthStencilState.StencilReadMask  = 0xFF;
            psoDesc.DepthStencilState.StencilWriteMask = 0x00;
            psoDesc.DepthStencilState.FrontFace        = {
                D3D12_STENCIL_OP_KEEP,
                D3D12_STENCIL_OP_KEEP,
                D3D12_STENCIL_OP_KEEP,
                D3D12_COMPARISON_FUNC_EQUAL
            };
            psoDesc.DepthStencilState.BackFace = psoDesc.DepthStencilState.FrontFace;
        } else {
            psoDesc.DepthStencilState.StencilEnable = FALSE;
        }
    }

    ComPtr<ID3D12PipelineState> pso;
    HRESULT const hr = s.device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso));
    if (FAILED(hr) || !pso) {
        outErr = hrMsg("CreateGraphicsPipelineState", hr);
        return nullptr;
    }
    s.psoByFmt.emplace(key, pso);
    return pso.Get();
}

bool ensureDepthStencilLocked(
    BackendState&       s,
    ID3D12CommandQueue* queue,
    uint32_t            w,
    uint32_t            h,
    std::string&        outErr
) {
    if (s.depthStencil && s.dsvWidth == w && s.dsvHeight == h) {
        return true;
    }
    if (s.depthStencil) {
        drainQueueLocked(s, queue);
        s.depthStencil.Reset();
        s.dsvWidth  = 0;
        s.dsvHeight = 0;
    }

    D3D12_RESOURCE_DESC dsDesc{};
    dsDesc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    dsDesc.Width              = w;
    dsDesc.Height             = h;
    dsDesc.DepthOrArraySize   = 1;
    dsDesc.MipLevels          = 1;
    dsDesc.Format             = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dsDesc.SampleDesc.Count   = 1;
    dsDesc.SampleDesc.Quality = 0;
    dsDesc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    dsDesc.Flags              = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format               = DXGI_FORMAT_D24_UNORM_S8_UINT;
    clearVal.DepthStencil.Depth   = 1.0f;
    clearVal.DepthStencil.Stencil = 0;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    HRESULT const hr = s.device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &dsDesc,
        D3D12_RESOURCE_STATE_DEPTH_WRITE,
        &clearVal,
        IID_PPV_ARGS(&s.depthStencil)
    );
    if (FAILED(hr) || !s.depthStencil) {
        outErr = hrMsg("CreateCommittedResource(DepthStencil)", hr);
        return false;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvView{};
    dsvView.Format        = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dsvView.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    s.device->CreateDepthStencilView(
        s.depthStencil.Get(),
        &dsvView,
        s.dsvHeap->GetCPUDescriptorHandleForHeapStart()
    );

    s.dsvWidth  = w;
    s.dsvHeight = h;
    return true;
}

bool ensureSceneCopyLocked(
    BackendState&             s,
    ID3D12CommandQueue*       queue,
    D3D12_RESOURCE_DESC const& bbDesc,
    std::string&              outErr
) {
    uint32_t const w = static_cast<uint32_t>(bbDesc.Width);
    uint32_t const h = bbDesc.Height;
    if (s.sceneCopy && s.sceneCopyWidth == w && s.sceneCopyHeight == h && s.sceneCopyFormat == bbDesc.Format) {
        return true;
    }
    if (s.sceneCopy) {
        drainQueueLocked(s, queue);
        s.sceneCopy.Reset();
        s.sceneCopyWidth  = 0;
        s.sceneCopyHeight = 0;
        s.sceneCopyFormat = DXGI_FORMAT_UNKNOWN;
        s.sceneCopyState  = D3D12_RESOURCE_STATE_COPY_DEST;
    }

    D3D12_RESOURCE_DESC copyDesc{};
    copyDesc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    copyDesc.Width              = bbDesc.Width;
    copyDesc.Height             = bbDesc.Height;
    copyDesc.DepthOrArraySize   = 1;
    copyDesc.MipLevels          = 1;
    copyDesc.Format             = bbDesc.Format;
    copyDesc.SampleDesc.Count   = 1;
    copyDesc.SampleDesc.Quality = 0;
    copyDesc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    copyDesc.Flags              = D3D12_RESOURCE_FLAG_NONE;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    HRESULT const hr = s.device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &copyDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&s.sceneCopy)
    );
    if (FAILED(hr) || !s.sceneCopy) {
        outErr = hrMsg("CreateCommittedResource(SceneCopy)", hr);
        return false;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpuHandle.ptr += static_cast<SIZE_T>(kSceneCopySrvSlot) * s.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvView{};
    srvView.Format                  = toValidRtvFormat(bbDesc.Format);
    srvView.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvView.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvView.Texture2D.MipLevels     = 1;
    s.device->CreateShaderResourceView(s.sceneCopy.Get(), &srvView, cpuHandle);

    s.srvUsed[kSceneCopySrvSlot] = true;
    s.sceneCopyWidth             = w;
    s.sceneCopyHeight            = h;
    s.sceneCopyFormat            = bbDesc.Format;
    s.sceneCopyState             = D3D12_RESOURCE_STATE_COPY_DEST;
    return true;
}

bool ensureThermalMaskLocked(
    BackendState&       s,
    ID3D12CommandQueue* queue,
    uint32_t            w,
    uint32_t            h,
    std::string&        outErr
) {
    if (s.thermalMask && s.thermalWidth == w && s.thermalHeight == h) {
        return true;
    }
    if (s.thermalMask) {
        drainQueueLocked(s, queue);
        s.thermalMask.Reset();
        s.thermalWidth  = 0;
        s.thermalHeight = 0;
        s.thermalState  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }

    D3D12_RESOURCE_DESC maskDesc{};
    maskDesc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    maskDesc.Width              = w;
    maskDesc.Height             = h;
    maskDesc.DepthOrArraySize   = 1;
    maskDesc.MipLevels          = 1;
    maskDesc.Format             = DXGI_FORMAT_R8_UNORM;
    maskDesc.SampleDesc.Count   = 1;
    maskDesc.SampleDesc.Quality = 0;
    maskDesc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    maskDesc.Flags              = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_R8_UNORM;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    HRESULT const hr = s.device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &maskDesc,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
        &clearVal,
        IID_PPV_ARGS(&s.thermalMask)
    );
    if (FAILED(hr) || !s.thermalMask) {
        outErr = hrMsg("CreateCommittedResource(ThermalMask)", hr);
        return false;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu = s.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvCpu.ptr += static_cast<SIZE_T>(kThermalMaskRtvSlot) * s.rtvInc;
    D3D12_RENDER_TARGET_VIEW_DESC rtvView{};
    rtvView.Format        = DXGI_FORMAT_R8_UNORM;
    rtvView.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    s.device->CreateRenderTargetView(s.thermalMask.Get(), &rtvView, rtvCpu);
    s.cachedRtvPtr[kThermalMaskRtvSlot] = s.thermalMask.Get();
    s.cachedRtvFmt[kThermalMaskRtvSlot] = DXGI_FORMAT_R8_UNORM;

    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
    srvCpu.ptr += static_cast<SIZE_T>(kThermalMaskSrvSlot) * s.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvView{};
    srvView.Format                  = DXGI_FORMAT_R8_UNORM;
    srvView.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvView.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvView.Texture2D.MipLevels     = 1;
    s.device->CreateShaderResourceView(s.thermalMask.Get(), &srvView, srvCpu);

    s.srvUsed[kThermalMaskSrvSlot] = true;
    s.thermalWidth                 = w;
    s.thermalHeight                = h;
    s.thermalState                 = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    return true;
}

bool ensureWorldDepthCopyLocked(
    BackendState&       s,
    ID3D12CommandQueue* queue,
    uint32_t            w,
    uint32_t            h,
    int                 rawFmt,
    uint32_t            samples,
    uint32_t            quality,
    std::string&        outErr
) {
    DXGI_FORMAT copyFmt    = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT srvFmt     = DXGI_FORMAT_UNKNOWN;
    bool        hasStencil = false;
    if (w == 0 || h == 0 || !resolveDepthFormats(rawFmt, copyFmt, srvFmt, hasStencil)) {
        return false;
    }
    uint32_t const clampedSamples = std::max(1u, samples);
    if (s.worldDepthCopy && s.worldDepthW == w && s.worldDepthH == h && s.worldDepthCopyFmt == copyFmt
        && s.worldDepthSamples == clampedSamples && s.worldDepthQuality == quality) {
        return true;
    }
    if (s.worldDepthCopy) {
        drainQueueLocked(s, queue);
        s.worldDepthCopy.Reset();
        s.worldDepthW       = 0;
        s.worldDepthH       = 0;
        s.worldDepthSrcFmt  = 0;
        s.worldDepthCopyFmt = DXGI_FORMAT_UNKNOWN;
        s.worldDepthSamples = 1;
        s.worldDepthQuality = 0;
    }

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width              = w;
    desc.Height             = h;
    desc.DepthOrArraySize   = 1;
    desc.MipLevels          = 1;
    desc.Format             = copyFmt;
    desc.SampleDesc.Count   = clampedSamples;
    desc.SampleDesc.Quality = quality;
    desc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags              = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    HRESULT const hr = s.device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &desc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&s.worldDepthCopy)
    );
    if (FAILED(hr) || !s.worldDepthCopy) {
        outErr = hrMsg("CreateCommittedResource(WorldDepthCopy)", hr);
        return false;
    }

    if (clampedSamples > 1u) {
        writeNullDepthSrvsLocked(s, srvFmt, srvFmt);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(kWorldDepthMsSrvSlot) * s.srvInc;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format                  = srvFmt;
        srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        s.device->CreateShaderResourceView(s.worldDepthCopy.Get(), &srv, cpu);
    } else {
        writeNullDepthSrvsLocked(s, srvFmt, srvFmt);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(kWorldDepthSrvSlot) * s.srvInc;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format                  = srvFmt;
        srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels     = 1;
        s.device->CreateShaderResourceView(s.worldDepthCopy.Get(), &srv, cpu);
    }

    s.srvUsed[kWorldDepthSrvSlot]   = true;
    s.srvUsed[kWorldDepthMsSrvSlot] = true;
    s.worldDepthW                   = w;
    s.worldDepthH                   = h;
    s.worldDepthSrcFmt              = rawFmt;
    s.worldDepthCopyFmt             = copyFmt;
    s.worldDepthSamples             = clampedSamples;
    s.worldDepthQuality             = quality;
    return true;
}

bool ensureTextureSrvLocked(
    BackendState&       s,
    ID3D12CommandQueue* queue,
    DrawSlot const&     slot,
    uint64_t            uploadFenceVal,
    uint32_t&           outSrvSlot,
    std::string&        outErr
) {
    if (auto it = s.textures.find(slot.textureKey); it != s.textures.end()) {
        it->second.lastUsed = ++s.texUseSeq;
        outSrvSlot          = it->second.srvSlot;
        return true;
    }
    bool const   isR16   = (slot.texFormat == TexFormat::R16Unorm);
    bool const   isR8    = (slot.texFormat == TexFormat::R8Unorm);
    size_t const pxCount = (slot.texWidth > 0 && slot.texHeight > 0)
        ? static_cast<size_t>(slot.texWidth) * static_cast<size_t>(slot.texHeight)
        : 0u;
    if (pxCount == 0
        || (isR16 && (!slot.distR16 || slot.distR16->size() < pxCount))
        || (isR8 && (!slot.rgba || slot.rgba->size() < pxCount))
        || (!isR16 && !isR8 && (!slot.rgba || slot.rgba->size() < pxCount * 4u))) {
        outErr = "invalid texture slot payload";
        return false;
    }

    uint32_t srvSlot = kMaxSrvSlots;
    for (uint32_t i = kFirstCachedSrvSlot; i < kMaxSrvSlots; ++i) {
        if (!s.srvUsed[i]) {
            srvSlot = i;
            break;
        }
    }
    if (srvSlot == kMaxSrvSlots) {
        // Cache full: drain GPU once and evict least recently used texture safely.
        drainQueueLocked(s, queue);
        auto oldest = s.textures.begin();
        for (auto it = s.textures.begin(); it != s.textures.end(); ++it) {
            if (it->second.lastUsed < oldest->second.lastUsed) oldest = it;
        }
        if (oldest == s.textures.end()) {
            outErr = "no SRV slot available";
            return false;
        }
        srvSlot = oldest->second.srvSlot;
        s.textures.erase(oldest);
        s.srvUsed[srvSlot] = false;
    }

    DXGI_FORMAT const texFmt = isR16
        ? DXGI_FORMAT_R16_UNORM
        : (isR8 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM);

    D3D12_RESOURCE_DESC texDesc{};
    texDesc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width              = slot.texWidth;
    texDesc.Height             = slot.texHeight;
    texDesc.DepthOrArraySize   = 1;
    texDesc.MipLevels          = 1;
    texDesc.Format             = texFmt;
    texDesc.SampleDesc.Count   = 1;
    texDesc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    ComPtr<ID3D12Resource> tex;
    HRESULT hr = s.device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &texDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&tex)
    );
    if (FAILED(hr) || !tex) {
        outErr = hrMsg("CreateCommittedResource(Tex2D)", hr);
        return false;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT                                numRows      = 0;
    UINT64                              rowSizeBytes = 0;
    UINT64                              totalBytes   = 0;
    s.device->GetCopyableFootprints(&texDesc, 0, 1, 0, &footprint, &numRows, &rowSizeBytes, &totalBytes);

    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC stgDesc{};
    stgDesc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    stgDesc.Width            = totalBytes;
    stgDesc.Height           = 1;
    stgDesc.DepthOrArraySize = 1;
    stgDesc.MipLevels        = 1;
    stgDesc.SampleDesc.Count = 1;
    stgDesc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> staging;
    hr = s.device->CreateCommittedResource(
        &uploadHeap,
        D3D12_HEAP_FLAG_NONE,
        &stgDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&staging)
    );
    if (FAILED(hr) || !staging) {
        outErr = hrMsg("CreateCommittedResource(TexStaging)", hr);
        return false;
    }

    D3D12_RANGE readRange{0, 0};
    void*       mapped = nullptr;
    hr                 = staging->Map(0, &readRange, &mapped);
    if (FAILED(hr) || !mapped) {
        outErr = hrMsg("Map(TexStaging)", hr);
        return false;
    }
    size_t const   srcStride = static_cast<size_t>(slot.texWidth) * (isR16 ? 2u : (isR8 ? 1u : 4u));
    uint8_t const* srcPtr    = isR16 ? reinterpret_cast<uint8_t const*>(slot.distR16->data()) : slot.rgba->data();
    uint8_t*       dstPtr  = static_cast<uint8_t*>(mapped) + footprint.Offset;
    for (UINT row = 0; row < numRows; ++row) {
        std::memcpy(dstPtr + static_cast<size_t>(row) * footprint.Footprint.RowPitch, srcPtr + static_cast<size_t>(row) * srcStride, srcStride);
    }
    staging->Unmap(0, nullptr);

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource        = tex.Get();
    dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource       = staging.Get();
    srcLoc.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    srcLoc.PlacedFootprint = footprint;
    s.cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource   = tex.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    s.cmdList->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = s.srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpuHandle.ptr += static_cast<SIZE_T>(srvSlot) * s.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvView{};
    srvView.Format                  = texFmt;
    srvView.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvView.Shader4ComponentMapping = isR8
        ? D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 0, 0, 0)
        : D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvView.Texture2D.MipLevels     = 1;
    s.device->CreateShaderResourceView(tex.Get(), &srvView, cpuHandle);

    s.srvUsed[srvSlot] = true;
    s.textures.emplace(slot.textureKey, CachedTexture{std::move(tex), srvSlot, ++s.texUseSeq});
    s.pendingStaging.push_back(PendingStaging{std::move(staging), uploadFenceVal});
    outSrvSlot = srvSlot;
    return true;
}

} // namespace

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
) {
    outExecCmdLists       = nullptr;
    outPresent            = nullptr;
    outPresent1           = nullptr;
    outDevCreateDsv       = nullptr;
    outCmdDrawInstanced   = nullptr;
    outCmdDrawIndexed     = nullptr;
    outCmdResourceBarrier = nullptr;
    outCmdOMSetRT         = nullptr;
    outCmdClearDsv        = nullptr;
    outCmdCopyResource    = nullptr;
    if (!devicePtr || !swapChainPtr) {
        outErr = "null device or swapChain";
        return false;
    }

    auto*        dev     = static_cast<ID3D12Device*>(devicePtr);
    void* const* devVtbl = *reinterpret_cast<void* const* const*>(dev);
    outDevCreateDsv      = devVtbl ? devVtbl[21] : nullptr;

    D3D12_COMMAND_QUEUE_DESC qDesc{};
    qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> tmpQueue;
    HRESULT const hr = dev->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&tmpQueue));
    if (FAILED(hr) || !tmpQueue) {
        outErr = hrMsg("CreateCommandQueue(probe)", hr);
        return false;
    }
    void* const* qVtbl = *reinterpret_cast<void* const* const*>(tmpQueue.Get());
    outExecCmdLists    = qVtbl ? qVtbl[10] : nullptr;

    ComPtr<ID3D12CommandAllocator>    tmpAlloc;
    ComPtr<ID3D12GraphicsCommandList> tmpCmd;
    if (SUCCEEDED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&tmpAlloc))) && tmpAlloc
        && SUCCEEDED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, tmpAlloc.Get(), nullptr, IID_PPV_ARGS(&tmpCmd)))
        && tmpCmd) {
        tmpCmd->Close();
        void* const* cmdVtbl = *reinterpret_cast<void* const* const*>(tmpCmd.Get());
        if (cmdVtbl) {
            outCmdDrawInstanced   = cmdVtbl[12];
            outCmdDrawIndexed     = cmdVtbl[13];
            outCmdCopyResource    = cmdVtbl[17];
            outCmdResourceBarrier = cmdVtbl[26];
            outCmdOMSetRT         = cmdVtbl[46];
            outCmdClearDsv        = cmdVtbl[47];
        }
    }

    void* const* scVtbl = *reinterpret_cast<void* const* const*>(swapChainPtr);
    outPresent          = scVtbl ? scVtbl[8] : nullptr;

    ComPtr<IDXGISwapChain1> sc1;
    auto*                   unk = static_cast<IUnknown*>(swapChainPtr);
    if (SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(&sc1))) && sc1) {
        void* const* sc1Vtbl = *reinterpret_cast<void* const* const*>(sc1.Get());
        outPresent1          = sc1Vtbl ? sc1Vtbl[22] : nullptr;
    }

    if (!outExecCmdLists || !outPresent) {
        outErr = "failed to resolve D3D12/DXGI COM vtable methods";
        return false;
    }
    return true;
}

uint64_t getDsvHeapStartPtr(void* dsvHeapPtr) {
    if (!dsvHeapPtr) return 0;
    return static_cast<uint64_t>(static_cast<ID3D12DescriptorHeap*>(dsvHeapPtr)->GetCPUDescriptorHandleForHeapStart().ptr);
}

uint32_t getDsvDescriptorIncrement(void* devicePtr) {
    if (!devicePtr) return 0;
    return static_cast<ID3D12Device*>(devicePtr)->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
}

bool isSupportedDepthFormat(int fmt) {
    DXGI_FORMAT copyFmt = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT srvFmt  = DXGI_FORMAT_UNKNOWN;
    bool        hasSt   = false;
    return resolveDepthFormats(fmt, copyFmt, srvFmt, hasSt);
}

bool depthFormatHasStencil(int fmt) {
    DXGI_FORMAT copyFmt = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT srvFmt  = DXGI_FORMAT_UNKNOWN;
    bool        hasSt   = false;
    resolveDepthFormats(fmt, copyFmt, srvFmt, hasSt);
    return hasSt;
}

bool queryResourceDesc(
    void*     resourcePtr,
    uint64_t& outW,
    uint32_t& outH,
    int&      outFmt,
    uint32_t& outSamples,
    uint32_t& outQuality,
    uint32_t& outFlags
) {
    if (!resourcePtr) return false;
    auto const desc = static_cast<ID3D12Resource*>(resourcePtr)->GetDesc();
    outW            = desc.Width;
    outH            = desc.Height;
    outFmt          = static_cast<int>(desc.Format);
    outSamples      = desc.SampleDesc.Count;
    outQuality      = desc.SampleDesc.Quality;
    outFlags        = static_cast<uint32_t>(desc.Flags);
    return true;
}

void* prepareWorldDepthCopyForClear(void* devicePtr, void* directQueuePtr, void* srcResPtr) {
    if (!devicePtr || !srcResPtr) return nullptr;
    uint64_t w = 0;
    uint32_t h = 0, samples = 1, quality = 0, flags = 0;
    int      fmt = 0;
    if (!queryResourceDesc(srcResPtr, w, h, fmt, samples, quality, flags) || !isSupportedDepthFormat(fmt)) {
        return nullptr;
    }
    auto&           s = state();
    std::lock_guard lock(s.mutex);
    std::string     err;
    if (!ensureDeviceObjectsLocked(s, static_cast<ID3D12Device*>(devicePtr), err)) {
        return nullptr;
    }
    if (!ensureWorldDepthCopyLocked(
            s,
            static_cast<ID3D12CommandQueue*>(directQueuePtr),
            static_cast<uint32_t>(w),
            h,
            fmt,
            samples,
            quality,
            err
        )) {
        return nullptr;
    }
    return s.worldDepthCopy.Get();
}

void recordDepthCopyBeforeClear(void* cmdListPtr, void* dstCopyPtr, void* srcDepthPtr, CoreBarrierFn origBarrier) {
    if (!cmdListPtr || !dstCopyPtr || !srcDepthPtr) return;
    auto* cmdList = static_cast<ID3D12GraphicsCommandList*>(cmdListPtr);
    auto* dst     = static_cast<ID3D12Resource*>(dstCopyPtr);
    auto* src     = static_cast<ID3D12Resource*>(srcDepthPtr);

    D3D12_RESOURCE_BARRIER toCopySrc{};
    toCopySrc.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toCopySrc.Transition.pResource   = src;
    toCopySrc.Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    toCopySrc.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
    toCopySrc.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (origBarrier) {
        origBarrier(cmdListPtr, 1, &toCopySrc);
    } else {
        cmdList->ResourceBarrier(1, &toCopySrc);
    }

    cmdList->CopyResource(dst, src);

    D3D12_RESOURCE_BARRIER toDepthWrite{};
    toDepthWrite.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toDepthWrite.Transition.pResource   = src;
    toDepthWrite.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    toDepthWrite.Transition.StateAfter  = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    toDepthWrite.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (origBarrier) {
        origBarrier(cmdListPtr, 1, &toDepthWrite);
    } else {
        cmdList->ResourceBarrier(1, &toDepthWrite);
    }
}

void recordDepthCopyFromCopySource(void* cmdListPtr, void* dstCopyPtr, void* srcDepthPtr) {
    if (!cmdListPtr || !dstCopyPtr || !srcDepthPtr) return;
    static_cast<ID3D12GraphicsCommandList*>(cmdListPtr)->CopyResource(
        static_cast<ID3D12Resource*>(dstCopyPtr),
        static_cast<ID3D12Resource*>(srcDepthPtr)
    );
}

bool isDirectCommandQueue(void* queuePtr) {
    if (!queuePtr) return false;
    auto*                   q    = static_cast<ID3D12CommandQueue*>(queuePtr);
    D3D12_COMMAND_QUEUE_DESC desc = q->GetDesc();
    return desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT;
}

uint32_t getCurrentBackBufferIndex(void* swapChainPtr) {
    if (!swapChainPtr) return 0u;
    ComPtr<IDXGISwapChain3> sc3;
    auto*                   unk = static_cast<IUnknown*>(swapChainPtr);
    if (SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(&sc3))) && sc3) {
        return sc3->GetCurrentBackBufferIndex();
    }
    return 0u;
}

PassResult renderPass(
    void*                       devicePtr,
    void*                       swapChainPtr,
    void*                       directQueuePtr,
    ExecCmdListsFn              origExecCmdLists,
    std::span<DrawSlot const>   slots,
    WorldDepthFrameInfo const&  worldDepth
) {
    PassResult out;
    if (!devicePtr || !swapChainPtr || !directQueuePtr || slots.empty()) {
        out.error = "missing device/swapChain/queue or empty slots";
        return out;
    }

    auto&           s = state();
    std::lock_guard lock(s.mutex);

    auto* dev   = static_cast<ID3D12Device*>(devicePtr);
    auto* sc    = static_cast<IDXGISwapChain3*>(swapChainPtr);
    auto* queue = static_cast<ID3D12CommandQueue*>(directQueuePtr);

    if (!ensureDeviceObjectsLocked(s, dev, out.error)) {
        return out;
    }

    uint32_t const bbIdx = sc->GetCurrentBackBufferIndex();
    out.bbIdx            = bbIdx;
    ComPtr<ID3D12Resource> bb;
    HRESULT hr = sc->GetBuffer(bbIdx, IID_PPV_ARGS(&bb));
    if (FAILED(hr) || !bb) {
        out.error = hrMsg("IDXGISwapChain::GetBuffer", hr);
        return out;
    }

    D3D12_RESOURCE_DESC const bbDesc = bb->GetDesc();
    out.width                        = static_cast<uint32_t>(bbDesc.Width);
    out.height                       = bbDesc.Height;
    DXGI_FORMAT const rtvFmt         = toValidRtvFormat(bbDesc.Format);
    out.format                       = static_cast<int>(rtvFmt);

    if (bbDesc.SampleDesc.Count != 1 || (bbDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0) {
        out.error = "unexpected backBuffer sampleCount or flags";
        return out;
    }

    bool needOptical   = false;
    bool needThermal   = false;
    bool needColorDraw = false;
    bool needMask      = false;
    for (auto const& slot : slots) {
        if (slot.verts.empty()) continue;
        if (slot.mode == DrawMode::OpticalLens) {
            needOptical   = true;
            needColorDraw = true;
            if (slot.visionMode >= 3) needThermal = true;
            if (slot.stencilRef != 0) needMask = true;
        } else if (slot.mode == DrawMode::ReticleAlpha || slot.mode == DrawMode::LensMultiply) {
            needColorDraw = true;
            if (slot.stencilRef != 0) needMask = true;
        } else if (slot.mode == DrawMode::RingDepthMask || slot.mode == DrawMode::OcularStencilMask) {
            needMask = true;
        }
    }
    if (!needColorDraw) return out;

    bool worldDepthReady = false;
    if (needThermal && worldDepth.depthValid && isSupportedDepthFormat(worldDepth.srcFmt)) {
        if (worldDepth.alreadyCopiedInClear) {
            worldDepthReady = (s.worldDepthCopy != nullptr && s.worldDepthW > 0 && s.worldDepthH > 0);
        } else if (worldDepth.srcResPtr != nullptr) {
            std::string depthErr;
            worldDepthReady = ensureWorldDepthCopyLocked(
                s,
                queue,
                worldDepth.srcW,
                worldDepth.srcH,
                worldDepth.srcFmt,
                worldDepth.srcSamples,
                worldDepth.srcQuality,
                depthErr
            );
        }
    }
    bool const thermalMsaa = worldDepthReady && (s.worldDepthSamples > 1u);

    std::vector<ID3D12PipelineState*> slotPsos(slots.size(), nullptr);
    ID3D12PipelineState*              firstPso = nullptr;
    for (size_t idx = 0; idx < slots.size(); ++idx) {
        auto const& slot = slots[idx];
        if (slot.verts.empty()) continue;
        if (slot.mode == DrawMode::ThermalEntityMask && !needThermal) continue;
        DXGI_FORMAT const slotRtvFmt = (slot.mode == DrawMode::ThermalEntityMask) ? DXGI_FORMAT_R8_UNORM : rtvFmt;
        bool const        slotHasDsv = (slot.mode != DrawMode::ThermalEntityMask) && needMask;
        bool const        useStencil = (slot.mode != DrawMode::RingDepthMask
                                   && slot.mode != DrawMode::OcularStencilMask
                                   && slot.mode != DrawMode::ThermalEntityMask
                                   && slot.stencilRef != 0
                                   && needMask);
        bool const hasAlphaTex = (slot.mode == DrawMode::RingDepthMask && slot.textureKey != 0 && slot.rgba != nullptr);
        bool const psoMsaa     = (slot.mode == DrawMode::ThermalEntityMask) && thermalMsaa;
        ID3D12PipelineState* pso =
            ensurePsoLocked(s, slotRtvFmt, slot.mode, slotHasDsv, useStencil, hasAlphaTex, psoMsaa, out.error);
        if (!pso) return out;
        slotPsos[idx] = pso;
        if (!firstPso) firstPso = pso;
    }
    if (!firstPso) return out;

    if (needOptical) {
        if (!ensureSceneCopyLocked(s, queue, bbDesc, out.error)) return out;
        if (!ensureThermalMaskLocked(s, queue, out.width, out.height, out.error)) return out;
    }
    if (needMask && !ensureDepthStencilLocked(s, queue, out.width, out.height, out.error)) {
        return out;
    }

    uint32_t const rtvSlot = bbIdx % kThermalMaskRtvSlot;
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = s.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvHandle.ptr += static_cast<SIZE_T>(rtvSlot) * s.rtvInc;
    if (s.cachedRtvPtr[rtvSlot] != bb.Get() || s.cachedRtvFmt[rtvSlot] != rtvFmt) {
        D3D12_RENDER_TARGET_VIEW_DESC rtvView{};
        rtvView.Format        = rtvFmt;
        rtvView.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        s.device->CreateRenderTargetView(bb.Get(), &rtvView, rtvHandle);
        s.cachedRtvPtr[rtvSlot] = bb.Get();
        s.cachedRtvFmt[rtvSlot] = rtvFmt;
    }

    FrameSlotState& frame = s.frames[s.frameIndex];
    waitFenceValueLocked(s, frame.fenceValue);

    uint64_t const completed = s.fence->GetCompletedValue();
    s.pendingStaging.erase(
        std::remove_if(
            s.pendingStaging.begin(),
            s.pendingStaging.end(),
            [&](PendingStaging const& ps) { return ps.fenceValue <= completed; }
        ),
        s.pendingStaging.end()
    );

    if (s.pendingClearTextures) {
        drainQueueLocked(s, queue);
        s.textures.clear();
        markReservedSrvSlots(s);
        s.pendingClearTextures = false;
    }

    hr = frame.allocator->Reset();
    if (FAILED(hr)) {
        out.error = hrMsg("CommandAllocator::Reset", hr);
        return out;
    }
    hr = s.cmdList->Reset(frame.allocator.Get(), firstPso);
    if (FAILED(hr)) {
        out.error = hrMsg("GraphicsCommandList::Reset", hr);
        return out;
    }

    bool listOpen = true;
    auto closeOnFailure = [&]() {
        if (listOpen) {
            s.cmdList->Close();
            listOpen = false;
        }
    };

    uint64_t const fenceThisSubmit = s.nextFenceValue++;

    struct PreparedDraw {
        DrawMode             mode        = DrawMode::LensMultiply;
        ID3D12PipelineState* pso         = nullptr;
        bool                 hasSrv      = false;
        bool                 useStencil  = false;
        uint8_t              stencilRef  = 0;
        uint32_t             srvSlot     = 0;
        uint32_t             startVertex = 0;
        uint32_t             vertexCount = 0;
        float                params[16]{};
    };
    std::vector<PreparedDraw> draws;
    draws.reserve(slots.size());
    uint32_t cursorVert      = 0;
    bool     hasFirstEntVert = false;
    float    firstEntNdcX    = 0.0f;
    float    firstEntNdcY    = 0.0f;
    float    firstEntW       = 0.0f;

    for (size_t idx = 0; idx < slots.size(); ++idx) {
        auto const& slot = slots[idx];
        if (slot.verts.empty() || !slotPsos[idx]) continue;
        uint32_t const count = static_cast<uint32_t>(slot.verts.size());
        if (cursorVert + count > kMaxVerticesPerPass) continue;

        bool const needsTextureSrv = (slot.mode == DrawMode::OpticalLens)
                                  || (slot.mode == DrawMode::ReticleAlpha)
                                  || (slot.mode == DrawMode::LensMultiply)
                                  || ((slot.mode == DrawMode::RingDepthMask || slot.mode == DrawMode::ThermalEntityMask)
                                      && slot.textureKey != 0 && slot.rgba != nullptr);
        uint32_t srvSlot = 0;
        if (needsTextureSrv && !ensureTextureSrvLocked(s, queue, slot, fenceThisSubmit, srvSlot, out.error)) {
            closeOnFailure();
            return out;
        }
        std::memcpy(
            frame.vbMapped + static_cast<size_t>(cursorVert) * sizeof(model::scope::ScopeLensClipVertex),
            slot.verts.data(),
            static_cast<size_t>(count) * sizeof(model::scope::ScopeLensClipVertex)
        );
        if (out.firstTexKey == 0 && slot.textureKey != 0) out.firstTexKey = slot.textureKey;
        PreparedDraw pd{};
        pd.mode        = slot.mode;
        pd.pso         = slotPsos[idx];
        pd.hasSrv      = needsTextureSrv;
        pd.useStencil  = (slot.mode != DrawMode::RingDepthMask
                          && slot.mode != DrawMode::OcularStencilMask
                          && slot.mode != DrawMode::ThermalEntityMask
                          && slot.stencilRef != 0
                          && needMask);
        pd.stencilRef  = slot.stencilRef;
        pd.srvSlot     = srvSlot;
        pd.startVertex = cursorVert;
        pd.vertexCount = count;
        if (slot.mode == DrawMode::OpticalLens) {
            pd.params[0]  = static_cast<float>(bbDesc.Width);
            pd.params[1]  = static_cast<float>(bbDesc.Height);
            pd.params[2]  = slot.lensCenterU;
            pd.params[3]  = slot.lensCenterV;
            pd.params[4]  = slot.distortion;
            pd.params[5]  = slot.aberration;
            pd.params[6]  = slot.edgeWidth;
            pd.params[7]  = slot.vignetteStrength;
            pd.params[8]  = slot.vignetteWidth;
            pd.params[9]  = static_cast<float>(slot.visionMode);
            pd.params[10] = slot.visionGain;
            pd.params[11] = slot.visionNoise;
            pd.params[12] = slot.tint[0];
            pd.params[13] = slot.tint[1];
            pd.params[14] = slot.tint[2];
            pd.params[15] = slot.sensorTime;
        } else if (slot.mode == DrawMode::ReticleAlpha) {
            pd.params[0] = slot.tint[0];
            pd.params[1] = slot.tint[1];
            pd.params[2] = slot.tint[2];
            pd.params[3] = slot.alphaMul;
            pd.params[4] = slot.alphaCutoff;
        } else if (slot.mode == DrawMode::RingDepthMask) {
            pd.params[4] = slot.alphaCutoff;
        } else if (slot.mode == DrawMode::LensMultiply) {
            pd.params[0] = std::clamp(slot.intensity, 0.0f, 1.0f);
        } else if (slot.mode == DrawMode::ThermalEntityMask) {
            if (!hasFirstEntVert && !slot.ignoreWorldDepth) {
                for (auto const& v : slot.verts) {
                    if (v.clipPos[3] > 1e-4f) {
                        hasFirstEntVert = true;
                        firstEntNdcX    = v.clipPos[0] / v.clipPos[3];
                        firstEntNdcY    = v.clipPos[1] / v.clipPos[3];
                        firstEntW       = v.clipPos[3];
                        break;
                    }
                }
            }
            pd.params[0] = static_cast<float>(bbDesc.Width);
            pd.params[1] = static_cast<float>(bbDesc.Height);
            pd.params[2] = worldDepthReady ? static_cast<float>(s.worldDepthW) : static_cast<float>(bbDesc.Width);
            pd.params[3] = worldDepthReady ? static_cast<float>(s.worldDepthH) : static_cast<float>(bbDesc.Height);
            pd.params[4] = worldDepth.signedP22;
            pd.params[5] = worldDepth.signedP32;
            pd.params[6] = (worldDepthReady && !slot.ignoreWorldDepth) ? 1.0f : 0.0f;
            pd.params[7] = worldDepthReady ? static_cast<float>(s.worldDepthSamples) : 1.0f;
            pd.params[8]  = needsTextureSrv ? 1.0f : 0.0f;
            pd.params[9]  = worldDepth.minValidSceneZ;
            pd.params[10] = worldDepth.flipDepthY ? 1.0f : 0.0f;
        }
        draws.push_back(pd);
        cursorVert += count;
    }

    if (draws.empty() || cursorVert == 0) {
        closeOnFailure();
        return out;
    }

    D3D12_VIEWPORT vp{
        0.0f,
        0.0f,
        static_cast<float>(bbDesc.Width),
        static_cast<float>(bbDesc.Height),
        0.0f,
        1.0f
    };
    D3D12_RECT scissor{0, 0, static_cast<LONG>(bbDesc.Width), static_cast<LONG>(bbDesc.Height)};
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    vbv.BufferLocation = frame.vbUpload->GetGPUVirtualAddress();
    vbv.SizeInBytes    = cursorVert * static_cast<uint32_t>(sizeof(model::scope::ScopeLensClipVertex));
    vbv.StrideInBytes  = static_cast<uint32_t>(sizeof(model::scope::ScopeLensClipVertex));
    ID3D12PipelineState* currentPso = firstPso;

    ComPtr<ID3D12Resource>             thermalReadback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT thermalRbFootprint{};
    ComPtr<ID3D12Resource>             depthReadback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT depthRbFootprint{};
    uint32_t                           depthRbW          = 0;
    uint32_t                           depthRbH          = 0;
    DXGI_FORMAT                        depthRbCopyFmt    = DXGI_FORMAT_UNKNOWN;
    uint32_t                           thermalDraws      = 0;
    uint32_t                           thermalVertsDrawn = 0;

    if (needThermal && s.thermalMask) {
        bool depthTransitionedToSrv = false;
        if (worldDepthReady && s.worldDepthCopy) {
            if (!worldDepth.alreadyCopiedInClear && worldDepth.srcResPtr != nullptr) {
                auto* srcRes = static_cast<ID3D12Resource*>(worldDepth.srcResPtr);
                auto const p0 = static_cast<D3D12_RESOURCE_STATES>(worldDepth.srcStatePlane0);
                auto const p1 = static_cast<D3D12_RESOURCE_STATES>(worldDepth.srcStatePlane1);
                bool const hasSt = depthFormatHasStencil(worldDepth.srcFmt);
                if (!hasSt || p0 == p1) {
                    if (p0 != D3D12_RESOURCE_STATE_COPY_SOURCE) {
                        D3D12_RESOURCE_BARRIER b{};
                        b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                        b.Transition.pResource   = srcRes;
                        b.Transition.StateBefore = p0;
                        b.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                        s.cmdList->ResourceBarrier(1, &b);
                    }
                    s.cmdList->CopyResource(s.worldDepthCopy.Get(), srcRes);
                    if (p0 != D3D12_RESOURCE_STATE_COPY_SOURCE) {
                        D3D12_RESOURCE_BARRIER b{};
                        b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                        b.Transition.pResource   = srcRes;
                        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                        b.Transition.StateAfter  = p0;
                        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                        s.cmdList->ResourceBarrier(1, &b);
                    }
                } else {
                    std::array<D3D12_RESOURCE_BARRIER, 2> toCopy{};
                    UINT n = 0;
                    if (p0 != D3D12_RESOURCE_STATE_COPY_SOURCE) {
                        toCopy[n].Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                        toCopy[n].Transition.pResource   = srcRes;
                        toCopy[n].Transition.StateBefore = p0;
                        toCopy[n].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                        toCopy[n].Transition.Subresource = 0;
                        ++n;
                    }
                    if (p1 != D3D12_RESOURCE_STATE_COPY_SOURCE) {
                        toCopy[n].Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                        toCopy[n].Transition.pResource   = srcRes;
                        toCopy[n].Transition.StateBefore = p1;
                        toCopy[n].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                        toCopy[n].Transition.Subresource = 1;
                        ++n;
                    }
                    if (n > 0) s.cmdList->ResourceBarrier(n, toCopy.data());
                    s.cmdList->CopyResource(s.worldDepthCopy.Get(), srcRes);
                    for (UINT bi = 0; bi < n; ++bi) {
                        std::swap(toCopy[bi].Transition.StateBefore, toCopy[bi].Transition.StateAfter);
                    }
                    if (n > 0) s.cmdList->ResourceBarrier(n, toCopy.data());
                }
            }
            D3D12_RESOURCE_BARRIER toDepthSrv{};
            toDepthSrv.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toDepthSrv.Transition.pResource   = s.worldDepthCopy.Get();
            toDepthSrv.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            toDepthSrv.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            toDepthSrv.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            s.cmdList->ResourceBarrier(1, &toDepthSrv);
            depthTransitionedToSrv = true;
        }

        if (s.thermalState != D3D12_RESOURCE_STATE_RENDER_TARGET) {
            D3D12_RESOURCE_BARRIER toThermalRt{};
            toThermalRt.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toThermalRt.Transition.pResource   = s.thermalMask.Get();
            toThermalRt.Transition.StateBefore = s.thermalState;
            toThermalRt.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
            toThermalRt.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            s.cmdList->ResourceBarrier(1, &toThermalRt);
            s.thermalState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE thermalRtv = s.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        thermalRtv.ptr += static_cast<SIZE_T>(kThermalMaskRtvSlot) * s.rtvInc;
        float const clearZero[4]{0.0f, 0.0f, 0.0f, 0.0f};
        s.cmdList->OMSetRenderTargets(1, &thermalRtv, FALSE, nullptr);
        s.cmdList->ClearRenderTargetView(thermalRtv, clearZero, 0, nullptr);
        s.cmdList->RSSetViewports(1, &vp);
        s.cmdList->RSSetScissorRects(1, &scissor);
        s.cmdList->SetGraphicsRootSignature(s.rootSig.Get());
        ID3D12DescriptorHeap* heapsThermal[1] = {s.srvHeap.Get()};
        s.cmdList->SetDescriptorHeaps(1, heapsThermal);
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGpuSrvThermal = s.srvHeap->GetGPUDescriptorHandleForHeapStart();
        sceneGpuSrvThermal.ptr += static_cast<SIZE_T>(kSceneCopySrvSlot) * s.srvInc;
        s.cmdList->SetGraphicsRootDescriptorTable(2, sceneGpuSrvThermal);
        s.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        s.cmdList->IASetVertexBuffers(0, 1, &vbv);
        for (auto const& d : draws) {
            if (d.mode != DrawMode::ThermalEntityMask) continue;
            if (d.pso != currentPso) {
                currentPso = d.pso;
                s.cmdList->SetPipelineState(currentPso);
            }
            s.cmdList->SetGraphicsRoot32BitConstants(0, 16, d.params, 0);
            uint32_t const bindSlot = d.hasSrv ? d.srvSlot : kSceneCopySrvSlot;
            D3D12_GPU_DESCRIPTOR_HANDLE gpuSrv = s.srvHeap->GetGPUDescriptorHandleForHeapStart();
            gpuSrv.ptr += static_cast<SIZE_T>(bindSlot) * s.srvInc;
            s.cmdList->SetGraphicsRootDescriptorTable(1, gpuSrv);
            s.cmdList->DrawInstanced(d.vertexCount, 1, d.startVertex, 0);
            ++thermalDraws;
            thermalVertsDrawn += d.vertexCount;
        }
        uint8_t const rbBit = (worldDepth.diagBucket >= 0 && worldDepth.diagBucket <= 3)
            ? static_cast<uint8_t>(1u << worldDepth.diagBucket)
            : 0u;
        bool const allowAutoRb = (worldDepth.diagBucket != 3) || worldDepth.fullAds;
        bool const wantReadback = (thermalDraws > 0)
                               && (worldDepth.forceReadback
                                   || (allowAutoRb && rbBit != 0 && (s.thermalReadbackBucketMask & rbBit) == 0));
        if (wantReadback && rbBit != 0 && allowAutoRb) {
            s.thermalReadbackBucketMask |= rbBit;
        }
        if (depthTransitionedToSrv && s.worldDepthCopy) {
            bool copiedDepthRb = false;
            if (wantReadback && s.worldDepthSamples == 1
                && (s.worldDepthCopyFmt == DXGI_FORMAT_R24G8_TYPELESS || s.worldDepthCopyFmt == DXGI_FORMAT_R32_TYPELESS)) {
                D3D12_RESOURCE_DESC const wdDesc  = s.worldDepthCopy->GetDesc();
                UINT64                    wdBytes = 0;
                s.device->GetCopyableFootprints(&wdDesc, 0, 1, 0, &depthRbFootprint, nullptr, nullptr, &wdBytes);
                D3D12_HEAP_PROPERTIES rbHeap{};
                rbHeap.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC rbDesc{};
                rbDesc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
                rbDesc.Width            = wdBytes;
                rbDesc.Height           = 1;
                rbDesc.DepthOrArraySize = 1;
                rbDesc.MipLevels        = 1;
                rbDesc.SampleDesc.Count = 1;
                rbDesc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if (wdBytes > 0
                    && SUCCEEDED(s.device->CreateCommittedResource(
                        &rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                        IID_PPV_ARGS(&depthReadback)
                    ))
                    && depthReadback) {
                    depthRbW       = s.worldDepthW;
                    depthRbH       = s.worldDepthH;
                    depthRbCopyFmt = s.worldDepthCopyFmt;

                    D3D12_RESOURCE_BARRIER toDepthCopySrc{};
                    toDepthCopySrc.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    toDepthCopySrc.Transition.pResource   = s.worldDepthCopy.Get();
                    toDepthCopySrc.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    toDepthCopySrc.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                    toDepthCopySrc.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    s.cmdList->ResourceBarrier(1, &toDepthCopySrc);

                    D3D12_TEXTURE_COPY_LOCATION wdSrcLoc{};
                    wdSrcLoc.pResource        = s.worldDepthCopy.Get();
                    wdSrcLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    wdSrcLoc.SubresourceIndex = 0;
                    D3D12_TEXTURE_COPY_LOCATION wdDstLoc{};
                    wdDstLoc.pResource       = depthReadback.Get();
                    wdDstLoc.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    wdDstLoc.PlacedFootprint = depthRbFootprint;
                    s.cmdList->CopyTextureRegion(&wdDstLoc, 0, 0, 0, &wdSrcLoc, nullptr);

                    D3D12_RESOURCE_BARRIER toDepthCopyDest{};
                    toDepthCopyDest.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    toDepthCopyDest.Transition.pResource   = s.worldDepthCopy.Get();
                    toDepthCopyDest.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                    toDepthCopyDest.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
                    toDepthCopyDest.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    s.cmdList->ResourceBarrier(1, &toDepthCopyDest);
                    copiedDepthRb = true;
                }
            }
            if (!copiedDepthRb) {
                D3D12_RESOURCE_BARRIER toDepthCopyDest{};
                toDepthCopyDest.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                toDepthCopyDest.Transition.pResource   = s.worldDepthCopy.Get();
                toDepthCopyDest.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                toDepthCopyDest.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
                toDepthCopyDest.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                s.cmdList->ResourceBarrier(1, &toDepthCopyDest);
            }
        }
        bool copiedThermal = false;
        if (wantReadback) {
            D3D12_RESOURCE_DESC const tmDesc   = s.thermalMask->GetDesc();
            UINT64                    rbBytes  = 0;
            s.device->GetCopyableFootprints(&tmDesc, 0, 1, 0, &thermalRbFootprint, nullptr, nullptr, &rbBytes);
            D3D12_HEAP_PROPERTIES rbHeap{};
            rbHeap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC rbDesc{};
            rbDesc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            rbDesc.Width            = rbBytes;
            rbDesc.Height           = 1;
            rbDesc.DepthOrArraySize = 1;
            rbDesc.MipLevels        = 1;
            rbDesc.SampleDesc.Count = 1;
            rbDesc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (rbBytes > 0
                && SUCCEEDED(s.device->CreateCommittedResource(
                    &rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                    IID_PPV_ARGS(&thermalReadback)
                ))
                && thermalReadback) {
                D3D12_RESOURCE_BARRIER toCopySrc{};
                toCopySrc.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                toCopySrc.Transition.pResource   = s.thermalMask.Get();
                toCopySrc.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                toCopySrc.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                toCopySrc.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                s.cmdList->ResourceBarrier(1, &toCopySrc);

                D3D12_TEXTURE_COPY_LOCATION srcLoc{};
                srcLoc.pResource        = s.thermalMask.Get();
                srcLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                srcLoc.SubresourceIndex = 0;
                D3D12_TEXTURE_COPY_LOCATION dstLoc{};
                dstLoc.pResource       = thermalReadback.Get();
                dstLoc.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                dstLoc.PlacedFootprint = thermalRbFootprint;
                s.cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

                D3D12_RESOURCE_BARRIER toThermalSrv{};
                toThermalSrv.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                toThermalSrv.Transition.pResource   = s.thermalMask.Get();
                toThermalSrv.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                toThermalSrv.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                toThermalSrv.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                s.cmdList->ResourceBarrier(1, &toThermalSrv);
                s.thermalState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                copiedThermal  = true;
            }
        }
        if (!copiedThermal) {
            D3D12_RESOURCE_BARRIER toThermalSrv{};
            toThermalSrv.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toThermalSrv.Transition.pResource   = s.thermalMask.Get();
            toThermalSrv.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            toThermalSrv.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            toThermalSrv.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            s.cmdList->ResourceBarrier(1, &toThermalSrv);
            s.thermalState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        }
    }

    if (needOptical) {
        std::array<D3D12_RESOURCE_BARRIER, 2> preBarriers{};
        UINT                                  barrierCount = 1;
        preBarriers[0].Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        preBarriers[0].Transition.pResource   = bb.Get();
        preBarriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        preBarriers[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
        preBarriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        if (s.sceneCopyState != D3D12_RESOURCE_STATE_COPY_DEST) {
            preBarriers[1].Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            preBarriers[1].Transition.pResource   = s.sceneCopy.Get();
            preBarriers[1].Transition.StateBefore = s.sceneCopyState;
            preBarriers[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
            preBarriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrierCount                          = 2;
        }
        s.cmdList->ResourceBarrier(barrierCount, preBarriers.data());
        s.cmdList->CopyResource(s.sceneCopy.Get(), bb.Get());

        std::array<D3D12_RESOURCE_BARRIER, 2> postCopy{};
        postCopy[0].Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        postCopy[0].Transition.pResource   = bb.Get();
        postCopy[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        postCopy[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
        postCopy[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        postCopy[1].Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        postCopy[1].Transition.pResource   = s.sceneCopy.Get();
        postCopy[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        postCopy[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        postCopy[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        s.cmdList->ResourceBarrier(2, postCopy.data());
        s.sceneCopyState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    } else {
        D3D12_RESOURCE_BARRIER toRt{};
        toRt.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toRt.Transition.pResource   = bb.Get();
        toRt.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        toRt.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
        toRt.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        s.cmdList->ResourceBarrier(1, &toRt);
    }

    if (needMask) {
        D3D12_CPU_DESCRIPTOR_HANDLE const dsvHandle = s.dsvHeap->GetCPUDescriptorHandleForHeapStart();
        s.cmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);
    } else {
        s.cmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
    }

    s.cmdList->RSSetViewports(1, &vp);
    s.cmdList->RSSetScissorRects(1, &scissor);

    s.cmdList->SetGraphicsRootSignature(s.rootSig.Get());
    ID3D12DescriptorHeap* heaps[1] = {s.srvHeap.Get()};
    s.cmdList->SetDescriptorHeaps(1, heaps);
    if (needOptical) {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGpuSrv = s.srvHeap->GetGPUDescriptorHandleForHeapStart();
        sceneGpuSrv.ptr += static_cast<SIZE_T>(kSceneCopySrvSlot) * s.srvInc;
        s.cmdList->SetGraphicsRootDescriptorTable(2, sceneGpuSrv);
    }
    s.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s.cmdList->IASetVertexBuffers(0, 1, &vbv);

    int currentStencilRef = -1;
    if (needMask) {
        D3D12_CPU_DESCRIPTOR_HANDLE const dsvHandle = s.dsvHeap->GetCPUDescriptorHandleForHeapStart();
        // Morphological 5-offset stencil dilation (+-1.5 px) eliminates 1px cross-pipeline MSAA/TAA rim leaks.
        constexpr float kMaskDilatePx = 1.5f;
        constexpr std::array<std::array<float, 2>, 5> kOffsets{{
            {0.0f, 0.0f},
            {kMaskDilatePx, kMaskDilatePx},
            {kMaskDilatePx, -kMaskDilatePx},
            {-kMaskDilatePx, kMaskDilatePx},
            {-kMaskDilatePx, -kMaskDilatePx},
        }};
        for (size_t oi = 0; oi < kOffsets.size(); ++oi) {
            D3D12_CLEAR_FLAGS const clrFlags = (oi == 0)
                ? (D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL)
                : D3D12_CLEAR_FLAG_DEPTH;
            s.cmdList->ClearDepthStencilView(dsvHandle, clrFlags, 1.0f, 0, 0, nullptr);

            float const ndcOffX = kOffsets[oi][0] * 2.0f / static_cast<float>(bbDesc.Width);
            float const ndcOffY = kOffsets[oi][1] * 2.0f / static_cast<float>(bbDesc.Height);

            for (auto const& d : draws) {
                if (d.mode != DrawMode::RingDepthMask) continue;
                if (d.pso != currentPso) {
                    currentPso = d.pso;
                    s.cmdList->SetPipelineState(currentPso);
                }
                float localParams[16];
                std::memcpy(localParams, d.params, sizeof(localParams));
                localParams[0] = ndcOffX;
                localParams[1] = ndcOffY;
                s.cmdList->SetGraphicsRoot32BitConstants(0, 16, localParams, 0);
                uint32_t const bindSlot = d.hasSrv ? d.srvSlot : kSceneCopySrvSlot;
                D3D12_GPU_DESCRIPTOR_HANDLE gpuSrv = s.srvHeap->GetGPUDescriptorHandleForHeapStart();
                gpuSrv.ptr += static_cast<SIZE_T>(bindSlot) * s.srvInc;
                s.cmdList->SetGraphicsRootDescriptorTable(1, gpuSrv);
                s.cmdList->DrawInstanced(d.vertexCount, 1, d.startVertex, 0);
            }
            for (auto const& d : draws) {
                if (d.mode != DrawMode::OcularStencilMask) continue;
                if (d.pso != currentPso) {
                    currentPso = d.pso;
                    s.cmdList->SetPipelineState(currentPso);
                }
                if (static_cast<int>(d.stencilRef) != currentStencilRef) {
                    currentStencilRef = static_cast<int>(d.stencilRef);
                    s.cmdList->OMSetStencilRef(d.stencilRef);
                }
                float localParams[16];
                std::memcpy(localParams, d.params, sizeof(localParams));
                localParams[0] = ndcOffX;
                localParams[1] = ndcOffY;
                s.cmdList->SetGraphicsRoot32BitConstants(0, 16, localParams, 0);
                s.cmdList->DrawInstanced(d.vertexCount, 1, d.startVertex, 0);
            }
        }
    }

    for (auto const& d : draws) {
        if (d.mode == DrawMode::ThermalEntityMask
            || d.mode == DrawMode::RingDepthMask
            || d.mode == DrawMode::OcularStencilMask) {
            continue;
        }
        if (d.pso != currentPso) {
            currentPso = d.pso;
            s.cmdList->SetPipelineState(currentPso);
        }
        if (d.useStencil) {
            if (static_cast<int>(d.stencilRef) != currentStencilRef) {
                currentStencilRef = static_cast<int>(d.stencilRef);
                s.cmdList->OMSetStencilRef(d.stencilRef);
            }
        }
        s.cmdList->SetGraphicsRoot32BitConstants(0, 16, d.params, 0);
        if (d.hasSrv) {
            D3D12_GPU_DESCRIPTOR_HANDLE gpuSrv = s.srvHeap->GetGPUDescriptorHandleForHeapStart();
            gpuSrv.ptr += static_cast<SIZE_T>(d.srvSlot) * s.srvInc;
            s.cmdList->SetGraphicsRootDescriptorTable(1, gpuSrv);
        }
        s.cmdList->DrawInstanced(d.vertexCount, 1, d.startVertex, 0);
    }

    D3D12_RESOURCE_BARRIER toPresent{};
    toPresent.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toPresent.Transition.pResource   = bb.Get();
    toPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    toPresent.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
    toPresent.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    s.cmdList->ResourceBarrier(1, &toPresent);

    hr = s.cmdList->Close();
    listOpen = false;
    if (FAILED(hr)) {
        out.error = hrMsg("GraphicsCommandList::Close", hr);
        return out;
    }

    void* const listPtr = static_cast<ID3D12CommandList*>(s.cmdList.Get());
    if (origExecCmdLists) {
        origExecCmdLists(directQueuePtr, 1, &listPtr);
    } else {
        ID3D12CommandList* cmdPtr = s.cmdList.Get();
        queue->ExecuteCommandLists(1, &cmdPtr);
    }
    queue->Signal(s.fence.Get(), fenceThisSubmit);
    s.lastSubmittedFence = fenceThisSubmit;
    frame.fenceValue     = fenceThisSubmit;
    s.frameIndex         = (s.frameIndex + 1) % kFrameSlots;

    if (thermalReadback) {
        waitFenceValueLocked(s, fenceThisSubmit);
        uint32_t const rbW = out.width;
        uint32_t const rbH = out.height;
        D3D12_RANGE const rbRange{0, static_cast<SIZE_T>(thermalRbFootprint.Footprint.RowPitch) * rbH};
        void*             rbData = nullptr;
        if (SUCCEEDED(thermalReadback->Map(0, &rbRange, &rbData)) && rbData) {
            auto const* bytes     = static_cast<uint8_t const*>(rbData);
            uint32_t    nonZeroPx = 0;
            uint32_t    maxVal    = 0;
            uint32_t    minPx     = rbW;
            uint32_t    maxPx     = 0;
            uint32_t    minPy     = rbH;
            uint32_t    maxPy     = 0;
            for (uint32_t py = 0; py < rbH; ++py) {
                uint8_t const* row = bytes + static_cast<size_t>(py) * thermalRbFootprint.Footprint.RowPitch;
                for (uint32_t px = 0; px < rbW; ++px) {
                    uint32_t const v = row[px];
                    if (v > 0) {
                        ++nonZeroPx;
                        if (v > maxVal) maxVal = v;
                        if (px < minPx) minPx = px;
                        if (px > maxPx) maxPx = px;
                        if (py < minPy) minPy = py;
                        if (py > maxPy) maxPy = py;
                    }
                }
            }
            float             centerZ  = -1.0f;
            float             entZ     = -1.0f;
            float             dScene   = -1.0f;
            bool              wdMapped = false;
            D3D12_RANGE const wdRange{0, static_cast<SIZE_T>(depthRbFootprint.Footprint.RowPitch) * depthRbH};
            void*             wdData = nullptr;
            if (depthReadback && depthRbW > 0 && depthRbH > 0
                && SUCCEEDED(depthReadback->Map(0, &wdRange, &wdData)) && wdData) {
                wdMapped = true;
            }

            auto sampleZ = [&](uint32_t px, uint32_t py) -> float {
                if (!wdMapped) return -1.0f;
                uint32_t const dx = std::min(
                    depthRbW - 1u,
                    static_cast<uint32_t>((static_cast<uint64_t>(px) * depthRbW) / std::max(1u, rbW))
                );
                uint32_t dy = std::min(
                    depthRbH - 1u,
                    static_cast<uint32_t>((static_cast<uint64_t>(py) * depthRbH) / std::max(1u, rbH))
                );
                if (worldDepth.flipDepthY) {
                    dy = (depthRbH - 1u) - dy;
                }
                uint8_t const* row =
                    static_cast<uint8_t const*>(wdData) + static_cast<size_t>(dy) * depthRbFootprint.Footprint.RowPitch;
                if (depthRbCopyFmt == DXGI_FORMAT_R24G8_TYPELESS) {
                    uint32_t raw = 0;
                    std::memcpy(&raw, row + static_cast<size_t>(dx) * 4u, sizeof(raw));
                    return static_cast<float>(raw & 0x00FFFFFFu) / 16777215.0f;
                }
                if (depthRbCopyFmt == DXGI_FORMAT_R32_TYPELESS) {
                    float fz = 0.0f;
                    std::memcpy(&fz, row + static_cast<size_t>(dx) * 4u, sizeof(fz));
                    return fz;
                }
                return -1.0f;
            };
            auto calcDScene = [&](float z) -> float {
                if (z < 0.0f || !std::isfinite(z)) return -1.0f;
                float const denom = z + worldDepth.signedP22;
                return (std::abs(denom) < 1e-7f) ? 1e6f : (worldDepth.signedP32 / denom);
            };

            if (wdMapped) {
                centerZ       = sampleZ(rbW / 2u, rbH / 2u);
                uint32_t entPx = rbW / 2u;
                uint32_t entPy = rbH / 2u;
                if (nonZeroPx > 0) {
                    entPx = (minPx + maxPx) / 2u;
                    entPy = (minPy + maxPy) / 2u;
                } else if (hasFirstEntVert) {
                    float const fx = (firstEntNdcX * 0.5f + 0.5f) * static_cast<float>(rbW);
                    float const fy = (0.5f - firstEntNdcY * 0.5f) * static_cast<float>(rbH);
                    entPx          = static_cast<uint32_t>(std::clamp(static_cast<int>(fx), 0, static_cast<int>(rbW) - 1));
                    entPy          = static_cast<uint32_t>(std::clamp(static_cast<int>(fy), 0, static_cast<int>(rbH) - 1));
                }
                entZ   = sampleZ(entPx, entPy);
                dScene = calcDScene(entZ);
            }

            struct CentSample {
                uint32_t px     = 0;
                uint32_t py     = 0;
                float    sceneZ = -1.0f;
                float    dScene = -1.0f;
                float    dEnt   = 0.0f;
            };
            std::vector<CentSample> visSamples;
            std::vector<CentSample> occSamples;
            for (auto const& slot : slots) {
                if (slot.mode != DrawMode::ThermalEntityMask || slot.ignoreWorldDepth || slot.verts.size() < 3) {
                    continue;
                }
                for (size_t vi = 0; vi + 2 < slot.verts.size(); vi += 3) {
                    auto const& v0 = slot.verts[vi];
                    auto const& v1 = slot.verts[vi + 1];
                    auto const& v2 = slot.verts[vi + 2];
                    float const cw = (v0.clipPos[3] + v1.clipPos[3] + v2.clipPos[3]) / 3.0f;
                    if (!(cw > 0.05f) || !std::isfinite(cw)) continue;
                    float const cx   = (v0.clipPos[0] + v1.clipPos[0] + v2.clipPos[0]) / 3.0f;
                    float const cy   = (v0.clipPos[1] + v1.clipPos[1] + v2.clipPos[1]) / 3.0f;
                    float const ndcX = cx / cw;
                    float const ndcY = cy / cw;
                    if (!std::isfinite(ndcX) || !std::isfinite(ndcY)
                        || ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f) {
                        continue;
                    }
                    float const fx = (ndcX * 0.5f + 0.5f) * static_cast<float>(rbW);
                    float const fy = (0.5f - ndcY * 0.5f) * static_cast<float>(rbH);
                    uint32_t const px =
                        static_cast<uint32_t>(std::clamp(static_cast<int>(fx), 0, static_cast<int>(rbW) - 1));
                    uint32_t const py =
                        static_cast<uint32_t>(std::clamp(static_cast<int>(fy), 0, static_cast<int>(rbH) - 1));
                    uint8_t const mVal = bytes[static_cast<size_t>(py) * thermalRbFootprint.Footprint.RowPitch + px];
                    float const   sz   = sampleZ(px, py);
                    float const   ds   = calcDScene(sz);
                    CentSample const cs{px, py, sz, ds, cw};
                    if (mVal > 0u) {
                        visSamples.push_back(cs);
                    } else {
                        occSamples.push_back(cs);
                    }
                }
            }

            auto summarizeStat = [](std::vector<float>& v, char* buf, size_t cap, char const* fmtStr) {
                if (v.empty()) {
                    std::snprintf(buf, cap, "none");
                    return;
                }
                std::sort(v.begin(), v.end());
                float const mn  = v.front();
                float const med = v[v.size() / 2u];
                float const mx  = v.back();
                std::snprintf(buf, cap, fmtStr, mn, med, mx);
            };
            auto formatGroup = [&](char const* tag, std::vector<CentSample> const& src) -> std::string {
                std::vector<float> zs;
                std::vector<float> ds;
                std::vector<float> de;
                zs.reserve(src.size());
                ds.reserve(src.size());
                de.reserve(src.size());
                for (auto const& c : src) {
                    zs.push_back(c.sceneZ);
                    ds.push_back(c.dScene);
                    de.push_back(c.dEnt);
                }
                char zBuf[48]{};
                char dsBuf[48]{};
                char deBuf[48]{};
                summarizeStat(zs, zBuf, sizeof(zBuf), "%.5f..%.5f..%.5f");
                summarizeStat(ds, dsBuf, sizeof(dsBuf), "%.2f..%.2f..%.2f");
                summarizeStat(de, deBuf, sizeof(deBuf), "%.2f..%.2f..%.2f");
                char outBuf[220]{};
                std::snprintf(
                    outBuf,
                    sizeof(outBuf),
                    "%s=%zu(z=[%s] dS=[%s] dE=[%s])",
                    tag,
                    src.size(),
                    zBuf,
                    dsBuf,
                    deBuf
                );
                return std::string(outBuf);
            };
            auto appendEvenSamples = [](std::string& dst, std::vector<CentSample> const& src, size_t maxCount) {
                if (src.empty() || maxCount == 0u) return;
                size_t const n = std::min(maxCount, src.size());
                for (size_t k = 0; k < n; ++k) {
                    size_t const idx = (n == 1u) ? 0u : ((k * (src.size() - 1u)) / (n - 1u));
                    auto const&  c   = src[idx];
                    char         sBuf[80]{};
                    std::snprintf(
                        sBuf,
                        sizeof(sBuf),
                        "%s(%u,%u z=%.6f dS=%.2f dE=%.2f)",
                        (k == 0u ? "" : ","),
                        c.px,
                        c.py,
                        c.sceneZ,
                        c.dScene,
                        c.dEnt
                    );
                    dst += sBuf;
                }
            };
            if (!visSamples.empty() || !occSamples.empty()) {
                out.thermalDiagDetail = formatGroup("vis", visSamples) + " " + formatGroup("occ", occSamples);
                if (!occSamples.empty()) {
                    out.thermalDiagDetail += " occSamples=[";
                    appendEvenSamples(out.thermalDiagDetail, occSamples, 8u);
                    out.thermalDiagDetail += "]";
                }
                if (!visSamples.empty()) {
                    out.thermalDiagDetail += " visSamples=[";
                    appendEvenSamples(out.thermalDiagDetail, visSamples, 4u);
                    out.thermalDiagDetail += "]";
                }
            }

            if (worldDepth.forceReadback && rbW >= 2u && rbH >= 2u) {
                constexpr uint32_t kPanelSize = 512u;
                constexpr uint32_t kBmpW      = kPanelSize * 2u;
                constexpr uint32_t kBmpH      = kPanelSize;
                constexpr uint32_t kCropSpan  = kPanelSize * 2u;
                uint32_t const     cropX0     = (rbW > kCropSpan)
                    ? std::min(rbW - kCropSpan, (rbW / 2u > kPanelSize) ? (rbW / 2u - kPanelSize) : 0u)
                    : 0u;
                uint32_t const     cropY0     = (rbH > kCropSpan)
                    ? std::min(rbH - kCropSpan, (rbH / 2u > kPanelSize) ? (rbH / 2u - kPanelSize) : 0u)
                    : 0u;

                std::vector<uint8_t> bgr(static_cast<size_t>(kBmpW) * kBmpH * 3u, 0u);
                auto setBgr = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b) {
                    if (x < 0 || x >= static_cast<int>(kBmpW) || y < 0 || y >= static_cast<int>(kBmpH)) return;
                    size_t const off = (static_cast<size_t>(y) * kBmpW + static_cast<size_t>(x)) * 3u;
                    bgr[off + 0]     = b;
                    bgr[off + 1]     = g;
                    bgr[off + 2]     = r;
                };

                for (uint32_t iy = 0; iy < kPanelSize; ++iy) {
                    uint32_t const py = std::min(rbH - 1u, cropY0 + iy * 2u);
                    uint8_t const* mRow = bytes + static_cast<size_t>(py) * thermalRbFootprint.Footprint.RowPitch;
                    for (uint32_t ix = 0; ix < kPanelSize; ++ix) {
                        uint32_t const px = std::min(rbW - 1u, cropX0 + ix * 2u);
                        float const    sz = sampleZ(px, py);
                        float const    ds = calcDScene(sz);
                        auto const     dc = model::scope::encodeThermalDepthDiagColor(sz, ds, worldDepth.minValidSceneZ);
                        setBgr(static_cast<int>(ix), static_cast<int>(iy), dc.r, dc.g, dc.b);

                        bool const lit = mRow[px] > 0u;
                        setBgr(
                            static_cast<int>(kPanelSize + ix),
                            static_cast<int>(iy),
                            lit ? 255u : 20u,
                            lit ? 220u : 20u,
                            lit ? 40u : 30u
                        );
                    }
                }

                auto plotDots = [&](std::vector<CentSample> const& src, uint8_t r, uint8_t g, uint8_t b) {
                    for (auto const& c : src) {
                        if (c.px < cropX0 || c.py < cropY0) continue;
                        uint32_t const ix = (c.px - cropX0) / 2u;
                        uint32_t const iy = (c.py - cropY0) / 2u;
                        if (ix >= kPanelSize || iy >= kPanelSize) continue;
                        for (int dy = -1; dy <= 1; ++dy) {
                            int const py2 = static_cast<int>(iy) + dy;
                            if (py2 < 0 || py2 >= static_cast<int>(kPanelSize)) continue;
                            for (int dx = -1; dx <= 1; ++dx) {
                                int const px2 = static_cast<int>(ix) + dx;
                                if (px2 < 0 || px2 >= static_cast<int>(kPanelSize)) continue;
                                setBgr(static_cast<int>(kPanelSize) + px2, py2, r, g, b);
                            }
                        }
                    }
                };
                plotDots(visSamples, 40u, 255u, 40u);
                plotDots(occSamples, 255u, 40u, 40u);

                int const midX = static_cast<int>((rbW / 2u >= cropX0) ? ((rbW / 2u - cropX0) / 2u) : (kPanelSize / 2u));
                int const midY = static_cast<int>((rbH / 2u >= cropY0) ? ((rbH / 2u - cropY0) / 2u) : (kPanelSize / 2u));
                for (int d = -4; d <= 4; ++d) {
                    setBgr(midX + d, midY, 255u, 255u, 255u);
                    setBgr(midX, midY + d, 255u, 255u, 255u);
                    setBgr(static_cast<int>(kPanelSize) + midX + d, midY, 255u, 255u, 255u);
                    setBgr(static_cast<int>(kPanelSize) + midX, midY + d, 255u, 255u, 255u);
                }

                std::error_code ec;
                std::filesystem::create_directories("logs", ec);
                std::ofstream bmp("logs/tacz_thermal_diag.bmp", std::ios::binary | std::ios::trunc);
                if (bmp) {
                    uint32_t const imgBytes  = kBmpW * kBmpH * 3u;
                    uint32_t const fileBytes = 54u + imgBytes;
                    uint8_t        hdr[54]{};
                    hdr[0] = 'B';
                    hdr[1] = 'M';
                    std::memcpy(hdr + 2, &fileBytes, 4);
                    uint32_t const pxOff = 54u;
                    std::memcpy(hdr + 10, &pxOff, 4);
                    uint32_t const biSize = 40u;
                    std::memcpy(hdr + 14, &biSize, 4);
                    int32_t const biW = static_cast<int32_t>(kBmpW);
                    int32_t const biH = static_cast<int32_t>(kBmpH);
                    std::memcpy(hdr + 18, &biW, 4);
                    std::memcpy(hdr + 22, &biH, 4);
                    uint16_t const planes = 1u;
                    uint16_t const bpp    = 24u;
                    std::memcpy(hdr + 26, &planes, 2);
                    std::memcpy(hdr + 28, &bpp, 2);
                    std::memcpy(hdr + 34, &imgBytes, 4);
                    bmp.write(reinterpret_cast<char const*>(hdr), sizeof(hdr));
                    constexpr size_t kRowBytes = static_cast<size_t>(kBmpW) * 3u;
                    for (int row = static_cast<int>(kBmpH) - 1; row >= 0; --row) {
                        bmp.write(
                            reinterpret_cast<char const*>(bgr.data() + static_cast<size_t>(row) * kRowBytes),
                            static_cast<std::streamsize>(kRowBytes)
                        );
                    }
                    bmp.flush();
                    if (bmp.good()) {
                        out.thermalDiagBmpPath = "logs/tacz_thermal_diag.bmp";
                    }
                }
            }

            D3D12_RANGE const emptyWrite{0, 0};
            if (wdMapped) {
                depthReadback->Unmap(0, &emptyWrite);
            }
            thermalReadback->Unmap(0, &emptyWrite);

            char diagBuf[384];
            if (nonZeroPx == 0) {
                minPx = maxPx = minPy = maxPy = 0;
            }
            std::snprintf(
                diagBuf,
                sizeof(diagBuf),
                "bucket=%d draws=%u verts=%u nonZeroPx=%u maxVal=%u bbox=(%u..%u,%u..%u) mask=%ux%u "
                "centerZ=%.6f entZ=%.6f dScene=%.2f dEnt0=%.2f P22=%.6f P32=%.6f minZ=%.3f flipY=%d fullAds=%d",
                worldDepth.diagBucket,
                thermalDraws,
                thermalVertsDrawn,
                nonZeroPx,
                maxVal,
                minPx,
                maxPx,
                minPy,
                maxPy,
                s.thermalWidth,
                s.thermalHeight,
                centerZ,
                entZ,
                dScene,
                firstEntW,
                worldDepth.signedP22,
                worldDepth.signedP32,
                worldDepth.minValidSceneZ,
                worldDepth.flipDepthY ? 1 : 0,
                worldDepth.fullAds ? 1 : 0
            );
            out.thermalDiag = diagBuf;
        }
    }

    out.drawn = true;
    out.slots = static_cast<uint32_t>(draws.size());
    out.verts = cursorVert;
    return out;
}

void onPreReset(void* directQueuePtr, bool) {
    auto&           s = state();
    std::lock_guard lock(s.mutex);
    if (directQueuePtr) {
        drainQueueLocked(s, static_cast<ID3D12CommandQueue*>(directQueuePtr));
    }
    s.depthStencil.Reset();
    s.dsvWidth        = 0;
    s.dsvHeight       = 0;
    s.worldDepthCopy.Reset();
    s.worldDepthW       = 0;
    s.worldDepthH       = 0;
    s.worldDepthSrcFmt  = 0;
    s.worldDepthCopyFmt = DXGI_FORMAT_UNKNOWN;
    s.worldDepthSamples = 1;
    s.worldDepthQuality = 0;
    writeNullDepthSrvsLocked(s, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
    s.thermalMask.Reset();
    s.thermalWidth              = 0;
    s.thermalHeight             = 0;
    s.thermalState              = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    s.thermalReadbackBucketMask = 0;
    s.sceneCopy.Reset();
    s.sceneCopyWidth  = 0;
    s.sceneCopyHeight = 0;
    s.sceneCopyFormat = DXGI_FORMAT_UNKNOWN;
    s.sceneCopyState  = D3D12_RESOURCE_STATE_COPY_DEST;
    s.cachedRtvPtr.fill(nullptr);
    s.cachedRtvFmt.fill(DXGI_FORMAT_UNKNOWN);
}

void onWorldRelease() {
    auto&           s = state();
    std::lock_guard lock(s.mutex);
    s.pendingClearTextures      = true;
    s.thermalReadbackBucketMask = 0;
}

void onShutdown(void* directQueuePtr) {
    auto&           s = state();
    std::lock_guard lock(s.mutex);
    if (directQueuePtr) {
        drainQueueLocked(s, static_cast<ID3D12CommandQueue*>(directQueuePtr));
    }
    releaseDeviceResourcesLocked(s);
}

std::string backendDiag() {
    auto&           s = state();
    std::lock_guard lock(s.mutex);
    char            buf[160];
    std::snprintf(
        buf,
        sizeof(buf),
        "dev=%d fence=%llu textures=%zu psos=%zu",
        s.device != nullptr ? 1 : 0,
        static_cast<unsigned long long>(s.lastSubmittedFence),
        s.textures.size(),
        s.psoByFmt.size()
    );
    return std::string(buf);
}

} // namespace tacz::client::scopelens::core
