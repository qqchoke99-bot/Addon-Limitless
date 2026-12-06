#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "model/ScopeLensPass.h"

namespace tacz::client::scopelens {

enum class BackendOverride : int {
    Auto       = 0,
    ForceD3D12 = 1,
    ForceB1    = 2,
    Off        = 3,
};

enum class VisionOverride : int {
    Auto            = 0,
    Normal          = 1,
    Nvg             = 2,
    Nvw             = 3,
    ThermalWhiteHot = 4,
    ThermalBlackHot = 5,
    ThermalIronbow  = 6,
};

enum class DrawMode : uint8_t {
    LensMultiply      = 0,
    ReticleAlpha      = 1,
    OpticalLens       = 2,
    RingDepthMask     = 3,
    OcularStencilMask = 4,
    ThermalEntityMask = 5,
};

enum class TexFormat : uint8_t {
    Rgba8    = 0,
    R16Unorm = 1,
    R8Unorm  = 2,
};

struct DrawSlot {
    DrawMode                                       mode             = DrawMode::LensMultiply;
    TexFormat                                      texFormat        = TexFormat::Rgba8;
    uint64_t                                       textureKey       = 0;
    uint32_t                                       texWidth         = 0;
    uint32_t                                       texHeight        = 0;
    std::shared_ptr<std::vector<uint8_t> const>    rgba;
    std::shared_ptr<std::vector<uint16_t> const>   distR16;
    std::vector<model::scope::ScopeLensClipVertex> verts;
    float                                          intensity        = 1.0f;
    float                                          tint[3]          = {1.0f, 1.0f, 1.0f};
    float                                          alphaMul         = 1.0f;
    float                                          alphaCutoff      = 0.1f;
    uint8_t                                        stencilRef       = 0;
    bool                                           ignoreWorldDepth = false;
    bool                                           fullAds          = false;
    float                                          entityProjY      = 0.0f;
    float                                          fallbackProjP22  = 0.0f;
    float                                          fallbackProjP32  = 0.0f;
    float                                          lensCenterU      = 0.5f;
    float                                          lensCenterV      = 0.5f;
    float                                          distortion       = 0.0f;
    float                                          aberration       = 0.0f;
    float                                          edgeWidth        = 0.35f;
    float                                          vignetteStrength = 0.0f;
    float                                          vignetteWidth    = 0.35f;
    int                                            visionMode       = 0;
    float                                          visionGain       = 3.0f;
    float                                          visionNoise      = 0.025f;
    float                                          sensorTime       = 0.0f;
};

void enable();
void disable();
void releaseWorld();
void onRenderFrameState(int lighting, bool arkeActive);

bool            isD3D12Ready();
BackendOverride getBackendOverride();
void            setBackendOverride(BackendOverride mode);
VisionOverride  getVisionOverride();
void            setVisionOverride(VisionOverride mode);
bool            isThermalVisionOverride();
void            setThermalDebugBox(bool enabled);
bool            getThermalDebugBox();

bool        submitFrame(std::vector<DrawSlot>&& slots);
bool        hasStagedFrame();
bool        appendPostHudSlots(std::vector<DrawSlot>&& slots);
void        registerFrameEndCallback(void (*fn)());
void        requestDepthProbe();
std::string statusSummary();

} // namespace tacz::client::scopelens
