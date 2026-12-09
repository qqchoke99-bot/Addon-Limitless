#include "client/render/ScopeTechProbe.h"
#include "client/render/ScopeLensD3D12.h"
#include "client/render/SkinnedPbrDraw.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>

#include <fmt/format.h>
#include <glm/glm.hpp>

#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/command/ClientCommandRegisterEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/model/models/SkinnedMesh.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/actor/ActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/client/renderer/ptexture/LightTexture.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/AlphaUsage.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/TextureSetLayerType.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/core_graphics/enums/RenderState.h"
#include "mc/deps/core_graphics/enums/StencilOp.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialVariants.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/MeshData.h"
#include "mc/deps/minecraft_renderer/renderer/RenderMaterial.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientPBRTextureData.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/MERSUniformData.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/external/bgfx/Context.h"
#include "mc/external/bgfx/Frame.h"
#include "mc/external/bgfx/RendererContextD3D12.h"
#include "mc/external/bgfx/View.h"
#include "mc/external/bgfx/ViewStats.h"
#include "mc/external/bgfx/bgfx.h"
#include "mc/server/commands/CommandFlag.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/server/commands/CommandRegistry.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"

#include "mod/TaczMod.h"
#include "model/BulletHole.h"
#include "model/HeldLighting.h"

namespace tacz::client::scopeprobe {

struct D3D12ResourceInfo {
    bool     valid   = false;
    uint64_t width   = 0;
    uint32_t height  = 0;
    int      format  = 0;
    uint32_t samples = 0;
    uint32_t flags   = 0;
};

struct SwapChainInfo {
    bool     valid       = false;
    uint32_t width       = 0;
    uint32_t height      = 0;
    int      format      = 0;
    uint32_t bufferCount = 0;
    uint32_t curIndex    = 0;
};

D3D12ResourceInfo queryD3D12ResourceDesc(void* resourcePtr);
SwapChainInfo     querySwapChainInfo(void* swapChainPtr);

namespace {

using TextureVariant = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;

using BgfxSubmitFn =
    void (bgfx::d3d12::RendererContextD3D12::*)(bgfx::Frame*, bgfx::ClearQuad&, bgfx::TextVideoMemBlitter&);
static_assert(std::is_same_v<decltype(&bgfx::d3d12::RendererContextD3D12::$submit), BgfxSubmitFn>);

using ActorRenderFn = void (ActorRenderDispatcher::*)(BaseActorRenderContext&, Actor&, bool);
static_assert(
    std::is_same_v<decltype(static_cast<ActorRenderFn>(&ActorRenderDispatcher::render)), ActorRenderFn>
);

using SkinnedMeshDrawFn = void (SkinnedMesh::*)(
    ScreenContext&,
    dragon::RenderMetadata const&,
    RenderController const*,
    uint,
    MaterialVariants const&,
    ClientPBRTextureData const&,
    SortedMeshDrawList*,
    std::optional<glm::mat4x4> const&,
    std::optional<MERSUniformData> const&,
    ShadowContext,
    bool
);
static_assert(std::is_same_v<decltype(&SkinnedMesh::draw), SkinnedMeshDrawFn>);

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

std::mutex probeMutex;

// --- Shared Lighting & Dump State ---
std::atomic<int>  currentLightingMode{-1};
std::atomic<bool> currentArkeActive{false};
std::atomic<bool> currentAdsActive{false};
std::atomic<bool> stencilInfoDumped{false};
std::atomic<bool> stencilTestEnabled{false};
std::atomic<int>  stencilTestLoggedLighting{-1};

// Track one auto-dump per active ADS gameplay pipeline bucket (0=Normal, 1=RTX, 2=Vibrant, 3=ARKE) plus manual triggers.
std::atomic<uint8_t> bgfxAdsDumpedMask{0};
std::atomic<bool>    bgfxManualDumpRequested{false};

std::atomic<int>                thermalDumpRemaining{8};
std::unordered_set<std::string> dumpedActorTypes;

// --- Command Registration ---
ll::event::ListenerPtr clientCommandListener;

// --- Probe A: Material Helpers & Cloned Stencil Test State ---
bool isResolved(mce::MaterialPtr const& mat) {
    auto const* info = mat.mRenderMaterialInfoPtr.get();
    return info && info->mPtr.get() != nullptr;
}

std::optional<mce::MaterialPtr> resolveGroupMaterial(char const* name) {
    mce::MaterialPtr mat(mce::RenderMaterialGroup::switchable(), HashedString{name});
    if (isResolved(mat)) return mat;
    mce::MaterialPtr fallback(mce::RenderMaterialGroup::common(), HashedString{name});
    if (isResolved(fallback)) return fallback;
    return std::nullopt;
}

mce::MaterialPtr const* resolveMovingBlockMaterial(IClientInstance& client, BlockRenderLayer layer) {
    auto& dispatcher = client.getBlockEntityRenderDispatcher();
    auto* moving     = static_cast<MovingBlockActorRenderer*>(
        dispatcher.mRenderers.get()[BlockActorRendererId::MovingBlock].get()
    );
    if (!moving) return nullptr;
    auto const& mat = moving->mBlockMaterials[static_cast<int>(layer)].get();
    return isResolved(mat) ? &mat : nullptr;
}

void logMaterialDescriptor(char const* label, mce::MaterialPtr const& mat) {
    auto const* info = mat.mRenderMaterialInfoPtr.get();
    auto*       rm   = info ? info->mPtr.get() : nullptr;
    if (!rm) {
        logger().info("[probe-A] material={} resolved=0", label);
        return;
    }
    auto const& ds   = rm->depthStencilStateDescription.get();
    auto const& bl   = rm->blendStateDescription.get();
    auto const& ff   = ds.frontFace.get();
    auto const& bf   = ds.backFace.get();
    auto const  mtyp = rm->getMaterialType();
    logger().info(
        "[probe-A] mat={} full=\"{}\" stateMask=0x{:04x} matType={} blend(en={},src={},dst={},mask=0x{:x}) "
        "depth(test={},func={},wMask={}) stencil(test={},rMask=0x{:x},wMask=0x{:x},ref={},orig={},ovw={}) "
        "front(fn={},dpFail={},pass={},fail={}) back(fn={},dpFail={},pass={},fail={})",
        label,
        rm->mFullMaterialName.get(),
        static_cast<uint16_t>(rm->mStateMask),
        mtyp ? static_cast<int>(*mtyp) : -1,
        bl.enableBlend,
        static_cast<int>(bl.blendSource),
        static_cast<int>(bl.blendDestination),
        static_cast<unsigned>(bl.colorWriteMask),
        ds.depthTestEnabled,
        static_cast<int>(ds.depthFunc),
        static_cast<int>(ds.depthWriteMask),
        ds.stencilTestEnabled,
        ds.stencilReadMask,
        ds.stencilWriteMask,
        static_cast<unsigned>(ds.stencilRef),
        static_cast<unsigned>(ds.originalStencilRef),
        ds.overwroteStencilRef,
        static_cast<int>(ff.stencilFunc),
        static_cast<int>(ff.stencilDepthFailOp),
        static_cast<int>(ff.stencilPassOp),
        static_cast<int>(ff.stencilFailOp),
        static_cast<int>(bf.stencilFunc),
        static_cast<int>(bf.stencilDepthFailOp),
        static_cast<int>(bf.stencilPassOp),
        static_cast<int>(bf.stencilFailOp)
    );
}

void dumpVanillaStencilMaterials() {
    static constexpr std::array<char const*, 6> kNames = {
        "shadow_front",
        "shadow_back",
        "shadow_overlay",
        "entity_alphatest",
        "moving_block_alphatest",
        "moving_block_blend",
    };
    for (char const* name : kNames) {
        if (auto mat = resolveGroupMaterial(name)) {
            logMaterialDescriptor(name, *mat);
        } else {
            logger().info("[probe-A] mat={} groupLookup=missing", name);
        }
    }
    if (auto client = ll::service::getClientInstance()) {
        if (auto* mbAlpha = resolveMovingBlockMaterial(*client, BlockRenderLayer::RenderlayerAlphatest)) {
            logMaterialDescriptor("moving_renderer_alphatest", *mbAlpha);
        }
        if (auto* mbBlend = resolveMovingBlockMaterial(*client, BlockRenderLayer::RenderlayerBlend)) {
            logMaterialDescriptor("moving_renderer_blend", *mbBlend);
        }
    }
}

struct ProbeStencilState {
    bool                                     built    = false;
    bool                                     failed   = false;
    int                                      lighting = -1;
    std::string                              parentName;
    std::shared_ptr<mce::RenderMaterialInfo> controlInfo;
    std::shared_ptr<mce::RenderMaterialInfo> testInfo;
    std::optional<mce::MaterialPtr>          shadowBackMat;
    std::optional<mce::MaterialPtr>          shadowOverlayMat;
    std::optional<mce::MaterialPtr>          shadowFrontMat;
    std::optional<mce::MaterialPtr>          controlMat;
    std::optional<mce::MaterialPtr>          testMat;
    std::unique_ptr<mce::Mesh>               controlQuad;
    std::unique_ptr<mce::Mesh>               leftWriteQuad;
    std::unique_ptr<mce::Mesh>               leftOverlayQuad;
    std::unique_ptr<mce::Mesh>               leftClearQuad;
    std::unique_ptr<mce::Mesh>               centerWriteQuad;
    std::unique_ptr<mce::Mesh>               centerTestQuad;
    std::unique_ptr<mce::Mesh>               centerClearQuad;
    std::weak_ptr<mce::TextureGroup>         texOwner;
    std::unique_ptr<ResourceLocation>        texLoc;
    TextureVariant                           whiteTex;

    void reset() {
        controlQuad.reset();
        leftWriteQuad.reset();
        leftOverlayQuad.reset();
        leftClearQuad.reset();
        centerWriteQuad.reset();
        centerTestQuad.reset();
        centerClearQuad.reset();
        whiteTex = {};
        if (auto owner = texOwner.lock(); owner && texLoc) {
            owner->unloadTexture(*texLoc, false);
        }
        texLoc.reset();
        texOwner.reset();
        shadowBackMat.reset();
        shadowOverlayMat.reset();
        shadowFrontMat.reset();
        controlMat.reset();
        testMat.reset();
        controlInfo.reset();
        testInfo.reset();
        parentName.clear();
        lighting = -1;
        built    = false;
        failed   = false;
    }
};

auto& probeStencilState = *new ProbeStencilState;

mce::MaterialPtr makeClonedMaterial(
    mce::MaterialPtr const&                  parentPtr,
    std::shared_ptr<mce::RenderMaterialInfo>& infoOut,
    char const*                               tag
) {
    infoOut              = std::make_shared<mce::RenderMaterialInfo>();
    infoOut->mHashedName = HashedString{tag};
    infoOut->mPtr        = std::make_unique<mce::RenderMaterial>(*parentPtr.mRenderMaterialInfoPtr->mPtr);
    mce::MaterialPtr out(parentPtr);
    out.mRenderMaterialInfoPtr = infoOut;
    return out;
}

std::unique_ptr<mce::Mesh> buildCameraQuad(
    ScreenContext& screen,
    float          centerX,
    float          centerY,
    float          z,
    float          halfSize,
    float          r,
    float          g,
    float          b,
    float          a,
    bool           doubleSided,
    bool           useMovingBlockFields
) {
    int const  vertCount = doubleSided ? 8 : 4;
    Tessellator tess(screen.tessellator.mBufferResourceService);
    tess.begin({}, mce::PrimitiveMode::QuadList, vertCount, false);
    tess.color(r, g, b, a);
    auto emit = [&](float x, float y, float u, float v, float nz) {
        tess.mNextUV[0]  = glm::vec2(u, v);
        tess.mNextNormal = glm::vec4(0.f, 0.f, nz, 0.f);
        if (useMovingBlockFields) {
            tess.mNextUV[1]         = glm::vec2(15.f / 16.f, 15.f / 16.f);
            tess.mNextPBRTextureIdx = 65535;
        }
        tess.vertex(centerX + x, centerY + y, z);
    };
    emit(-halfSize, -halfSize, 0.f, 1.f, 1.f);
    emit(halfSize, -halfSize, 1.f, 1.f, 1.f);
    emit(halfSize, halfSize, 1.f, 0.f, 1.f);
    emit(-halfSize, halfSize, 0.f, 0.f, 1.f);
    if (doubleSided) {
        emit(-halfSize, halfSize, 0.f, 0.f, -1.f);
        emit(halfSize, halfSize, 1.f, 0.f, -1.f);
        emit(halfSize, -halfSize, 1.f, 1.f, -1.f);
        emit(-halfSize, -halfSize, 0.f, 1.f, -1.f);
    }
    auto const fields = useMovingBlockFields ? static_cast<SupplementaryFieldAutoGenerationMode>(3)
                                             : SupplementaryFieldAutoGenerationMode::None;
    return std::make_unique<mce::Mesh>(tess.end(Tessellator::UploadMode::Buffered, "tacz probe stencil quad", fields));
}

bool ensureProbeStencilState(BaseActorRenderContext& context, int lighting) {
    auto group = context.mClientInstance.getTextureGroup();
    if (!group) return false;
    if (probeStencilState.built && probeStencilState.lighting == lighting
        && probeStencilState.texOwner.lock() == group) {
        return !probeStencilState.failed;
    }
    probeStencilState.reset();
    probeStencilState.lighting = lighting;
    probeStencilState.built    = true;

    try {
        auto shadowBackOpt    = resolveGroupMaterial("shadow_back");
        auto shadowFrontOpt   = resolveGroupMaterial("shadow_front");
        auto shadowOverlayOpt = resolveGroupMaterial("shadow_overlay");
        if (!shadowBackOpt || !shadowFrontOpt || !shadowOverlayOpt) {
            logger().warn("[probe-A] Cannot build 3-zone stencil test: shadow_back/front/overlay missing");
            probeStencilState.failed = true;
            return false;
        }
        probeStencilState.shadowBackMat    = *shadowBackOpt;
        probeStencilState.shadowFrontMat   = *shadowFrontOpt;
        probeStencilState.shadowOverlayMat = *shadowOverlayOpt;

        auto const& sbDs        = shadowBackOpt->mRenderMaterialInfoPtr->mPtr->depthStencilStateDescription.get();
        auto const& sfDs        = shadowFrontOpt->mRenderMaterialInfoPtr->mPtr->depthStencilStateDescription.get();
        auto const& soDs        = shadowOverlayOpt->mRenderMaterialInfoPtr->mPtr->depthStencilStateDescription.get();
        uint8_t const writeRef  = sbDs.stencilRef;
        auto const    overlayFn = soDs.frontFace.get().stencilFunc;
        auto const    depthNone = sfDs.depthWriteMask;
        logger().info(
            "[probe-A] 3-zone vanilla shadow_back writeRef={} writeMask=0x{:x} overlayFn={} overlayRef={} overlayMask=0x{:x}",
            static_cast<unsigned>(writeRef),
            sbDs.stencilWriteMask,
            static_cast<int>(overlayFn),
            static_cast<unsigned>(soDs.stencilRef),
            soDs.stencilReadMask
        );

        std::optional<mce::MaterialPtr> parentOpt;
        if (lighting == 2) {
            if (auto* mb = resolveMovingBlockMaterial(context.mClientInstance, BlockRenderLayer::RenderlayerAlphatest)) {
                parentOpt                    = *mb;
                probeStencilState.parentName = "moving_renderer_alphatest";
            }
        }
        if (!parentOpt) {
            parentOpt                    = resolveGroupMaterial("entity_alphatest");
            probeStencilState.parentName = "entity_alphatest";
        }
        if (!parentOpt) {
            logger().warn("[probe-A] No parent material for cloned stencil test");
            probeStencilState.failed = true;
            return false;
        }

        constexpr uint16_t kCommonFlags =
            static_cast<uint16_t>(mce::RenderState::DisableDepthTest)
            | static_cast<uint16_t>(mce::RenderState::DisableDepthWrite)
            | static_cast<uint16_t>(mce::RenderState::DisableCulling)
            | static_cast<uint16_t>(mce::RenderState::EnableStencilTest);
        constexpr uint16_t kClearMask = static_cast<uint16_t>(mce::RenderState::Blending);

        // Right zone: non-stencil control material (yellow square) to prove camera-locked draw visibility.
        probeStencilState.controlMat =
            makeClonedMaterial(*parentOpt, probeStencilState.controlInfo, "tacz_probe_stencil_control");
        {
            auto& rm = *probeStencilState.controlInfo->mPtr;
            auto  m  = (static_cast<uint16_t>(rm.mStateMask)
                       & ~(kClearMask | static_cast<uint16_t>(mce::RenderState::DisableColorWrite)
                           | static_cast<uint16_t>(mce::RenderState::DisableAlphaWrite)
                           | static_cast<uint16_t>(mce::RenderState::EnableStencilTest)
                           | static_cast<uint16_t>(mce::RenderState::StencilWrite)))
                    | static_cast<uint16_t>(mce::RenderState::DisableDepthTest)
                    | static_cast<uint16_t>(mce::RenderState::DisableDepthWrite)
                    | static_cast<uint16_t>(mce::RenderState::DisableCulling);
            rm.mStateMask                            = static_cast<mce::RenderState>(m);
            rm.blendStateDescription->enableBlend    = false;
            rm.blendStateDescription->colorWriteMask = 0x0Fu;
            auto& ds                                 = rm.depthStencilStateDescription.get();
            ds.depthTestEnabled                      = false;
            ds.depthWriteMask                        = depthNone;
            ds.stencilTestEnabled                    = false;
        }

        // Center zone test material: read bit 0x01 written by vanilla shadow_back (Equal 1).
        probeStencilState.testMat =
            makeClonedMaterial(*parentOpt, probeStencilState.testInfo, "tacz_probe_stencil_test");
        {
            auto& rm = *probeStencilState.testInfo->mPtr;
            auto  m  = (static_cast<uint16_t>(rm.mStateMask)
                       & ~(kClearMask | static_cast<uint16_t>(mce::RenderState::DisableColorWrite)
                           | static_cast<uint16_t>(mce::RenderState::DisableAlphaWrite)
                           | static_cast<uint16_t>(mce::RenderState::StencilWrite)))
                    | kCommonFlags;
            rm.mStateMask                            = static_cast<mce::RenderState>(m);
            rm.blendStateDescription->enableBlend    = false;
            rm.blendStateDescription->colorWriteMask = 0x0Fu;
            auto& ds                                 = rm.depthStencilStateDescription.get();
            ds.depthTestEnabled                      = false;
            ds.depthWriteMask                        = depthNone;
            ds.stencilTestEnabled                    = true;
            ds.stencilReadMask                       = 0x01u;
            ds.stencilWriteMask                      = 0x00u;
            ds.stencilRef                            = writeRef;
            ds.originalStencilRef                    = writeRef;
            ds.overwroteStencilRef                   = true;
            mce::StencilFaceDescription face{};
            face.stencilFunc        = overlayFn;
            face.stencilDepthFailOp = mce::StencilOp::Keep;
            face.stencilPassOp      = mce::StencilOp::Keep;
            face.stencilFailOp      = mce::StencilOp::Keep;
            ds.frontFace            = face;
            ds.backFace             = face;
        }

        // 1x1 white texture for controlMat & testMat
        std::array<uint8_t, 4> whitePx{255, 255, 255, 255};
        mce::Image             img(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
        img.mAlphaUsage = mce::AlphaUsage::Transparent;
        img.setRawImage(mce::Blob(whitePx.data(), whitePx.size()));
        cg::ImageBuffer imgBuf(std::move(img));
        probeStencilState.texLoc = std::make_unique<ResourceLocation>(
            Core::PathView("tacz/runtime/probe/stencil_white"),
            ResourceFileSystem::Raw
        );
        auto& tex                  = group->uploadTexture(*probeStencilState.texLoc, std::move(imgBuf));
        probeStencilState.texOwner = group;
        probeStencilState.whiteTex = mce::TexturePtr(tex, *probeStencilState.texLoc, cg::TextureSetLayerType::Color);

        constexpr float kProbeZ    = -0.12f;
        constexpr float kHalfSmall = 0.0075f;
        constexpr float kHalfBig   = 0.015f;
        constexpr float kLeftX     = -0.042f;
        constexpr float kCenterX   = 0.0f;
        constexpr float kRightX    = +0.042f;
        bool const      isMovingBlock = (probeStencilState.parentName == "moving_renderer_alphatest");

        // Left zone: unmodified vanilla shadow_back (write) -> shadow_overlay (magenta tint) -> shadow_front (clear)
        probeStencilState.leftWriteQuad = buildCameraQuad(
            context.mScreenContext, kLeftX, 0.f, kProbeZ, kHalfSmall, 1.f, 1.f, 1.f, 1.f, true, false
        );
        probeStencilState.leftOverlayQuad = buildCameraQuad(
            context.mScreenContext, kLeftX, 0.f, kProbeZ, kHalfBig, 1.f, 0.15f, 1.f, 1.f, true, false
        );
        probeStencilState.leftClearQuad = buildCameraQuad(
            context.mScreenContext, kLeftX, 0.f, kProbeZ, kHalfBig, 1.f, 1.f, 1.f, 1.f, true, false
        );

        // Center zone: vanilla shadow_back (write) -> cloned gun material test (cyan) -> shadow_front (clear)
        probeStencilState.centerWriteQuad = buildCameraQuad(
            context.mScreenContext, kCenterX, 0.f, kProbeZ, kHalfSmall, 1.f, 1.f, 1.f, 1.f, true, false
        );
        probeStencilState.centerTestQuad = buildCameraQuad(
            context.mScreenContext, kCenterX, 0.f, kProbeZ, kHalfBig, 0.f, 1.f, 1.f, 1.f, true, isMovingBlock
        );
        probeStencilState.centerClearQuad = buildCameraQuad(
            context.mScreenContext, kCenterX, 0.f, kProbeZ, kHalfBig, 1.f, 1.f, 1.f, 1.f, true, false
        );

        // Right zone: control square (yellow, no stencil)
        probeStencilState.controlQuad = buildCameraQuad(
            context.mScreenContext, kRightX, 0.f, kProbeZ, kHalfSmall, 1.f, 1.f, 0.f, 1.f, true, isMovingBlock
        );

        logMaterialDescriptor("probe_control", *probeStencilState.controlMat);
        logMaterialDescriptor("probe_test", *probeStencilState.testMat);
        return true;
    } catch (std::exception const& e) {
        logger().error("[probe-A] 3-zone stencil setup failed: {}", e.what());
        probeStencilState.failed = true;
        return false;
    } catch (...) {
        logger().error("[probe-A] 3-zone stencil setup failed (unknown exception)");
        probeStencilState.failed = true;
        return false;
    }
}

// --- Probe B2: bgfx D3D12 Submit Hook (Strictly Read-Only) ---
void logD3D12Resource(char const* tag, void* res) {
    auto const info = queryD3D12ResourceDesc(res);
    if (!info.valid) {
        logger().info("[probe-B2] {} = null", tag);
        return;
    }
    logger().info(
        "[probe-B2] {} = ptr={} {}x{} fmt={} samples={} flags=0x{:x}",
        tag,
        fmt::ptr(res),
        info.width,
        info.height,
        info.format,
        info.samples,
        info.flags
    );
}

void inspectBgfxFrame(
    bgfx::d3d12::RendererContextD3D12& renderer,
    bgfx::Frame const*                 frame,
    SwapChainInfo const&               scBefore,
    bool                               isManual
) {
    if (!frame) return;
    auto const& res         = renderer.m_resolution.get();
    uint const  bbIdx       = renderer.m_backBufferColorIdx;
    uint16_t    numViewStat = frame->m_numViewStats;
    int const   lighting    = currentLightingMode.load(std::memory_order_relaxed);
    bool const  arke        = currentArkeActive.load(std::memory_order_relaxed);
    bool const  ads         = currentAdsActive.load(std::memory_order_relaxed);
    logger().info(
        "[probe-B2] frame={} lighting={} arke={} ads={} manual={} res={}x{} threads={} bbIdx={} "
        "scBefore(valid={},idx={},fmt={},bufs={},{}x{}) renderItems={} blitItems={} viewStats={} dev={} sc={}",
        frame->m_frameNum,
        lighting,
        arke,
        ads,
        isManual,
        res.width,
        res.height,
        renderer.m_numRecordingThreads,
        bbIdx,
        scBefore.valid,
        scBefore.curIndex,
        scBefore.format,
        scBefore.bufferCount,
        scBefore.width,
        scBefore.height,
        frame->m_numRenderItems,
        frame->m_numBlitItems,
        numViewStat,
        renderer.m_device != nullptr,
        renderer.m_swapChain != nullptr
    );
    auto const& bbArr = renderer.m_backBufferColor;
    logger().info(
        "[probe-B2] backBuffers=[{}, {}, {}]",
        fmt::ptr(bbArr[0]),
        fmt::ptr(bbArr[1]),
        fmt::ptr(bbArr[2])
    );
    if (bbIdx < 3) logD3D12Resource("backBufferColor[cur]", bbArr[bbIdx]);
    logD3D12Resource("backBufferDepthStencil", renderer.m_backBufferDepthStencil);
    logD3D12Resource("msaaRenderTarget", renderer.m_msaaRenderTarget);

    auto&       iface = static_cast<bgfx::RendererContextI&>(renderer);
    auto const* vtbl  = *reinterpret_cast<void* const* const*>(&iface);
    using GetRendererNameFn = char const* (__fastcall*)(void const*);
    char const* rname = vtbl ? reinterpret_cast<GetRendererNameFn>(vtbl[4])(&iface) : nullptr;
    bool const  canQueryInternal =
        (vtbl != nullptr && rname != nullptr && std::string_view(rname).find("Direct3D") != std::string_view::npos);
    using GetInternalFn = uint64(__fastcall*)(void*, uint16_t);

    bgfx::Context*               ctx     = bgfx::s_ctx();
    uint16_t const               numStat = std::min<uint16_t>(numViewStat, 256);
    std::array<std::string, 256> statNames;
    for (uint16_t i = 0; i < numStat; ++i) {
        auto const&    vs  = frame->m_viewStats[i].get();
        uint16_t const vid = vs.view;
        if (vid < 256) {
            char nameBuf[257]{};
            std::memcpy(nameBuf, vs.name, 256);
            statNames[vid] = nameBuf;
        }
    }

    std::array<uint32_t, 256> drawsByRemapped{};
    uint32_t const            numItems = std::min<uint32_t>(frame->m_numRenderItems, 65536u);
    for (uint32_t i = 0; i < numItems; ++i) {
        uint64_t const sortKey  = frame->m_sortKeys[i];
        uint8_t const  remapped = static_cast<uint8_t>((sortKey >> 56) & 0xFFu);
        ++drawsByRemapped[remapped];
    }

    for (uint16_t order = 0; order < 256; ++order) {
        uint16_t const rawRemap = frame->m_viewRemap[order];
        uint16_t const vid      = rawRemap < 256 ? rawRemap : order;
        auto const&    v        = frame->m_view[vid].get();
        uint16_t       fbh      = 0xFFFFu;
        std::memcpy(&fbh, &v.m_fbh, sizeof(uint16_t));
        uint16_t rect[4]{};
        std::memcpy(rect, &v.m_rect, sizeof(rect));
        uint32_t const draws = drawsByRemapped[order];
        if (draws == 0 && fbh == 0xFFFFu && statNames[vid].empty()) {
            continue;
        }

        std::array<float, 16> proj{};
        std::memcpy(proj.data(), &v.m_proj, sizeof(proj));
        char const* projKind = "other";
        if (std::abs(proj[15] - 1.0f) < 0.01f) {
            projKind = "ortho";
        } else if (std::abs(proj[15]) < 0.01f
                   && (std::abs(proj[11] + 1.0f) < 0.01f || std::abs(proj[11] - 1.0f) < 0.01f)) {
            projKind = "persp";
        }

        bool        isWin = false;
        std::string rtsStr;
        if (ctx && fbh < 128) {
            auto const& fbRef = ctx->m_frameBufferRef[fbh].get();
            isWin             = fbRef.m_window;
            uint16_t th[8]{};
            std::memcpy(th, &fbRef.un.get().m_th, sizeof(th));
            for (int a = 0; a < 8; ++a) {
                if (th[a] == 0xFFFFu) continue;
                if (!rtsStr.empty()) rtsStr += ",";
                if (fbh == 0 && th[a] == 0) {
                    rtsStr += "0(default-bb)";
                    continue;
                }
                if (canQueryInternal && th[a] > 0 && th[a] < 4096) {
                    uint64 const rawRes = reinterpret_cast<GetInternalFn>(vtbl[33])(&iface, th[a]);
                    void* const  resPtr = reinterpret_cast<void*>(rawRes);
                    auto const   rinfo  = queryD3D12ResourceDesc(resPtr);
                    std::string  tag;
                    if (bbIdx < 3 && resPtr == bbArr[bbIdx]) {
                        tag = "==BB";
                    } else {
                        for (uint32_t k = 0; k < 3; ++k) {
                            if (resPtr && resPtr == bbArr[k]) {
                                tag = fmt::format("==BB[{}]", k);
                                break;
                            }
                        }
                    }
                    if (resPtr && resPtr == renderer.m_backBufferDepthStencil) tag += "==DS";
                    if (rinfo.valid) {
                        rtsStr += fmt::format(
                            "{}({},{}x{},fmt={},s={},fl=0x{:x}{})",
                            th[a],
                            fmt::ptr(resPtr),
                            rinfo.width,
                            rinfo.height,
                            rinfo.format,
                            rinfo.samples,
                            rinfo.flags,
                            tag
                        );
                    } else {
                        rtsStr += fmt::format("{}({})", th[a], fmt::ptr(resPtr));
                    }
                } else {
                    rtsStr += std::to_string(th[a]);
                }
            }
        }
        logger().info(
            "[probe-B2] ord={:03d} vid={:3d} draws={} rect=({},{},{}x{}) fbh={} win={} mode={} "
            "proj={}({:.3f},{:.3f},{:.5f},{:.5f},{:.1f}) rts=[{}]",
            order,
            vid,
            draws,
            rect[0],
            rect[1],
            rect[2],
            rect[3],
            fbh,
            isWin ? 1 : 0,
            static_cast<unsigned>(v.m_mode),
            projKind,
            proj[0],
            proj[5],
            proj[10],
            proj[14],
            proj[15],
            rtsStr
        );
    }
}

bool bgfxSubmitHooked  = false;
bool actorRenderHooked = false;
bool skinnedDrawHooked = false;

LL_TYPE_INSTANCE_HOOK(
    BgfxD3D12SubmitProbeHook,
    ll::memory::HookPriority::Normal,
    bgfx::d3d12::RendererContextD3D12,
    &bgfx::d3d12::RendererContextD3D12::$submit,
    void,
    bgfx::Frame*               _render,
    bgfx::ClearQuad&           _clearQuad,
    bgfx::TextVideoMemBlitter& _textVideoMemBlitter
) {
    bool          dumped   = false;
    SwapChainInfo scBefore{};
    if (_render) {
        bool const manual   = bgfxManualDumpRequested.exchange(false, std::memory_order_acq_rel);
        int const  lighting = currentLightingMode.load(std::memory_order_relaxed);
        bool const arke     = currentArkeActive.load(std::memory_order_relaxed);
        bool const ads      = currentAdsActive.load(std::memory_order_relaxed);
        int const  bucket   = (lighting == 0 && arke) ? 3 : lighting;
        bool       autoArm  = false;
        if (ads && _render->m_numRenderItems >= 30 && bucket >= 0 && bucket <= 3) {
            uint8_t const bit = static_cast<uint8_t>(1u << bucket);
            if ((bgfxAdsDumpedMask.fetch_or(bit, std::memory_order_acq_rel) & bit) == 0) {
                autoArm = true;
            }
        }
        if (manual || autoArm) {
            dumped   = true;
            scBefore = querySwapChainInfo(this->m_swapChain);
            try {
                std::lock_guard lock(probeMutex);
                inspectBgfxFrame(*this, _render, scBefore, manual);
            } catch (std::exception const& e) {
                logger().warn("[probe-B2] inspect failed: {}", e.what());
            } catch (...) {
                logger().warn("[probe-B2] inspect failed (unknown exception)");
            }
        }
    }
    origin(_render, _clearQuad, _textVideoMemBlitter);
    if (dumped && _render) {
        auto const scAfter         = querySwapChainInfo(this->m_swapChain);
        bool const presentInSubmit = scBefore.valid && scAfter.valid && (scBefore.curIndex != scAfter.curIndex);
        logger().info(
            "[probe-B2] post-submit frame={} bbIdxAfter={} scIdxBefore={} scIdxAfter={} presentInSubmit={}",
            _render->m_frameNum,
            this->m_backBufferColorIdx,
            scBefore.curIndex,
            scAfter.curIndex,
            presentInSubmit
        );
    }
}

// --- Probe C: Entity SkinnedMesh CPU Vertex Inspector (Strictly Read-Only) ---
thread_local std::string currentActorType;
thread_local int         currentActorDepth = 0;

struct MeshProbeStats {
    bool     valid   = false;
    uint     vtx     = 0;
    size_t   pos     = 0;
    size_t   boneIds = 0;
    size_t   raw     = 0;
    uint16_t stride  = 0;
    uint16_t mask    = 0;
    uint8_t  split   = 0;
};

MeshProbeStats readMeshStats(mce::Mesh const& mesh) {
    MeshProbeStats s;
    s.valid = mesh.isValid();
    if (!s.valid) return s;
    s.vtx               = mesh.mVertexCount.get().value_or(0);
    auto const& data    = mesh.mMeshData.get();
    s.pos               = data.mPositions.get().size();
    s.boneIds           = data.mBoneId0s.get().size();
    s.raw               = mesh.mRawData.get().size();
    std::array<unsigned char, 110> layout{};
    std::memcpy(layout.data(), &mesh.mVertexLayout, layout.size());
    std::memcpy(&s.mask, layout.data(), sizeof(uint16_t));
    std::memcpy(&s.stride, layout.data() + 0x20, sizeof(uint16_t));
    s.split = layout[0x6c];
    return s;
}

LL_TYPE_INSTANCE_HOOK(
    ActorRenderProbeHook,
    ll::memory::HookPriority::Normal,
    ActorRenderDispatcher,
    static_cast<ActorRenderFn>(&ActorRenderDispatcher::render),
    void,
    BaseActorRenderContext& entityRenderContext,
    Actor&                  entity,
    bool                    ignoreLighting
) {
    struct Guard {
        std::string prevType;
        int         prevDepth;
        Guard(std::string const& next) : prevType(std::move(currentActorType)), prevDepth(currentActorDepth) {
            currentActorType  = next;
            currentActorDepth = prevDepth + 1;
        }
        ~Guard() {
            currentActorType  = std::move(prevType);
            currentActorDepth = prevDepth;
        }
    };
    if (thermalDumpRemaining.load(std::memory_order_relaxed) > 0) {
        Guard const guard(entity.getTypeName());
        origin(entityRenderContext, entity, ignoreLighting);
    } else {
        origin(entityRenderContext, entity, ignoreLighting);
    }
}

LL_TYPE_INSTANCE_HOOK(
    SkinnedMeshDrawProbeHook,
    ll::memory::HookPriority::Normal,
    SkinnedMesh,
    &SkinnedMesh::draw,
    void,
    ScreenContext&                        screenContext,
    dragon::RenderMetadata const&         renderMetadata,
    RenderController const*               renderController,
    uint                                  subRenderLayerIndex,
    MaterialVariants const&               materialVariants,
    ClientPBRTextureData const&           textureData,
    SortedMeshDrawList*                   sortedMeshDrawList,
    std::optional<glm::mat4x4> const&     previousActorTransform,
    std::optional<MERSUniformData> const& mersUniforms,
    ShadowContext                         shadowContext,
    bool                                  isDitheringEnabled
) {
    if (currentActorDepth > 0 && thermalDumpRemaining.load(std::memory_order_relaxed) > 0) {
        try {
            bool        shouldLog = false;
            std::string actorName = currentActorType;
            {
                std::lock_guard lock(probeMutex);
                if (thermalDumpRemaining.load(std::memory_order_relaxed) > 0
                    && dumpedActorTypes.insert(actorName).second) {
                    thermalDumpRemaining.fetch_sub(1, std::memory_order_relaxed);
                    shouldLog = true;
                }
            }
            if (shouldLog) {
                auto const q      = readMeshStats(this->mSkinnedMeshQuads.get());
                auto const t      = readMeshStats(this->mSkinnedMeshTris.get());
                pbr::ClientPbrTextureDataPod texPod{};
                std::memcpy(&texPod, &textureData, sizeof(texPod));
                logger().info(
                    "[probe-C] actor={} subLayer={} useBones={} bones={} parts={} totalVerts={} vtxCount={} "
                    "quads(valid={},vtx={},pos={},boneIds={},raw={},stride={},mask=0x{:04x},split={}) "
                    "tris(valid={},vtx={},pos={},boneIds={},raw={},stride={},mask=0x{:04x},split={}) hasColorTex={}",
                    actorName,
                    subRenderLayerIndex,
                    this->mUseBones,
                    this->mBoneMatrices.get().size(),
                    this->mSkinnedParts.get().size(),
                    this->mTotalVertices,
                    this->mVertexCount,
                    q.valid,
                    q.vtx,
                    q.pos,
                    q.boneIds,
                    q.raw,
                    q.stride,
                    q.mask,
                    q.split,
                    t.valid,
                    t.vtx,
                    t.pos,
                    t.boneIds,
                    t.raw,
                    t.stride,
                    t.mask,
                    t.split,
                    texPod.color != nullptr
                );
            }
        } catch (...) {}
    }
    origin(
        screenContext,
        renderMetadata,
        renderController,
        subRenderLayerIndex,
        materialVariants,
        textureData,
        sortedMeshDrawList,
        previousActorTransform,
        mersUniforms,
        shadowContext,
        isDitheringEnabled
    );
}

void registerClientCommands(CommandRegistry* registry) {
    if (!registry) return;
    auto& command            = ll::command::CommandRegistrar::getClientInstance().getOrCreateCommand(
        "taczprobe",
        "Run TACZ A/B2/C scope renderer probes",
        CommandPermissionLevel::Any,
        CommandFlagValue::NotCheat | CommandFlagValue::SyncLocal
    );
    command.overload().text("all").execute([](CommandOrigin const&, CommandOutput& output) {
        dumpVanillaStencilMaterials();
        stencilInfoDumped.store(true, std::memory_order_relaxed);
        bgfxManualDumpRequested.store(true, std::memory_order_release);
        {
            std::lock_guard lock(probeMutex);
            dumpedActorTypes.clear();
            thermalDumpRemaining.store(8, std::memory_order_relaxed);
        }
        output.success("[TACZ] Armed all probes (A stencil info dumped, B2 next frame, C next 8 actors) in log");
    });
    command.overload().text("bgfx").execute([](CommandOrigin const&, CommandOutput& output) {
        bgfxManualDumpRequested.store(true, std::memory_order_release);
        output.success("[TACZ] Probe B2 (bgfx submit) armed for next frame");
    });
    command.overload().text("b2").execute([](CommandOrigin const&, CommandOutput& output) {
        bgfxManualDumpRequested.store(true, std::memory_order_release);
        output.success("[TACZ] Probe B2 (bgfx submit) armed for next frame");
    });
    command.overload().text("thermal").execute([](CommandOrigin const&, CommandOutput& output) {
        std::lock_guard lock(probeMutex);
        dumpedActorTypes.clear();
        thermalDumpRemaining.store(8, std::memory_order_relaxed);
        output.success("[TACZ] Probe C (SkinnedMesh thermal capture) armed for next 8 actor types");
    });
    command.overload().text("stencil").text("info").execute([](CommandOrigin const&, CommandOutput& output) {
        dumpVanillaStencilMaterials();
        stencilInfoDumped.store(true, std::memory_order_relaxed);
        output.success("[TACZ] Probe A vanilla stencil material descriptors written to log");
    });
    command.overload().text("stencil").execute([](CommandOrigin const&, CommandOutput& output) {
        bool const nowEnabled = !stencilTestEnabled.load(std::memory_order_acquire);
        if (nowEnabled) stencilTestLoggedLighting.store(-1, std::memory_order_relaxed);
        stencilTestEnabled.store(nowEnabled, std::memory_order_release);
        if (nowEnabled) {
            output.success(
                "[TACZ] Probe A 3-zone stencil test ON (L=vanilla shadow, M=cyan shadow+gun, R=yellow control; /taczprobe stencil or /taczprobe stencil off to turn off)"
            );
        } else {
            output.success("[TACZ] Probe A live stencil test OFF");
        }
    });
    command.overload().text("stencil").text("on").execute([](CommandOrigin const&, CommandOutput& output) {
        stencilTestLoggedLighting.store(-1, std::memory_order_relaxed);
        stencilTestEnabled.store(true, std::memory_order_release);
        output.success(
            "[TACZ] Probe A 3-zone stencil test ON (L=vanilla shadow, M=cyan shadow+gun, R=yellow control; /taczprobe stencil off to turn off)"
        );
    });
    command.overload().text("stencil").text("off").execute([](CommandOrigin const&, CommandOutput& output) {
        stencilTestEnabled.store(false, std::memory_order_release);
        output.success("[TACZ] Probe A live stencil test OFF");
    });
    command.overload().text("lens").execute([](CommandOrigin const&, CommandOutput& output) {
        auto const s = scopelens::statusSummary();
        logger().info("[scope-lens-d3d12] status: {}", s);
        output.success("[TACZ] ScopeLens: " + s);
    });
    command.overload().text("lens").text("status").execute([](CommandOrigin const&, CommandOutput& output) {
        auto const s = scopelens::statusSummary();
        logger().info("[scope-lens-d3d12] status: {}", s);
        output.success("[TACZ] ScopeLens: " + s);
    });
    command.overload().text("lens").text("auto").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setBackendOverride(scopelens::BackendOverride::Auto);
        output.success("[TACZ] ScopeLens backend override -> AUTO (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("d3d12").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setBackendOverride(scopelens::BackendOverride::ForceD3D12);
        output.success("[TACZ] ScopeLens backend override -> D3D12 (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("b1").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setBackendOverride(scopelens::BackendOverride::ForceB1);
        output.success("[TACZ] ScopeLens backend override -> B1 (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("off").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setBackendOverride(scopelens::BackendOverride::Off);
        output.success("[TACZ] ScopeLens backend override -> OFF");
    });
    command.overload().text("lens").text("vision").text("auto").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::Auto);
        output.success("[TACZ] ScopeLens vision -> AUTO (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("vision").text("normal").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::Normal);
        output.success("[TACZ] ScopeLens vision -> NORMAL (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("vision").text("nvg").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::Nvg);
        output.success("[TACZ] ScopeLens vision -> NIGHT_VISION_GREEN (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("vision").text("nvw").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::Nvw);
        output.success("[TACZ] ScopeLens vision -> NIGHT_VISION_WHITE (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("vision").text("whitehot").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::ThermalWhiteHot);
        output.success("[TACZ] ScopeLens vision -> THERMAL_WHITE_HOT (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("vision").text("blackhot").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::ThermalBlackHot);
        output.success("[TACZ] ScopeLens vision -> THERMAL_BLACK_HOT (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("vision").text("ironbow").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::setVisionOverride(scopelens::VisionOverride::ThermalIronbow);
        output.success("[TACZ] ScopeLens vision -> THERMAL_IRONBOW (" + scopelens::statusSummary() + ")");
    });
    command.overload().text("lens").text("thermalbox").execute([](CommandOrigin const&, CommandOutput& output) {
        bool const next = !scopelens::getThermalDebugBox();
        scopelens::setThermalDebugBox(next);
        output.success(std::string("[TACZ] ScopeLens thermal calibration box -> ") + (next ? "ON" : "OFF"));
    });
    command.overload().text("depth").execute([](CommandOrigin const&, CommandOutput& output) {
        scopelens::requestDepthProbe();
        output.success("[TACZ] Probe D (D3D12 depth ClearDSV/Barrier telemetry) armed for next frame");
    });
    logger().info("[taczprobe] Registered /taczprobe client command");
}

} // namespace

void enable() {
    auto& bus = ll::event::EventBus::getInstance();
    if (!clientCommandListener) {
        clientCommandListener = bus.emplaceListener<ll::event::ClientCommandRegisterEvent>(
            [](ll::event::ClientCommandRegisterEvent& event) { registerClientCommands(&event.commandRegistry()); },
            ll::event::EventPriority::Low
        );
    }
    if (auto registry = ll::service::getCommandRegistry(true)) {
        registerClientCommands(&*registry);
    }
    if (!bgfxSubmitHooked) bgfxSubmitHooked = BgfxD3D12SubmitProbeHook::hook() == 0;
    if (!actorRenderHooked) actorRenderHooked = ActorRenderProbeHook::hook() == 0;
    if (!skinnedDrawHooked) skinnedDrawHooked = SkinnedMeshDrawProbeHook::hook() == 0;
    logger().info(
        "[probe] enabled bgfxSubmitHook={} actorRenderHook={} skinnedDrawHook={}",
        bgfxSubmitHooked,
        actorRenderHooked,
        skinnedDrawHooked
    );
}

void disable() {
    stencilTestEnabled.store(false, std::memory_order_release);
    if (skinnedDrawHooked) SkinnedMeshDrawProbeHook::unhook();
    skinnedDrawHooked = false;
    if (actorRenderHooked) ActorRenderProbeHook::unhook();
    actorRenderHooked = false;
    if (bgfxSubmitHooked) BgfxD3D12SubmitProbeHook::unhook();
    bgfxSubmitHooked = false;
    if (clientCommandListener) {
        ll::event::EventBus::getInstance().removeListener(clientCommandListener);
        clientCommandListener = nullptr;
    }
    std::lock_guard lock(probeMutex);
    probeStencilState.reset();
    dumpedActorTypes.clear();
}

void releaseWorld() {
    std::lock_guard lock(probeMutex);
    probeStencilState.reset();
    stencilInfoDumped.store(false, std::memory_order_relaxed);
    stencilTestLoggedLighting.store(-1, std::memory_order_relaxed);
    bgfxAdsDumpedMask.store(0, std::memory_order_relaxed);
    bgfxManualDumpRequested.store(false, std::memory_order_release);
    currentArkeActive.store(false, std::memory_order_relaxed);
    currentAdsActive.store(false, std::memory_order_relaxed);
    dumpedActorTypes.clear();
    thermalDumpRemaining.store(8, std::memory_order_relaxed);
}

void onLightingMode(int lighting) {
    currentLightingMode.store(lighting, std::memory_order_relaxed);
    if (!stencilInfoDumped.exchange(true, std::memory_order_acq_rel)) {
        dumpVanillaStencilMaterials();
    }
}

void onRenderFrameState(int lighting, bool arkeActive, bool adsActive) {
    currentLightingMode.store(lighting, std::memory_order_relaxed);
    currentArkeActive.store(arkeActive, std::memory_order_relaxed);
    currentAdsActive.store(adsActive, std::memory_order_relaxed);
}

void drawFirstPersonStencilTest(BaseActorRenderContext& context, int lighting) {
    onLightingMode(lighting);
    if (!stencilTestEnabled.load(std::memory_order_relaxed) || lighting == 1) return;

    std::lock_guard lock(probeMutex);
    if (!ensureProbeStencilState(context, lighting)) return;
    if (!probeStencilState.shadowBackMat || !probeStencilState.shadowOverlayMat || !probeStencilState.shadowFrontMat
        || !probeStencilState.controlMat || !probeStencilState.testMat || !probeStencilState.controlQuad
        || !probeStencilState.leftWriteQuad || !probeStencilState.leftOverlayQuad || !probeStencilState.leftClearQuad
        || !probeStencilState.centerWriteQuad || !probeStencilState.centerTestQuad || !probeStencilState.centerClearQuad
        || std::holds_alternative<std::monostate>(probeStencilState.whiteTex)) {
        return;
    }

    auto&            screen = context.mScreenContext;
    ShaderColor&     sc     = screen.currentShaderColor;
    mce::Color const prevC  = sc.color;
    bool const       prevD  = sc.dirty;
    sc.color                = mce::Color{1.0f, 1.0f, 1.0f, 1.0f};
    sc.dirty                = true;

    bool const   isMovingBlock = (probeStencilState.parentName == "moving_renderer_alphatest");
    LocalPlayer* restorePlayer = nullptr;
    if (!isMovingBlock) {
        if (auto* player = context.mClientInstance.getLocalPlayer()) {
            if (auto* light = context.mClientInstance.getLightTexture()) {
                BrightnessPair full;
                full.sky->mValue   = 15;
                full.block->mValue = 15;
                ActorShaderManager::setupShaderParameters(
                    screen,
                    player->getDimensionBlockSource(),
                    full,
                    glm::vec4{1.f, 1.f, 1.f, 1.f},
                    1.f,
                    true,
                    *light,
                    Vec2{1.f, 1.f},
                    Vec4{0.f, 0.f, 0.f, 0.f}
                );
                restorePlayer = player;
            }
        }
    }

    try {
        // Right zone: non-stencil yellow control square
        {
            std::optional<model::hole::SingleBlockScope> sbScope;
            if (isMovingBlock) sbScope.emplace(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
            probeStencilState.controlQuad->renderMesh(
                screen,
                *probeStencilState.controlMat,
                probeStencilState.whiteTex,
                0,
                8,
                OffscreenCaptureDescription{},
                nullptr
            );
        }

        // Left zone: unmodified vanilla shadow_back -> shadow_overlay -> shadow_front
        probeStencilState.leftWriteQuad->renderMesh(
            screen,
            *probeStencilState.shadowBackMat,
            TextureVariant{},
            0,
            8,
            OffscreenCaptureDescription{},
            nullptr
        );
        probeStencilState.leftOverlayQuad->renderMesh(
            screen,
            *probeStencilState.shadowOverlayMat,
            TextureVariant{},
            0,
            8,
            OffscreenCaptureDescription{},
            nullptr
        );
        probeStencilState.leftClearQuad->renderMesh(
            screen,
            *probeStencilState.shadowFrontMat,
            TextureVariant{},
            0,
            8,
            OffscreenCaptureDescription{},
            nullptr
        );

        // Center zone: vanilla shadow_back (write) -> cloned gun material (test) -> shadow_front (clear)
        probeStencilState.centerWriteQuad->renderMesh(
            screen,
            *probeStencilState.shadowBackMat,
            TextureVariant{},
            0,
            8,
            OffscreenCaptureDescription{},
            nullptr
        );
        {
            std::optional<model::hole::SingleBlockScope> sbScope;
            if (isMovingBlock) sbScope.emplace(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
            probeStencilState.centerTestQuad->renderMesh(
                screen,
                *probeStencilState.testMat,
                probeStencilState.whiteTex,
                0,
                8,
                OffscreenCaptureDescription{},
                nullptr
            );
        }
        probeStencilState.centerClearQuad->renderMesh(
            screen,
            *probeStencilState.shadowFrontMat,
            TextureVariant{},
            0,
            8,
            OffscreenCaptureDescription{},
            nullptr
        );
    } catch (...) {
        if (restorePlayer) model::setupHeldLighting(context.mItemInHandRenderer, screen, context, *restorePlayer);
        sc.color = prevC;
        sc.dirty = true;
        throw;
    }

    if (restorePlayer) model::setupHeldLighting(context.mItemInHandRenderer, screen, context, *restorePlayer);
    sc.color = prevC;
    sc.dirty = prevD;

    if (stencilTestLoggedLighting.exchange(lighting, std::memory_order_acq_rel) != lighting) {
        logger().info(
            "[probe-A] live-test drew camera-locked z=-0.12 lighting={} parent={} "
            "(R=yellow control, L=small tinted shadow_overlay -> vanilla shadow_back writes DSV stencil, "
            "M=small cyan -> gun shader reads shadow_back stencil!)",
            lighting,
            probeStencilState.parentName
        );
    }
}

} // namespace tacz::client::scopeprobe
