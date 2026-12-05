#include "client/render/GunRenderer.h"
#include "client/render/ScopeLensD3D12.h"
#include "client/render/ScopeTechProbe.h"
#include "client/render/SkinnedPbrDraw.h"
#include "client/render/TaczBlockRenderer.h"
#include "client/render/WorkbenchRenderer.h"
#include "client/ui/ModalScene.h"
#include "client/ui/SettingsScreen.h"
#include "gun/WorkbenchCraft.h"
#include "model/ScopeLensPass.h"
#include "model/TaczBlocks.h"
#include "config/RuntimeConfig.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <exception>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <type_traits>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb_image.h>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/common/Globals.h"
#include "mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h"
#include "mc/deps/minecraft_renderer/framebuilder/dragon/RenderMetadata.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/model/Geometry.h"
#include "mc/client/model/geom/ModelPart.h"
#include "mc/client/model/models/SkinnedMesh.h"
#include "mc/client/renderer/actor/ActorRenderData.h"
#include "mc/client/renderer/actor/ActorRenderDispatcher.h"
#include "mc/client/renderer/actor/DataDrivenRenderer.h"
#include "mc/client/renderer/actor/v2/DataDrivenRendererV2.h"
#include "mc/client/renderer/actor/v2/GameplayRelatedRenderData.h"
#include "mc/client/renderer/actor/v2/RequestedDataDrivenRender.h"
#include "mc/client/renderer/actor/ItemRenderer.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/client/renderer/helpers/shaderpacking/BlockLightingFlags.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/AlphaUsage.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/ImageDescription.h"
#include "mc/deps/core_graphics/RenderMaterialBase.h"
#include "mc/deps/core_graphics/enums/TextureFormat.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialVariants.h"
#include "mc/deps/minecraft_renderer/renderer/RenderMaterial.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/deps/vanilla_components/AABBShapeComponent.h"
#include "mc/deps/vanilla_components/OffsetsComponent.h"
#include "mc/entity/components/ActorRotationComponent.h"
#include "mc/entity/components/SwimAmountComponent.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/ActorType.h"
#include "mc/world/actor/Mob.h"
#include "mc/util/MolangScriptArg.h"
#include "mc/util/MolangVariableMap.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/TextureSetLayerType.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/core_graphics/enums/RenderState.h"
#include "mc/deps/minecraft_renderer/game/ItemContextFlags.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/RenderMaterial.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/MeshData.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/renderer/TextureContainer.h"
#include "mc/deps/minecraft_renderer/resources/ClientPBRTextureData.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/MERSUniformData.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/entity/utilities/RailMovementUtility.h"
#include "mc/world/actor/item/ItemActor.h"
#include "mc/world/actor/item/Minecart.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemStack.h"

#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/ptexture/LightTexture.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/VanillaStates.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "mc/world/level/block/actor/ItemFrameBlockActor.h"
#include "mc/world/phys/HitResult.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"

#include <fmt/format.h>
#include <glm/gtc/matrix_transform.hpp>

#include "debug/RenderDebug.h"
#include "client/animation/GunAnimation.h"
#include "client/animation/ViewTurnInertia.h"
#include "client/render/HandTurnCapture.h"
#include "client/gameplay/ClientShooter.h"
#include "client/gameplay/ClientAim.h"
#include "client/render/PlayerArms.h"
#include "client/render/RuntimeParticles.h"
#include "client/render/ScopeTechProbe.h"
#include "client/render/SkinTextureSource.h"
#include "client/render/ThirdPersonPose.h"
#include "client/ui/RefitScreen.h"
#include "gun/BulletHit.h"
#include "gun/HitInput.h"
#include "gun/ItemFrameRules.h"
#include "gun/SlotAdapters.h"
#include "model/AmmoVisual.h"
#include "model/AttachmentRenderState.h"
#include "model/BulletHole.h"
#include "model/GeoModel.h"
#include "model/GunModelRules.h"
#include "model/ItemCardMesh.h"
#include "model/ItemFrameTransform.h"
#include "model/LabPbrConverter.h"
#include "model/LaserBeam.h"
#include "model/PackItemTransforms.h"
#include "model/AttachmentPlacement.h"
#include "model/ScopeLens.h"
#include "model/ScopeWindow.h"
#include "model/ScopePerformance.h"
#include "model/TextShow.h"
#include "pack/AttachmentAssets.h"
#include "pack/AttachmentEffects.h"
#include "nbt/GunItem.h"
#include "model/HeldLighting.h"
#include "model/RenderResourceKey.h"
#include "model/Aiming.h"
#include "model/RefitPlacement.h"
#include "model/RefitView.h"
#include "model/FunctionalBones.h"
#include "model/MeshDiagnostics.h"
#include "model/RigidGunModel.h"
#include "model/PackedUV.h"
#include "model/LocalMeshFrame.h"
#include <glm/gtc/packing.hpp>
#include <cstring>
#include <fstream>
#include "mod/TaczMod.h"
#include "model/GunAlpha.h"
#include "model/ThirdPersonTransform.h"
#include "model/WorkbenchRender.h"
#include "client/render/CameraBones.h"
#include "mod/TaczMod.h"
#include "nbt/AmmoBoxItem.h"
#include "nbt/GunItem.h"
#include "nbt/PackItem.h"
#include "pack/GunPackParser.h"
#include "pack/ShellAssets.h"
#include "pack/MuzzleAssets.h"
#include "model/MuzzleMaterialDiagnostics.h"

namespace tacz::client::render {
namespace {

using TextureVariant = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;

using FirstPersonSignature = void (ItemInHandRenderer::*)(BaseActorRenderContext&, Matrix const&, ItemContextFlags);
static_assert(std::is_same_v<decltype(&ItemInHandRenderer::renderFirstPerson), FirstPersonSignature>);
using RenderItemSignature = void (ItemInHandRenderer::*)(
    BaseActorRenderContext&, Actor&, ItemStack const&, bool, ItemContextFlags, bool, bool);
static_assert(std::is_same_v<decltype(&ItemInHandRenderer::renderItem), RenderItemSignature>);
using ItemRendererRenderSignature = void (ItemRenderer::*)(BaseActorRenderContext&, ActorRenderData&);
static_assert(std::is_same_v<decltype(&ItemRenderer::$render), ItemRendererRenderSignature>);
using DataDrivenRenderFn = void (DataDrivenRenderer::*)(BaseActorRenderContext&, ActorRenderData&);
static_assert(std::is_same_v<decltype(&DataDrivenRenderer::$render), DataDrivenRenderFn>);
using TryAddActorFn = bool (DataDrivenRendererV2::*)(Actor&, std::shared_ptr<ActorRenderer> const&, ShadowContext);
static_assert(std::is_same_v<decltype(&DataDrivenRendererV2::tryAddActor), TryAddActorFn>);
using ActorRender3Fn = void (ActorRenderDispatcher::*)(BaseActorRenderContext&, Actor&, bool);
static_assert(std::is_same_v<decltype(static_cast<ActorRender3Fn>(&ActorRenderDispatcher::render)), ActorRender3Fn>);
using ActorRender6Fn = void (ActorRenderDispatcher::*)(
    BaseActorRenderContext&, Actor&, Vec3 const&, Vec3 const&, Vec2 const&, bool
);
static_assert(std::is_same_v<decltype(static_cast<ActorRender6Fn>(&ActorRenderDispatcher::render)), ActorRender6Fn>);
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
using DamageOrGlidingXYFn = std::optional<std::pair<float, float>> (*)(Mob const&, float, bool);
static_assert(std::is_same_v<decltype(&ActorRenderData::getDamageOrGlidingXYRotation), DamageOrGlidingXYFn>);
using BlockActorRenderSignature = void (BlockActorRenderDispatcher::*)(
    BaseActorRenderContext&, BlockSource&, IVanillaRenderBlockActorComponent&, Block const&,
    Vec3 const&, BlockPos const&, bool, mce::MaterialPtr const&, mce::ClientTexture const*,
    int, std::optional<dragon::RenderMetadata>);
static_assert(std::is_same_v<decltype(static_cast<BlockActorRenderSignature>(&BlockActorRenderDispatcher::render)),
    BlockActorRenderSignature>);
static_assert(static_cast<uint8_t>(ItemContextFlags::FirstPersonPass) == (1 << 0));
static_assert(static_cast<uint8_t>(ItemContextFlags::WorldPass) == (1 << 1));
static_assert(static_cast<uint8_t>(ItemContextFlags::UIPass) == (1 << 2));
static_assert(static_cast<uint8_t>(ItemContextFlags::InHand) == (1 << 5));
using HeldLightSetup=void (ActorShaderManager::*)(ScreenContext&,BaseActorRenderContext&,Actor&,float) const;
static_assert(std::is_same_v<decltype(static_cast<HeldLightSetup>(&ActorShaderManager::setupShaderParameters)),HeldLightSetup>);
static_assert(std::is_same_v<decltype(&LevelRendererPlayer::bobView), void (LevelRendererPlayer::*)(Matrix&, float)>);
using MeshRenderSignature=void (mce::Mesh::*)(mce::MeshContext&,mce::MaterialPtr const&,TextureVariant const&,
    uint,uint,OffscreenCaptureDescription const&,mce::IndexBufferContainer const*) const;
static_assert(std::is_same_v<decltype(static_cast<MeshRenderSignature>(&mce::Mesh::renderMesh)),MeshRenderSignature>);
static_assert(std::is_same_v<decltype(&Tessellator::vertex),void (Tessellator::*)(float,float,float)>);
static_assert(std::is_same_v<decltype(&MatrixStack::push),MatrixStack::MatrixStackRef (MatrixStack::*)(bool)>);
using UploadContainer=BedrockTexture& (mce::TextureGroup::*)(ResourceLocation const&,mce::TextureContainer&&,std::string_view);
static_assert(std::is_same_v<decltype(static_cast<UploadContainer>(&mce::TextureGroup::uploadTexture)),UploadContainer>);
static_assert(std::is_constructible_v<mce::TextureContainer,cg::ImageBuffer&&,mce::AllowDroppingMips>);

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
int64_t shellWallMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// Everything needed to draw one gun display, built on first use on the render thread.
struct GunVisual {
    struct GroupMesh {
        std::optional<mce::Mesh>          mesh;
        uint                              count = 0;
        std::optional<mce::Mesh>          previewMesh;
        uint                              previewCount = 0;
        glm::vec3                         origin{0};
        std::vector<model::Vertex>        localVertices;
        std::unique_ptr<pbr::SkinnedMeshBox> pbrMesh;
        bool                              pbrAttempted = false;
    };
    struct DynamicGroupMesh {
        std::unique_ptr<mce::Mesh>           mesh;
        uint                                 count = 0;
        glm::vec3                            origin{0};
        std::unique_ptr<pbr::SkinnedMeshBox> pbrMesh;
    };
    struct WindowMesh {
        DynamicGroupMesh outside, changing;
        std::vector<model::Vertex> outsideVertices, changingVertices;
        bool twoSided=false;
    };
    std::vector<std::unique_ptr<WindowMesh>> windowMeshes;
    struct WindowBatch {
        DynamicGroupMesh gpu;
        GroupMesh staticGpu;
        model::scope::Batch previous,staticBatch;
        std::vector<model::scope::Range> staticRanges;
        bool twoSided=false;
        bool staticReady=false;
        bool loggedRange=false;
    };
    std::unique_ptr<WindowBatch> windowBatch;
    std::vector<std::vector<model::Vertex>> windowSource;
    struct RtxScopeStaticCache {
        bool ready = false;
        std::vector<DynamicGroupMesh> adsCutBodyMeshes;
        std::vector<uint8_t>          bodyModified;
        std::vector<DynamicGroupMesh> adsClippedDivMeshes;
        std::vector<uint8_t>          divClippedValid;
        struct MagnifiedSlotClip {
            size_t              slot      = 0;
            int                 viewOrder = 1;
            glm::mat4           clipFromScope{1.f};
            model::scope::Window subtractPolys;
            model::scope::Window clipPolys;
        };
        std::vector<MagnifiedSlotClip> magnifiedSlots;
    };
    struct RtxGunAdsCutCache {
        pack::ResourceId                   scopeId{};
        std::optional<std::array<float, 3>> mountOffset;
        bool                               ready = false;
        std::vector<DynamicGroupMesh>      cutMeshes;
        std::vector<uint8_t>               modified;
    };
    std::array<RtxScopeStaticCache, 2> rtxScopeCache;
    std::array<RtxGunAdsCutCache, 2>   rtxGunAdsCut;
    bool isScope = false;
    bool isSight = false;
    bool opticModel = false;
    std::vector<model::scope::OcularEntry> oculars;
    model::scope::ScopeLensConfig lensConfig{};
    struct ScopeLensSlotVisual {
        size_t                                      slot = 0;
        std::vector<model::Vertex>                  sourceQuad;
        std::unique_ptr<ResourceLocation>           multTextureLocation;
        TextureVariant                              multTexture;
        DynamicGroupMesh                            gpu;
        std::vector<model::Vertex>                  cachedClipped;
        uint64_t                                     d3dTextureKey = 0;
        uint32_t                                     d3dTexSize    = 0;
        std::shared_ptr<std::vector<uint8_t> const>  d3dRgba;
        uint64_t                                     d3dDistTexKey = 0;
        std::shared_ptr<std::vector<uint16_t> const> d3dDistR16;
    };
    std::vector<ScopeLensSlotVisual>            lensSlots;
    uint64_t                                    d3dDiffuseTexKey = 0;
    uint32_t                                    d3dDiffuseWidth  = 0;
    uint32_t                                    d3dDiffuseHeight = 0;
    std::shared_ptr<std::vector<uint8_t> const> d3dDiffuseRgba;
    std::vector<std::vector<glm::vec3>>         ringAperturePolys;
    std::map<std::string, pack::TextShowConfig> textShows;
    int impactPredictionBone = -1;
    model::ScopeViewSwitcher scopeViewSwitcher;
    std::optional<std::chrono::steady_clock::time_point> scopeViewAt;
    pack::ResourceId lastScopeViewAttachment{};
    int  scopeViewBone=-1;
    float idleScopeHeightAdjust=0.f;
    std::optional<std::vector<int>> scopeViews;
    bool                              failed = false; // logged once; retry after resource-scope refresh
    bool                              noModel = false;
    bool                              is2dIcon = false;
    glm::mat4                         transform{1.0f};
    glm::mat4                         modelView{1.0f};
    glm::mat4                         idleView{1}, ironView{1};
    glm::mat4                         refitWhole{1};
    std::array<glm::mat4,model::refitview::SlotCount> refitViews;
    model::AimDynamics                modelFov{.5f, 1.2f, .5f};
    float                            idleModelFov=70,zoomModelFov=70;
    pack::AdsPreset                  ads=pack::legacyAdsPreset();
    bool                             lastAimGun=false;
    uint64_t                         aimResetSerial=0;
    std::optional<std::chrono::steady_clock::time_point> modelFovAt;
    bool frozen = false;
    int capturedDepthMode = 0;
    bool loggedAimProjection = false;
    std::vector<model::Vertex>        vertices; // baked rest pose, kept to rebuild the mesh
    model::GeoModel                   model;
    std::optional<std::array<float, 3>> thirdPersonScale;
    std::optional<std::array<float, 3>> groundScale;
    std::optional<std::array<float, 3>> fixedScale;
    pack::LayerGunShow                offhandShow;
    std::map<int, pack::LayerGunShow> hotbarShow;
    std::optional<std::array<float, 3>> mountOffset;
    model::RigidGunModel              rigid;
    model::BoneFrame                  frame;
    model::BoneFrame                  opticFrame;
    model::BoneFrame const&           scopeDrawFrame() const { return opticModel ? opticFrame : frame; }
    uint64_t                          frameRevision=0;
    glm::vec2                         frameTurn{0}, meshTurn{0};
    std::array<std::vector<std::unique_ptr<GroupMesh>>,2> rigidMeshes;
    std::array<bool,2>                 rigidReady{};
    bool                              warnedIncompatible=false;
    bool                              loggedInvalidMesh=false;
    uint64_t                          localHash=0;
    bool                              enableTransparency=false;
    bool                              warnedBlendFallback=false;
    std::vector<model::AlphaClass>     alphaClasses;
    std::vector<size_t>               opaqueGroups,alphaGroups;
    ArmPaths                          armPaths;
    uint64_t                          animationRevision = 0;
    size_t                            measuredFrames = 0;
    double                            measuredMs = 0;
    double                            maxMs = 0;
    std::optional<mce::Mesh>          mesh;
    bool                              meshTwoSided = false;
    uint                              vertexCount  = 0;
    struct Diagnostics {
        std::vector<model::Vertex> previous;
        glm::mat4 previousClip{1};
        bool hasClip=false;
        uint64_t hash=0, previousHash=0, rawHash=0;
        size_t frames=0, changes=0, topologyChanges=0, rawBytes=0;
        float maxDelta=0, maxClipDelta=0, uploadDelta=-1;
        int revision=-1;
        std::vector<glm::mat4> previousBones;
        std::chrono::steady_clock::time_point at=std::chrono::steady_clock::now();
    } diagnostics;
    std::unique_ptr<ResourceLocation> textureLocation;
    std::unique_ptr<ResourceLocation> cutoutLocation;
    std::unique_ptr<ResourceLocation> energyLocation;
    std::vector<std::unique_ptr<ResourceLocation>> pbrLocations;
    TextureVariant                    texture;
    TextureVariant                    cutoutTexture;
    TextureVariant                    energyTexture;
    std::shared_ptr<BedrockTextureData> pbrNormalData;
    std::shared_ptr<BedrockTextureData> pbrMersData;
    std::weak_ptr<mce::TextureGroup>   textureOwner;
    std::unique_ptr<GunVisual>        shellAsset;
    bool shellAssetAttempted=false, shellBackendWarning=false;
    std::vector<int> shellWindows;
    std::optional<pack::ShellEjection> shellSettings;
    model::shell::Queue shells;
    model::shell::Queue thirdPersonShells;
    std::optional<pack::MuzzleFlash> muzzleSettings;
    int muzzleBone=-1;
    int laserBone = -1;
    std::vector<int> laserBones;
    std::optional<gun::laser::Config> laserConfig;
    model::muzzle::State muzzle;
    std::unique_ptr<GunVisual> muzzleAsset;
    bool muzzleAssetAttempted=false,muzzleMissingLogged=false,muzzleBackendWarning=false;
    std::array<bool,gun::RenderAttachmentSlots> attachmentLocatorWarnings{};
};

// Render diagnostics (/tacz rdebug). Materials:
//   0 entity_alphatest   1 renderer entity    2 renderer static
//   3 renderer alpha block   4 debug (vertex colour)   5 holo_hand_pointer
//   6/7 native held alphatest/blend in normal, moving-block in deferred/RTX
// Verified in game (0.2.2): 4 and 6 draw; 2 is not populated on ItemInHandRenderer.
constexpr int MaterialCount = 8;

char const* materialName(int index) {
    static constexpr char const* names[MaterialCount] = {
        "entity_alphatest",
        "renderer entity",
        "renderer static",
        "renderer alpha block",
        "debug",
        "holo_hand_pointer",
        "held alphatest (normal entity / PBR moving-block)",
        "held blend (normal entity / PBR moving-block)",
    };
    return index >= 0 && index < MaterialCount ? names[index] : "?";
}

std::mutex cacheMutex;
model::scope::PerformanceMode scopePerformance; // experimental merged ranges OFF by default
bool  enableOcularInflate = true;
float ocularInflateAmount = 0.0005f;
std::atomic<bool> enableLaserFadeOutAtomic{true};
std::atomic<bool> renderMuzzleSmokeAtomic{true};
std::atomic<bool> disableThirdPersonOffhandAndHotbarAtomic{false};
std::atomic<bool> enableExperimentalScopeLensAtomic{true};
std::atomic<bool> enableScopeThermalAtomic{true};
std::atomic<bool> gHeldGunHasThermalScope{false};
std::atomic<void*> gThermalLocalPlayer{nullptr};
std::atomic<bool> ocularInflateDirty{false};
size_t renderConfigListenerId = 0;

constexpr size_t kMaxThermalVerticesPerFrame = 65536;
inline bool isThermalMainPass(ShadowContext sc) {
    return sc != ShadowContext::ShadowOnly && sc != ShadowContext::PlayerShadowMapOnly;
}

struct ThermalSkinnedMeshCacheEntry {
    size_t                 partCount     = 0;
    ModelPart const*       firstPart     = nullptr;
    int                    vertexCount   = 0;
    int                    totalVertices = 0;
    int                    sourceKind    = 0; // 1 = meshData, 2 = parts
    std::vector<glm::vec3> triPositions;      // flat triangle list (multiple of 3)
    std::vector<uint16_t>  triBoneIds;        // parallel to triPositions
    std::vector<glm::vec2> triUVs;            // parallel to triPositions
};

struct ThermalMatFlags {
    bool hasAlphaTest  = false;
    bool isMaskedMulti = false;
    bool isEmissive    = false;
};

struct ThermalMaskKey {
    void const* blk0     = nullptr;
    void const* blk1     = nullptr;
    bool        emissive = false;
    bool operator==(ThermalMaskKey const&) const = default;
};

struct ThermalMaskKeyHash {
    size_t operator()(ThermalMaskKey const& k) const noexcept {
        size_t h = reinterpret_cast<uintptr_t>(k.blk0);
        h ^= (reinterpret_cast<uintptr_t>(k.blk1) * 0x9e3779b97f4a7c15ull) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= k.emissive ? 1ull : 0ull;
        return h;
    }
};

struct ThermalAlphaMaskEntry {
    bool                                        ready     = false;
    bool                                        allOpaque = true;
    uint32_t                                    retries   = 0;
    uint64_t                                    texKey    = 0;
    uint32_t                                    texWidth  = 0;
    uint32_t                                    texHeight = 0;
    std::shared_ptr<std::vector<uint8_t> const> r8;
};

struct ThermalBatch {
    uint64_t                                       texKey    = 0;
    uint32_t                                       texWidth  = 0;
    uint32_t                                       texHeight = 0;
    std::shared_ptr<std::vector<uint8_t> const>    r8;
    std::vector<model::scope::ScopeLensClipVertex> verts;
};

struct ThermalCaptureState {
    std::mutex                                     mutex;
    std::unordered_map<uint64_t, ThermalBatch>     batches;
    size_t                                         totalVerts         = 0;
    float                                          entityProjY        = 0.0f;
    float                                          fallbackProjP22    = 0.0f;
    float                                          fallbackProjP32    = 0.0f;
    std::unordered_map<SkinnedMesh const*, std::shared_ptr<ThermalSkinnedMeshCacheEntry const>> meshCache;
    std::unordered_map<void const*, ThermalMatFlags>                                             matAlphaCache;
    std::unordered_map<ThermalMaskKey, ThermalAlphaMaskEntry, ThermalMaskKeyHash>              alphaMaskCache;
    mce::TextureGroup const*                                                                     lastTexGroupPtr    = nullptr;
    size_t                                                                                       lastLoadedTexCount = 0;
    std::unordered_map<void const*, std::unique_ptr<ResourceLocation>>                           texBlockToLoc;
    uint32_t                                       actorCount         = 0;
    bool                                           loggedFirst        = false;
    std::atomic<bool>                              loggedFirstAtomic{false};
    bool                                           loggedAlphaDiag    = false;
    bool                                           loggedEmptyDiag    = false;
    bool                                           loggedSteady       = false;
    uint32_t                                       emptyThermalFrames = 0;
    uint32_t                                       postFirstFrames    = 0;
    uint32_t                                       postFirstNonEmpty  = 0;
    std::string                                    sampleActors;
    std::string                                    rejectedSamples;
    std::atomic<uint64_t>                          tryAddSeen{0};
    std::atomic<uint64_t>                          tryAddRouted{0};
    std::atomic<uint64_t>                          actorRenderHits{0};
    std::atomic<uint64_t>                          dataDrivenHits{0};
    std::atomic<uint64_t>                          skinnedHits{0};
    std::atomic<uint64_t>                          cacheMisses{0};
    std::atomic<uint64_t>                          emptyPartMeshes{0};
    std::atomic<uint32_t>                          shadowCtxMask{0};
    bool                                           hasSampleDiag   = false;
    int                                            firstSourceKind = 0;
    size_t                                         firstPartCount  = 0;
    int                                            firstPrimMode   = -1;
    size_t                                         firstPosCount   = 0;
    size_t                                         firstBoneCount  = 0;
    uint32_t                                       firstMaxBoneId  = 0;
    glm::vec3                                      firstBone0Col3{0.0f};
    glm::vec3                                      firstBone0Row3{0.0f};
    glm::vec3                                      firstWorldCol3{0.0f};
    glm::vec4                                      firstSampleClip{0.0f};
    glm::vec3                                      firstPos0{0.0f};
    glm::vec3                                      firstPos1{0.0f};
    glm::vec3                                      firstWorldDiag{0.0f};
    glm::vec3                                      firstBone0Diag{0.0f};
    glm::vec3                                      ndcMin{1e9f};
    glm::vec3                                      ndcMax{-1e9f};
} thermalCapture;

thread_local int         tlThermalActorDepth = 0;
thread_local std::string tlThermalActorType;

void clearThermalCapture() {
    std::lock_guard lock(thermalCapture.mutex);
    thermalCapture.batches.clear();
    thermalCapture.totalVerts = 0;
    thermalCapture.actorCount = 0;
    thermalCapture.sampleActors.clear();
}

bool isThermalCaptureWanted() {
    return enableExperimentalScopeLensAtomic.load(std::memory_order_relaxed)
        && scopelens::isD3D12Ready()
        && ((gHeldGunHasThermalScope.load(std::memory_order_relaxed)
             && enableScopeThermalAtomic.load(std::memory_order_relaxed))
            || scopelens::isThermalVisionOverride())
        && aim::snapshot().progress > 0.001f;
}

bool isActorThermalCandidate(Actor const& actor) {
    if (&actor == gThermalLocalPlayer.load(std::memory_order_relaxed)) return false;
    if (!actor.isAlive() || actor.isInvisible() || actor.isSpectator()) return false;
    bool const isLiving = actor.hasCategory(ActorCategory::Mob) || actor.hasType(ActorType::Mob) || actor.isPlayer();
    return model::scope::isThermalHeatSource(actor.getTypeName(), isLiving);
}

float activeOcularInflate() { return enableOcularInflate ? ocularInflateAmount : 0.f; }

void applyRenderConfig(model::config::ClientConfig const& cfg) {
    enableLaserFadeOutAtomic.store(cfg.enableLaserFadeOut, std::memory_order_relaxed);
    renderMuzzleSmokeAtomic.store(cfg.renderMuzzleSmoke, std::memory_order_relaxed);
    disableThirdPersonOffhandAndHotbarAtomic.store(cfg.disableThirdPersonOffhandAndHotbarGunRender, std::memory_order_relaxed);
    enableExperimentalScopeLensAtomic.store(cfg.enableExperimentalScopeLens, std::memory_order_relaxed);
    enableScopeThermalAtomic.store(cfg.enableScopeThermal, std::memory_order_relaxed);
    float const newAmt = (std::isfinite(static_cast<float>(cfg.ocularInflate)) && cfg.ocularInflate >= 0.0)
        ? static_cast<float>(cfg.ocularInflate) : 0.0005f;
    bool changed = false;
    {
        std::lock_guard lock(cacheMutex);
        changed = (enableOcularInflate != cfg.enableOcularInflate) || (std::abs(ocularInflateAmount - newAmt) > 1e-7f);
        enableOcularInflate = cfg.enableOcularInflate;
        ocularInflateAmount = newAmt;
    }
    if (changed) {
        ocularInflateDirty.store(true, std::memory_order_release);
    }
}

void configureOcularInflate() {
    applyRenderConfig(config::clientConfig());
}

// Meshes, textures and materials are GPU resources. They are intentionally leaked at process
// exit: a static destructor could run after the renderer is gone. disable() empties them.
struct VisualKey {
    // Two guns may share the entire gun display yet use DIFFERENT ammo shells.
    pack::ResourceId gun,display,model,texture;
    auto operator<=>(VisualKey const&) const = default;
};
auto& cache     = *new std::map<VisualKey, GunVisual>;
auto& attachmentCache = *new std::map<pack::ResourceId,GunVisual>;
auto& attachmentIconCache = *new std::map<pack::ResourceId,GunVisual>;
auto& adapterCache = *new std::map<pack::ResourceId,GunVisual>;
auto& ammoCache = *new std::map<pack::ResourceId,GunVisual>;
auto& materials = *new std::array<std::optional<mce::MaterialPtr>, MaterialCount>;
std::set<pack::ResourceId> loggedPbrTextures; // guarded by cacheMutex

// Refit screen 3D view (Java FirstPersonRenderGunEvent REFIT_OPENING_DYNAMICS). Render thread, under cacheMutex.
struct RefitFrame {
    model::refitview::Snapshot state;
    float opening = 0; // smoothed 0..1; 0 means the closed code path, exactly
    bool  active() const { return opening > 0; }
};
struct RefitSmoothing {
    using Clock = std::chrono::steady_clock;
    model::AimDynamics dynamics{1.f, 1.2f, .5f};
    std::optional<Clock::time_point> at;
    bool running = false, loggedOpen = false;
    int  loggedTo = model::refitview::None;
    Clock::time_point summaryAt = Clock::now();
    uint64_t frames = 0;
} refitSmoothing;

RefitFrame refitFrame() {
    using Clock = RefitSmoothing::Clock;
    auto  now   = Clock::now();
    auto& s     = refitSmoothing;
    auto  state = model::refitview::controller().advance(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
    if (!state.active() && !s.running) return {state, 0};
    if (!s.running) {
        s.dynamics.reset(0);
        s.at = {};
        s.running = true;
        s.summaryAt = now;
        s.frames = 0;
    }
    double dt = s.at ? std::chrono::duration<double>(now - *s.at).count() : 0;
    s.at = now;
    float value = std::clamp(s.dynamics.update(state.active() ? state.opening : 0.f, dt), 0.f, 1.f);
    if (!state.active() && value < .001f) {
        // The smoothed tail has finished: from here on the output is the unmodified placement.
        s.running = false;
        s.at = {};
        s.loggedOpen = false;
        s.loggedTo = model::refitview::None;
        value = 0;
    }
    return {state, value};
}

void logRefitFrame(RefitFrame const& refit, pack::ResourceId const& gun) {
    auto& s = refitSmoothing;
    if (s.loggedOpen != refit.state.open) {
        s.loggedOpen = refit.state.open;
        logger().info("[refit-view] {} gun={}", refit.state.open ? "opening" : "closing", gun.toString());
    }
    if (refit.state.to != s.loggedTo) {
        logger().info("[refit-view] view {} -> {} gun={}", s.loggedTo, refit.state.to, gun.toString());
        s.loggedTo = refit.state.to;
    }
    ++s.frames;
    auto now = std::chrono::steady_clock::now();
    if (now - s.summaryAt >= std::chrono::seconds(1)) {
        logger().info("[refit-view] frames={} open={} rawOpening={:.3f} opening={:.3f} from={} to={} transition={:.3f} handsHidden=true gun={}",
            s.frames, refit.state.open, refit.state.opening, refit.opening, refit.state.from, refit.state.to,
            refit.state.transition, gun.toString());
        s.summaryAt = now;
        s.frames = 0;
    }
}

int   loggedRevision = -1;
std::optional<model::RenderResourceKey> resourceKey;
uint64_t resourceSerial = 0;
uint64_t firstPersonResourceSerial = 0;
std::optional<uint64_t> firstPersonAttachmentDrawSerial, firstPersonAmmoDrawSerial;
std::optional<uint64_t> firstPersonOffhandSerial, firstPersonOffhandProbeSerial;
std::optional<uint64_t> firstPersonObjectProbeSerial, firstPersonOffhandFailureSerial;
thread_local bool inNativeFirstPersonRender = false;
thread_local std::optional<glm::mat4> nativeFirstPersonBase;
thread_local std::optional<glm::mat4> nativeFirstPersonBaseInv;
std::optional<uint64_t> firstPersonSmokeSerial;
std::optional<uint64_t> thirdPersonDrawSerial, thirdPersonPaperDollDrawSerial, thirdPersonFallbackSerial;
std::optional<uint64_t> thirdPersonOffhandDrawSerial;
std::optional<uint64_t> thirdPersonHotbarDrawSerial;
std::optional<uint64_t> paperDollSlungDrawSerial, paperDollSlungFailureSerial;
thread_local int paperDollSlungDepth = 0;
std::optional<uint64_t> thirdPersonAttachmentDrawSerial, thirdPersonAmmoDrawSerial;
std::optional<uint64_t> thirdPersonLaserSerial, thirdPersonLaserFailureSerial, thirdPersonNonHandSerial;
std::optional<uint64_t> droppedItemDrawSerial, droppedItemFailureSerial;
std::optional<uint64_t> itemFrameDrawSerial, itemFrameFailureSerial;
std::optional<pack::ResourceId> lastFovGun;
pack::RenderAttachments lastWindowAttachments{};
pack::RenderAttachments lastWindowSlotAdapters{};
uint64_t textureSerial = 0;
std::atomic<uint64_t> lensD3dTextureSerial{0};
int boundSampler=-1;
struct RenderCounters {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    uint64_t hooks = 0, builds = 0, draws = 0, poseChanges = 0, invalidMeshes = 0;
    uint64_t lastPose = 0, lastMesh = 0, animationFrame = 0;
    int path=-1;
    uint64_t cacheHits=0,cacheMisses=0,frames=0,armDraws=0;
    double totalMs=0,maxMs=0,prepareMs=0,drawMs=0;
    SkinEvaluationMetrics skin;
    size_t warmFrames=0;
    double warmMs=0,warmMax=0,warmPrepare=0,warmDraw=0;
    size_t scopeFrames=0,scopeUploads=0,scopeMaxUploads=0;
    std::array<double,6> scopeMs{},scopeMaxMs{};
} counters;
bool waitingForResources = false;
uint64_t boundPackGeneration=0;
model::muzzle::OffsetCache muzzleOffsetCache; // guarded by cacheMutex, read-only public accessor
auto& muzzleMaterials=*new std::array<std::optional<mce::MaterialPtr>,2>;
enum class ScopeLensPipelineMode : int {
    Disabled   = 0,
    NormalMult = 1,
};

struct ScopeLensMaterialCache {
    bool                                     built    = false;
    int                                      lighting = -1;
    ScopeLensPipelineMode                    mode     = ScopeLensPipelineMode::Disabled;
    std::shared_ptr<mce::RenderMaterialInfo> info;
    std::optional<mce::MaterialPtr>          mat;

    void reset() {
        mat.reset();
        info.reset();
        lighting = -1;
        mode     = ScopeLensPipelineMode::Disabled;
        built    = false;
    }
} scopeLensMatCache;

#ifdef _WIN32
extern "C" __declspec(dllimport) void* __stdcall GetModuleHandleW(wchar_t const* lpModuleName);
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameW(
    void*         hModule,
    wchar_t*      lpFilename,
    unsigned long nSize
);
#endif

bool isArkeShadersActive() {
#ifdef _WIN32
    static std::mutex                         arkeMutex;
    static std::chrono::steady_clock::time_point lastPoll{};
    static bool                               hasStamp = false;
    static std::filesystem::file_time_type    lastWriteTime{};
    static bool                               cachedEnabled = false;

    void* const hArke = GetModuleHandleW(L"arke.dll");
    if (!hArke) {
        std::lock_guard lk(arkeMutex);
        cachedEnabled = false;
        hasStamp      = false;
        return false;
    }

    auto const now = std::chrono::steady_clock::now();
    std::lock_guard lk(arkeMutex);
    if (lastPoll.time_since_epoch().count() != 0 && (now - lastPoll) < std::chrono::milliseconds(250)) {
        return cachedEnabled;
    }
    lastPoll = now;

    try {
        wchar_t modBuf[1024]{};
        unsigned long const len = GetModuleFileNameW(hArke, modBuf, static_cast<unsigned long>(std::size(modBuf)));
        if (len == 0 || len >= std::size(modBuf)) {
            return cachedEnabled;
        }
        std::filesystem::path const cfgPath = std::filesystem::path(modBuf).parent_path() / "config.json";
        std::error_code             ec;
        if (!std::filesystem::exists(cfgPath, ec)) {
            cachedEnabled = false;
            hasStamp      = false;
            return false;
        }
        auto const stamp = std::filesystem::last_write_time(cfgPath, ec);
        if (!ec && (!hasStamp || stamp != lastWriteTime)) {
            std::ifstream ifs(cfgPath);
            if (ifs) {
                auto const j  = nlohmann::json::parse(ifs, nullptr, false);
                cachedEnabled = j.is_object() && j.value("enabled", false);
                lastWriteTime = stamp;
                hasStamp      = true;
            }
        }
    } catch (...) {}
    return cachedEnabled;
#else
    return false;
#endif
}

ScopeLensPipelineMode activeScopeLensPipelineMode(int lighting) {
    if (lighting == 0 && !isArkeShadersActive()) return ScopeLensPipelineMode::NormalMult;
    return ScopeLensPipelineMode::Disabled;
}
model::muzzle::ResolutionDiagnostic muzzleResolutionDiagnostic; // guarded by cacheMutex
model::muzzle::LayerDiagnostic muzzleLayerDiagnostic; // guarded by cacheMutex; not persisted
model::muzzle::ResolutionDiagnostic muzzleRtxDrawDiagnostic; // guarded by cacheMutex; once per world

struct LaserResources {
    struct MeshEntry {
        std::pair<uint32_t, bool> key;
        mce::Mesh mesh;
    };
    struct ClippedBeamMesh {
        GunVisual::DynamicGroupMesh gpu;
        std::vector<model::Vertex>  vertices;
        int                         color   = 0;
        bool                        fadeOut = true;
        int                         sky     = 15;
    };
    std::list<MeshEntry> meshes; // most recently drawn first
    std::vector<ClippedBeamMesh> clippedMeshes;
    std::unique_ptr<ResourceLocation> location;
    std::unique_ptr<ResourceLocation> mersLocation;
    std::weak_ptr<mce::TextureGroup> owner;
    TextureVariant texture;
    std::optional<mce::MaterialPtr> additiveMaterial;
    bool failed = false;
    bool loggedSubmission = false;
};
auto& laserResources = *new LaserResources;

struct TextShowResources {
    std::unique_ptr<ResourceLocation> fontLocation;
    std::unique_ptr<ResourceLocation> fontMersLocation;
    std::unique_ptr<ResourceLocation> whiteLocation;
    std::unique_ptr<ResourceLocation> whiteMersLocation;
    std::weak_ptr<mce::TextureGroup> owner;
    TextureVariant fontTexture;
    TextureVariant whiteTexture;
    uint64_t                                    d3dFontTexKey  = 0;
    std::shared_ptr<std::vector<uint8_t> const> d3dFontRgba;
    uint64_t                                    d3dWhiteTexKey = 0;
    std::shared_ptr<std::vector<uint8_t> const> d3dWhiteRgba;
    uint64_t loggedLockSerial = 0;
    bool failed = false;
    std::unordered_map<uint64_t, GunVisual::DynamicGroupMesh> rtxTextMeshes;
    GunVisual::DynamicGroupMesh rtxPredMesh;
    uint32_t rtxPredColor = 0;
    float    rtxPredScale = -1.f;
};
auto& textShowResources = *new TextShowResources;

struct RangefinderRuntimeState {
    uint64_t world = 0;
    pack::ResourceId gun{};
    int64_t lastUpdateMs = 0;
    int lastRefreshTick = 2;
    std::string text = "---";
    bool hitEntity = false;
    double hitDistance = 0.0;
    float impactProjectionY = 0.0f;
    uint32_t impactColor = 0xFFFFFFFFu;
    float impactScale = 1.0f;
    bool showImpactPrediction = false;

    void reset() {
        world = 0;
        gun = {};
        lastUpdateMs = 0;
        lastRefreshTick = 2;
        text = "---";
        hitEntity = false;
        hitDistance = 0.0;
        impactProjectionY = 0.0f;
        impactColor = 0xFFFFFFFFu;
        impactScale = 1.0f;
        showImpactPrediction = false;
    }
} rangefinderState;

std::deque<std::pair<uint64_t, std::unique_ptr<mce::Mesh>>>           retiredDynamicMeshes;
std::deque<std::pair<uint64_t, std::unique_ptr<pbr::SkinnedMeshBox>>> retiredDynamicPbrMeshes;
uint64_t dynamicMeshFrame = 0;

void retireDynamicMesh(GunVisual::DynamicGroupMesh& m) {
    if (m.mesh) {
        retiredDynamicMeshes.emplace_back(dynamicMeshFrame, std::move(m.mesh));
    }
    if (m.pbrMesh) {
        retiredDynamicPbrMeshes.emplace_back(dynamicMeshFrame, std::move(m.pbrMesh));
    }
    m.count = 0;
}

void releaseVisual(GunVisual& visual) {
    if (visual.muzzleAsset) releaseVisual(*visual.muzzleAsset);
    visual.muzzleAsset.reset(); visual.muzzle.clear();
    if (visual.shellAsset) releaseVisual(*visual.shellAsset);
    visual.shellAsset.reset(); visual.shells.clear(); visual.thirdPersonShells.clear();
    visual.mesh.reset();
    for (auto& wm : visual.windowMeshes) {
        if (!wm) continue;
        retireDynamicMesh(wm->outside);
        retireDynamicMesh(wm->changing);
    }
    visual.windowMeshes.clear();
    if (visual.windowBatch) {
        retireDynamicMesh(visual.windowBatch->gpu);
        visual.windowBatch.reset();
    }
    visual.windowSource.clear();
    for (auto& rc : visual.rtxScopeCache) {
        for (auto& m : rc.adsCutBodyMeshes) retireDynamicMesh(m);
        for (auto& m : rc.adsClippedDivMeshes) retireDynamicMesh(m);
        rc = {};
    }
    for (auto& gc : visual.rtxGunAdsCut) {
        for (auto& m : gc.cutMeshes) retireDynamicMesh(m);
        gc = {};
    }
    for (auto& ls : visual.lensSlots) {
        retireDynamicMesh(ls.gpu);
        ls.multTexture = {};
    }
    for (auto& variant:visual.rigidMeshes) variant.clear();
    visual.texture={}; visual.cutoutTexture={}; visual.energyTexture={};
    visual.pbrNormalData.reset();
    visual.pbrMersData.reset();
    auto owner=visual.textureOwner.lock();
    if (owner && visual.energyLocation) owner->unloadTexture(*visual.energyLocation,false);
    if (owner && visual.cutoutLocation) owner->unloadTexture(*visual.cutoutLocation,false);
    if (owner && visual.textureLocation) owner->unloadTexture(*visual.textureLocation,false);
    if (owner) {
        for (auto const& loc : visual.pbrLocations) owner->unloadTexture(*loc, false);
        for (auto const& ls : visual.lensSlots) {
            if (ls.multTextureLocation) owner->unloadTexture(*ls.multTextureLocation, false);
        }
    }
    visual.lensSlots.clear();
    visual.d3dDiffuseTexKey = 0;
    visual.d3dDiffuseWidth  = 0;
    visual.d3dDiffuseHeight = 0;
    visual.d3dDiffuseRgba.reset();
    visual.ringAperturePolys.clear();
    visual.pbrLocations.clear();
}

void releaseFirstPersonResources(char const* reason) {
    muzzleOffsetCache.clear();
    rangefinderState.reset();
    for (auto& material:muzzleMaterials) material.reset();
    scopeLensMatCache.reset();
    releasePlayerArms(reason);
    lastWindowAttachments={};
    lastWindowSlotAdapters={};
    loggedRevision = -1;
    counters = {};
    waitingForResources = false;
}

// Caller holds cacheMutex. TexturePtr is released before asking its original group to
// unload the Raw resource.
void releaseGunVisuals(char const* reason) {
    scopeLensMatCache.reset();
    laserResources.additiveMaterial.reset();
    laserResources.meshes.clear();
    for (auto& entry : laserResources.clippedMeshes) retireDynamicMesh(entry.gpu);
    laserResources.clippedMeshes.clear();
    laserResources.texture = {};
    if (auto owner = laserResources.owner.lock(); owner) {
        if (laserResources.location) owner->unloadTexture(*laserResources.location, false);
        if (laserResources.mersLocation) owner->unloadTexture(*laserResources.mersLocation, false);
    }
    laserResources = {};
    textShowResources.fontTexture = {};
    textShowResources.whiteTexture = {};
    if (auto owner = textShowResources.owner.lock()) {
        if (textShowResources.fontLocation) owner->unloadTexture(*textShowResources.fontLocation, false);
        if (textShowResources.fontMersLocation) owner->unloadTexture(*textShowResources.fontMersLocation, false);
        if (textShowResources.whiteLocation) owner->unloadTexture(*textShowResources.whiteLocation, false);
        if (textShowResources.whiteMersLocation) owner->unloadTexture(*textShowResources.whiteMersLocation, false);
    }
    for (auto& [k, m] : textShowResources.rtxTextMeshes) retireDynamicMesh(m);
    retireDynamicMesh(textShowResources.rtxPredMesh);
    textShowResources = {};
    for (auto& [id, visual] : cache) {
        releaseVisual(visual);
        logger().info("[gun-gpu] release {} world={} serial={} reason={}",id.display.toString(),
            resourceKey ? resourceKey->world : 0,resourceSerial,reason);
    }
    cache.clear();
    for (auto& [id,visual]:attachmentCache) releaseVisual(visual);
    attachmentCache.clear();
    for (auto& [id,visual]:attachmentIconCache) releaseVisual(visual);
    attachmentIconCache.clear();
    for (auto& [id,visual]:adapterCache) releaseVisual(visual);
    adapterCache.clear();
    for (auto& [id,visual]:ammoCache) releaseVisual(visual);
    ammoCache.clear();
    loggedPbrTextures.clear();
    pbr::resetSession();
    for (auto& slot : materials) slot.reset();
    resourceKey.reset();
}

void pruneRetiredDynamicMeshes() {
    uint64_t const maxAge = (resourceKey && resourceKey->lighting == 1) ? 2100ull : 120ull;
    while (!retiredDynamicMeshes.empty()
           && (dynamicMeshFrame - retiredDynamicMeshes.front().first > maxAge || retiredDynamicMeshes.size() > 1024)) {
        retiredDynamicMeshes.pop_front();
    }
    while (!retiredDynamicPbrMeshes.empty()
           && (dynamicMeshFrame - retiredDynamicPbrMeshes.front().first > maxAge || retiredDynamicPbrMeshes.size() > 1024)) {
        retiredDynamicPbrMeshes.pop_front();
    }
}

void releaseResources(char const* reason) {
    gHeldGunHasThermalScope.store(false, std::memory_order_relaxed);
    gThermalLocalPlayer.store(nullptr, std::memory_order_relaxed);
    {
        std::lock_guard lock(thermalCapture.mutex);
        thermalCapture.batches.clear();
        thermalCapture.totalVerts         = 0;
        thermalCapture.entityProjY        = 0.0f;
        thermalCapture.fallbackProjP22    = 0.0f;
        thermalCapture.fallbackProjP32    = 0.0f;
        thermalCapture.meshCache.clear();
        thermalCapture.matAlphaCache.clear();
        thermalCapture.alphaMaskCache.clear();
        thermalCapture.lastTexGroupPtr    = nullptr;
        thermalCapture.lastLoadedTexCount = 0;
        thermalCapture.texBlockToLoc.clear();
        thermalCapture.actorCount         = 0;
        thermalCapture.loggedFirst        = false;
        thermalCapture.loggedAlphaDiag    = false;
        thermalCapture.loggedFirstAtomic.store(false, std::memory_order_relaxed);
        thermalCapture.loggedEmptyDiag    = false;
        thermalCapture.loggedSteady       = false;
        thermalCapture.emptyThermalFrames = 0;
        thermalCapture.postFirstFrames    = 0;
        thermalCapture.postFirstNonEmpty  = 0;
        thermalCapture.hasSampleDiag      = false;
        thermalCapture.firstSourceKind    = 0;
        thermalCapture.firstPartCount     = 0;
        thermalCapture.ndcMin             = glm::vec3(1e9f);
        thermalCapture.ndcMax             = glm::vec3(-1e9f);
        thermalCapture.sampleActors.clear();
        thermalCapture.rejectedSamples.clear();
    }
    thermalCapture.tryAddSeen.store(0, std::memory_order_relaxed);
    thermalCapture.tryAddRouted.store(0, std::memory_order_relaxed);
    thermalCapture.actorRenderHits.store(0, std::memory_order_relaxed);
    thermalCapture.dataDrivenHits.store(0, std::memory_order_relaxed);
    thermalCapture.skinnedHits.store(0, std::memory_order_relaxed);
    thermalCapture.cacheMisses.store(0, std::memory_order_relaxed);
    thermalCapture.emptyPartMeshes.store(0, std::memory_order_relaxed);
    thermalCapture.shadowCtxMask.store(0, std::memory_order_relaxed);
    releaseFirstPersonResources(reason);
    firstPersonResourceSerial = 0;
    releaseGunVisuals(reason);
    retiredDynamicMeshes.clear();
    retiredDynamicPbrMeshes.clear();
}

constexpr auto resourceChange = "world/pipeline/resource-owner/sampling change";

model::RenderResourceKey gunResourceKey(IClientInstance& client, uint64_t world, void const* textures, void const* buffers) {
    auto* frameBuilder = renderDragonFrameBuilder();
    int lighting = frameBuilder && frameBuilder->isRayTracingEnabled() ? 1
        : frameBuilder && frameBuilder->isDeferredEnabled() ? 2 : 0;
    return {world, reinterpret_cast<uintptr_t>(&client), reinterpret_cast<uintptr_t>(textures),
        reinterpret_cast<uintptr_t>(buffers), reinterpret_cast<uintptr_t>(frameBuilder), lighting};
}

void bindGunVisuals(model::RenderResourceKey const& key, int requestedSampler, uint64_t packGeneration) {
    if (resourceKey && *resourceKey == key && boundSampler == requestedSampler && boundPackGeneration == packGeneration) {
        if (ocularInflateDirty.exchange(false, std::memory_order_acq_rel)) {
            for (auto& [id, visual] : attachmentCache) releaseVisual(visual);
            attachmentCache.clear();
            ++resourceSerial;
        }
        return;
    }
    ocularInflateDirty.store(false, std::memory_order_release);
    releaseGunVisuals(resourceChange);
    resourceKey = key;
    boundSampler = requestedSampler;
    boundPackGeneration = packGeneration;
    ++resourceSerial;
    scopeprobe::onLightingMode(key.lighting);
    logger().info("[gun-gpu] bind world={} serial={} rtx={} deferred={}", key.world, resourceSerial,
        key.lighting == 1, key.lighting == 2);
}

BedrockTexture& uploadGunImage(mce::TextureGroup& group,ResourceLocation const& location,mce::Image&& image) {
    cg::ImageBuffer buffer(std::move(image)); // one decoded image, no mip chain
    if (boundSampler==0) return group.uploadTexture(location,std::move(buffer));
    mce::TextureContainer container(std::move(buffer),static_cast<mce::AllowDroppingMips>(0));
    auto previousMips=container.mDescription->mMipCount;
    container.mDescription->mMipCount=1;
    auto& texture=group.uploadTexture(location,std::move(container),"tacz single-mip gun");
    std::shared_ptr<BedrockTextureData> data=texture.mBedrockTextureData;
    logger().info("[gun-sampling] upload={} mode=1 inputMips={} requestedMips=1 nativeMetadataMips={} (filter/address are material-owned; GPU sampler not inferred)",
        resourceSerial,previousMips,data ? data->mTextureDescription->mMipCount : 0);
    return texture;
}

using PbrConverter = std::vector<uint8_t> (*)(std::span<uint8_t const>, int, int);

std::shared_ptr<BedrockTextureData> uploadPbrCompanion(
    mce::TextureGroup& group, GunVisual& visual, pack::ResourceId const& sourceId, std::string const& runtimeName,
    std::string_view labSuffix, std::string_view bedrockSuffix, PbrConverter convert
) {
    try {
        auto const& packs = TaczMod::getInstance().gunPacks();
        auto png = packs.readFile(model::pbrCompanionAssetPath(sourceId, labSuffix), pack::ResourceLookup::Direct);
        if (!png) return {};
        if (png->empty() || png->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            throw std::runtime_error("invalid companion PNG size");
        }

        int width = 0, height = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
            stbi_load_from_memory(reinterpret_cast<stbi_uc const*>(png->data()), static_cast<int>(png->size()),
                &width, &height, nullptr, 4), stbi_image_free);
        if (!decoded) throw std::runtime_error(stbi_failure_reason());

        std::span<uint8_t const> rgba(decoded.get(), static_cast<size_t>(width) * height * 4);
        auto converted = convert(rgba, width, height);
        if (converted.empty()) return {};

        mce::Image image(static_cast<uint32>(width), static_cast<uint32>(height),
            mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
        image.mAlphaUsage = mce::AlphaUsage::Data;
        image.setRawImage(mce::Blob(converted.data(), converted.size()));
        auto locationName = runtimeName;
        locationName.append(bedrockSuffix);
        visual.pbrLocations.push_back(
            std::make_unique<ResourceLocation>(Core::PathView(locationName), ResourceFileSystem::Raw));
        return uploadGunImage(group, *visual.pbrLocations.back(), std::move(image)).mBedrockTextureData;
    } catch (std::exception const& e) {
        logger().warn("[gun-pbr] id={} suffix={} {}", sourceId.toString(), labSuffix, e.what());
    }
    return {};
}

// Decodes a pack PNG and uploads it under a Raw (in-memory) resource location.
bool uploadTexture(
    IClientInstance& client, std::string const& png, std::string const& name, GunVisual& visual,
    std::optional<pack::ResourceId> pbrSourceId = std::nullopt, bool retainCpuRgba = false
) {
    int   w = 0, h = 0, channels = 0;
    auto* pixels = stbi_load_from_memory(
        reinterpret_cast<stbi_uc const*>(png.data()),
        static_cast<int>(png.size()),
        &w,
        &h,
        &channels,
        4
    );
    if (!pixels) {
        logger().warn("Texture {} is not a valid PNG: {}", name, stbi_failure_reason());
        return false;
    }
    std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> decoded(pixels,stbi_image_free);
    auto rgba=std::span<uint8_t const>(pixels,static_cast<size_t>(w)*h*4);
    if (retainCpuRgba && w > 0 && h > 0) {
        visual.d3dDiffuseTexKey = ++lensD3dTextureSerial;
        visual.d3dDiffuseWidth  = static_cast<uint32_t>(w);
        visual.d3dDiffuseHeight = static_cast<uint32_t>(h);
        visual.d3dDiffuseRgba   = std::make_shared<std::vector<uint8_t> const>(rgba.begin(), rgba.end());
    }
    auto classes=model::rigidGroupAlpha(visual.rigid.groups,rgba,w,h);
    for (size_t i=0;i<visual.rigid.groups.size();++i) {
        auto kind=classes[i];
        visual.alphaClasses.push_back(kind);
        (kind==model::AlphaClass::Opaque ? visual.opaqueGroups : visual.alphaGroups).push_back(i);
    }
    mce::Image image(static_cast<uint32>(w), static_cast<uint32>(h), mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
    image.mAlphaUsage = mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(pixels, static_cast<size_t>(w) * static_cast<size_t>(h) * 4));

    auto group = client.getTextureGroup();
    if (!group) return false;
    auto runtimeName = fmt::format("tacz/runtime/{}/{}/{}/{}", resourceKey->world, resourceSerial, ++textureSerial, name);
    visual.textureLocation = std::make_unique<ResourceLocation>(Core::PathView(runtimeName), ResourceFileSystem::Raw);
    auto& texture          = uploadGunImage(*group,*visual.textureLocation,std::move(image));
    visual.textureOwner = group;
    bool fractional=std::find(visual.alphaClasses.begin(),visual.alphaClasses.end(),model::AlphaClass::Fractional)!=visual.alphaClasses.end();
    BedrockTexture* masked = nullptr;
    if (fractional) {
        std::vector<uint8_t> mask(rgba.begin(),rgba.end());
        model::javaCutoutMask(mask);
        mce::Image cutout(static_cast<uint32>(w),static_cast<uint32>(h),mce::ImageFormat::RGBA8Unorm,mce::ImageUsage::SRGB);
        cutout.mAlphaUsage=mce::AlphaUsage::Transparent;
        cutout.setRawImage(mce::Blob(mask.data(),mask.size()));
        auto cutoutName=runtimeName+"/java-cutout";
        visual.cutoutLocation=std::make_unique<ResourceLocation>(Core::PathView(cutoutName),ResourceFileSystem::Raw);
        masked=&uploadGunImage(*group,*visual.cutoutLocation,std::move(cutout));
    }
    if (pbrSourceId) {
        auto normal = uploadPbrCompanion(*group, visual, *pbrSourceId, runtimeName,
            "_n", "_normal", model::convertLabPbrNormalToBedrock);
        auto mers = uploadPbrCompanion(*group, visual, *pbrSourceId, runtimeName,
            "_s", "_mer", model::convertLabPbrSpecularToMers);
        if (normal) {
            visual.pbrNormalData = normal;
            texture.mBedrockNormalTextureData = normal;
            if (masked) masked->mBedrockNormalTextureData = normal;
        }
        if (mers) {
            visual.pbrMersData = mers;
            texture.mBedrockMERSTextureData = mers;
            if (masked) masked->mBedrockMERSTextureData = mers;
        }
        if ((normal || mers) && loggedPbrTextures.insert(*pbrSourceId).second) {
            logger().info("[gun-pbr] attached id={} normal={} mers={}", pbrSourceId->toString(), bool(normal), bool(mers));
        }
    }
    visual.texture = mce::TexturePtr(texture, *visual.textureLocation, cg::TextureSetLayerType::Color);
    if (masked) visual.cutoutTexture=mce::TexturePtr(*masked,*visual.cutoutLocation,cg::TextureSetLayerType::Color);
    else visual.cutoutTexture=visual.texture;
    logger().info("[gun-alpha] {} displayTransparency={} fullyOpaqueGroups={} alphaGroups={} fractionalGroups={} JavaCutoutThreshold=.1 maskUploaded={} (backend filtering/RTX acceptance pending)",
        name,visual.enableTransparency,visual.opaqueGroups.size(),visual.alphaGroups.size(),
        std::count(visual.alphaClasses.begin(),visual.alphaClasses.end(),model::AlphaClass::Fractional),fractional);
    logger().info("[gun-gpu] create {} ({}x{}) world={} serial={} group={}", name, w, h,
        resourceKey->world, resourceSerial, fmt::ptr(group.get()));
    return true;
}

// Baked vertices -> buffered quad mesh. With `twoSided` every quad is emitted a second time
// with reversed winding, so face culling cannot hide the model.
void inspectCachedMesh(mce::Mesh const& mesh,int bone,std::string const& name,glm::vec3 origin) {
    std::array<unsigned char,110> layout{};
    std::memcpy(layout.data(),&mesh.mVertexLayout,layout.size());
    auto word=[&](size_t at) { uint16_t v; std::memcpy(&v,layout.data()+at,2); return v; };
    size_t stride=word(0x20),position=word(2),end=stride;
    for (size_t f=1;f<15;++f) if ((word(0)&(1u<<f)) && word(2+2*f)>position) end=std::min<size_t>(end,word(2+2*f));
    size_t slot=end>=position ? end-position : 0;
    auto const& raw=mesh.mRawData.get();
    logger().info("[gun-packed-cache] bone={} name={} positionSlotBytes={} stride={} split={} rawBytes={} origin=({},{},{})",
        bone,name,slot,stride,layout[0x6c],raw.size(),origin.x,origin.y,origin.z);
    if (layout[0x6c] || (slot!=8 && slot!=12) || !stride || position+slot>stride) return;
    for (size_t i=0;i<4 && raw.size()>=stride*(i+1);++i) {
        glm::vec3 p;
        for (size_t axis=0;axis<3;++axis) {
            if (slot==8) { uint16_t h; std::memcpy(&h,raw.data()+stride*i+position+axis*2,2); p[axis]=glm::unpackHalf1x16(h); }
            else std::memcpy(&p[axis],raw.data()+stride*i+position+axis*4,4);
        }
        logger().info("[gun-packed-position] bone={} i={} packedLocal=({},{},{}) restoredLocal=({},{},{}) format={}",
            bone,i,p.x,p.y,p.z,p.x+origin.x,p.y+origin.y,p.z+origin.z,slot==8 ? "half4" : "float3");
    }
}
mce::Mesh uploadMesh(ScreenContext& screen, std::span<model::Vertex const> vertices, bool twoSided,uint& uploadedCount,
    float* uploadDelta=nullptr,double* bufferedEndMs=nullptr,bool trackFirstPerson=true) {
    // Gun-only upload/cache boundary; Java UVs stay untouched in GeoModel and
    // rigid groups. Arms have a separate uploader. No per-frame default rebuild.
    auto safeVertices=model::packedRepeatUVQuads(vertices);
    vertices=safeVertices;
    uploadedCount=static_cast<uint>(vertices.size()*(twoSided ? 2 : 1));
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(vertices.size() * (twoSided ? 2 : 1)), false);
    batch.color(1.f, 1.f, 1.f, 1.f);
    auto emit = [&](model::Vertex const& v, float normalSign) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal * normalSign, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    };
    for (size_t q = 0; q + 4 <= vertices.size(); q += 4) {
        for (size_t k = 0; k < 4; ++k) emit(vertices[q + k], 1.f);
        if (twoSided) {
            for (size_t k = 4; k-- > 0;) emit(vertices[q + k], -1.f);
        }
    }
    auto const& data = batch.mMeshData.get();
    if (uploadDelta) *uploadDelta=-1;
    if (debug::meshDiagnostics && uploadDelta) {
        auto const& positions=data.mPositions.get();
        size_t expected=vertices.size()*(twoSided ? 2 : 1);
        *uploadDelta=positions.size()==expected ? 0.f : -1.f;
        if (*uploadDelta==0) for (size_t i=0;i<positions.size();++i) {
            size_t quad=i/(twoSided ? 8 : 4), corner=i%(twoSided ? 8 : 4);
            size_t source=quad*4+(corner<4 ? corner : 7-corner);
            for (int axis=0;axis<3;++axis) *uploadDelta=std::max(*uploadDelta,std::abs(positions[i][axis]-vertices[source].pos[axis]));
        }
    }
    auto endStart=bufferedEndMs ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    auto mesh=batch.end(Tessellator::UploadMode::Buffered, "tacz gun", SupplementaryFieldAutoGenerationMode{});
    if (bufferedEndMs) *bufferedEndMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-endStart).count();
    if (debug::meshDiagnostics) {
        // Read-only 1.26.51 layout evidence; never construct/mutate the SDK's
        // empty VertexLayout placeholder. Bounds-check before inspecting raw bytes.
        std::array<unsigned char,110> layout{};
        std::memcpy(layout.data(),&mesh.mVertexLayout,layout.size());
        auto word=[&](size_t at) { uint16_t value; std::memcpy(&value,layout.data()+at,2); return value; };
        auto const& raw=mesh.mRawData.get();
        size_t offset=word(0xa),stride=word(0x20);
        size_t positionEnd=stride,positionOffset=word(2);
        for (size_t field=1;field<15;++field) if ((word(0)&(1u<<field)) && word(2+2*field)>positionOffset)
            positionEnd=std::min<size_t>(positionEnd,word(2+2*field));
        logger().info("[gun-packed] rawBytes={} stride={} UV0offset={} positionSlotBytes={} splitStream={} sourceVertices={} uploadedVertices={} (read-only CPU packed bytes, not GPU capture)",
            raw.size(),stride,offset,positionEnd>=positionOffset ? positionEnd-positionOffset : 0,layout[0x6c],safeVertices.size(),uploadedCount);
        if (!layout[0x6c] && (word(0)&0x10) && offset+4<=stride && stride && raw.size()>=stride*std::min<size_t>(8,uploadedCount)) {
            for (size_t i=0;i<std::min<size_t>(4,safeVertices.size());++i) {
                uint16_t u,v;
                std::memcpy(&u,raw.data()+stride*i+offset,2); std::memcpy(&v,raw.data()+stride*i+offset+2,2);
                logger().info("[gun-packed-UV] i={} CPU=({}, {}) words=({}, {}) expected=({}, {}) decode=({}, {})",
                    i,safeVertices[i].uv.x,safeVertices[i].uv.y,u,v,model::packUV16(safeVertices[i].uv.x),model::packUV16(safeVertices[i].uv.y),u/65535.,v/65535.);
            }
        }
    }
    if (trackFirstPerson) ++counters.builds;
    return mesh;
}

mce::Mesh uploadPreviewMesh(
    ScreenContext&                 screen,
    std::span<model::Vertex const> vertices,
    bool                           twoSided,
    uint&                          uploadedCount
) {
    auto safeVertices = model::packedRepeatUVQuads(vertices);
    vertices          = safeVertices;
    uploadedCount     = static_cast<uint>(vertices.size() * (twoSided ? 2 : 1));
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(uploadedCount), false);
    batch.color(1.f, 1.f, 1.f, 0.65f);
    glm::vec2 const lightUv = model::ammo::lightUV(15);
    auto            emit    = [&](model::Vertex const& v, float normalSign) {
        batch.mNextUV[0]         = v.uv;
        batch.mNextUV[1]         = lightUv;
        batch.mNextNormal        = glm::vec4(v.normal * normalSign, 0.f);
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    };
    for (size_t q = 0; q + 4 <= vertices.size(); q += 4) {
        for (size_t k = 0; k < 4; ++k) emit(vertices[q + k], 1.f);
        if (twoSided) {
            for (size_t k = 4; k-- > 0;) emit(vertices[q + k], -1.f);
        }
    }
    return batch.end(Tessellator::UploadMode::Buffered, "tacz gun preview", static_cast<SupplementaryFieldAutoGenerationMode>(3));
}
void buildMesh(ScreenContext& screen,GunVisual& visual,bool twoSided) {
    visual.meshTwoSided=twoSided;
    visual.mesh.emplace(uploadMesh(screen,visual.vertices,twoSided,visual.vertexCount,&visual.diagnostics.uploadDelta));
}
void ensureRigidMeshes(ScreenContext& screen,GunVisual& visual,bool twoSided,bool trackFirstPerson=true) {
    size_t variant=twoSided ? 1 : 0;
    if (visual.rigidReady[variant]) return;
    auto start=std::chrono::steady_clock::now();
    auto& meshes=visual.rigidMeshes[variant];
    meshes.clear(); meshes.reserve(visual.rigid.groups.size());
    size_t vertices=0;
    for (auto const& group:visual.rigid.groups) {
        if (debug::meshDiagnostics) logger().info("[gun-packed-group] bone={} name={} sourceVertices={}",group.bone,
            visual.model.bones[static_cast<size_t>(group.bone)%visual.model.bones.size()].name,group.vertices.size());
        auto gpu=std::make_unique<GunVisual::GroupMesh>(); // stable address, never moved/re-emplaced after drawing
        gpu->origin=model::localMeshOrigin(group.vertices);
        auto local=group.vertices;
        if (gpu->origin!=glm::vec3(0)) for (auto& v:local) v.pos-=gpu->origin;
        gpu->mesh.emplace(uploadMesh(screen,local,twoSided,gpu->count,nullptr,nullptr,trackFirstPerson));
        gpu->localVertices=std::move(local);
        vertices+=gpu->count;
        meshes.push_back(std::move(gpu));
    }
    visual.rigidReady[variant]=true;
    logger().info("[gun-rigid-build] world={} serial={} groups={} vertices={} twoSided={} CPU={:.3f} ms staticLocalHash={:016x} (one upload per group/variant/resource scope)",
        resourceKey->world,resourceSerial,meshes.size(),vertices,twoSided,
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),visual.localHash);
}

GunVisual* visualFor(IClientInstance& client, pack::ResourceId const& gunId, bool trackFirstPerson = true,
    std::optional<pack::ResourceId> const& displayOverride = std::nullopt, std::optional<int> hotbarSlot = std::nullopt) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* gun   = packs.gun(gunId);
    if (!gun) return nullptr;
    auto const* selected = displayOverride && *displayOverride != pack::ResourceId{"tacz", "default"}
        ? &*displayOverride : nullptr;
    auto const* display = selected ? packs.gunDisplay(*selected) : nullptr;
    if ((!display || !display->model || !display->texture) && gun->index.display) {
        selected = &*gun->index.display;
        display = packs.gunDisplay(*selected);
    }
    if (!display || !display->model || !display->texture) return nullptr;
    if (hotbarSlot && !display->hotbarShow.contains(*hotbarSlot)) return nullptr;
    auto const& displayId = *selected;

    auto [it, inserted] = cache.try_emplace(VisualKey{gunId,displayId,*display->model,*display->texture});
    GunVisual& visual   = it->second;
    if (trackFirstPerson) ++(inserted ? counters.cacheMisses : counters.cacheHits);
    if (!inserted) return visual.failed ? nullptr : &visual;

    try {
        auto modelText = packs.readFile(pack::assetPath(*display->model, "geo_models", ".json"),pack::ResourceLookup::Direct);
        if (!modelText) throw std::runtime_error("model file " + display->model->toString() + " not found");
        auto png = packs.readFile(pack::assetPath(*display->texture, "textures", ".png"),pack::ResourceLookup::Direct);
        if (!png) throw std::runtime_error("texture file " + display->texture->toString() + " not found");

        visual.model     = model::parseGeoModel(pack::parseJsonText(*modelText));
        visual.thirdPersonScale=display->transformScale.thirdperson;
        visual.groundScale=display->transformScale.ground;
        visual.fixedScale=display->transformScale.fixed;
        visual.offhandShow = display->offhandShow;
        visual.hotbarShow = display->hotbarShow;
        visual.shellWindows=model::shell::windows(visual.model);
        visual.shellSettings=display->shell;
        visual.muzzleSettings=display->muzzleFlash;
        visual.muzzleBone=visual.model.find("muzzle_flash");
        visual.laserBone = model::laser::gunLaserBone(visual.model);
        visual.laserConfig = gun::laser::configOf(display->raw);
        visual.enableTransparency=display->enableTransparency;
        visual.idleModelFov=display->modelFov;
        visual.zoomModelFov=display->zoomModelFov;
        visual.ads=display->ads;
        visual.textShows = display->textShows;
        auto const& geo  = visual.model;
        visual.armPaths = {geo.path(geo.find("lefthand_pos")), geo.path(geo.find("righthand_pos"))};
        visual.transform = model::firstPersonIdleTransform(geo);
        visual.idleView = model::positioningInverse(geo, geo.path(geo.find("idle_view")));
        int iron = geo.find("iron_view");
        visual.ironView = iron >= 0 ? model::positioningInverse(geo, geo.path(iron)) : visual.idleView;
        if (iron < 0) logger().warn("[ads] {} has no iron_view; retaining idle placement", displayId.toString());
        std::string missingRefit;
        for (int type = model::refitview::None; type < model::refitview::SlotCount; ++type) {
            auto name = std::string(model::refitViewNode(type));
            int  node = geo.find(name);
            // A missing node is an empty path, which is the identity matrix, as in Java.
            auto view = model::positioningInverse(geo, geo.path(node));
            (type < 0 ? visual.refitWhole : visual.refitViews[static_cast<size_t>(type)]) = view;
            if (node < 0) missingRefit += (missingRefit.empty() ? "" : ", ") + name;
        }
        if (!missingRefit.empty()) logger().info("[refit-view] {} has no {}; those views use the identity placement (Java behaviour)", displayId.toString(), missingRefit);
        visual.rigid=model::compileRigidGunModel(geo);
        visual.localHash=14695981039346656037ull;
        for (auto const& group:visual.rigid.groups) {
            visual.localHash^=model::positionHash(group.vertices); visual.localHash*=1099511628211ull;
        }
        logger().info("Gun model {}: {} bones, {} rigid groups; model={} texture={}",displayId.toString(),geo.bones.size(),
            visual.rigid.groups.size(),display->model->toString(),display->texture->toString());
        if (!uploadTexture(client, *png, display->texture->ns + "/" + display->texture->path, visual, *display->texture)) {
            throw std::runtime_error("texture upload failed");
        }
        return &visual;
    } catch (std::exception const& e) {
        logger().error("Cannot render gun display {}: {}", displayId.toString(), e.what());
    }
    visual.failed = true;
    return nullptr;
}

GunVisual* shellAssetFor(ScreenContext& screen,IClientInstance& client,GunVisual& gun,pack::ResourceId const& gunId) {
    if (gun.shellAssetAttempted) return gun.shellAsset && !gun.shellAsset->failed ? gun.shellAsset.get() : nullptr;
    gun.shellAssetAttempted=true;
    auto const& packs=TaczMod::getInstance().gunPacks();
    bool gpuStarted=false;
    try {
        auto loaded=pack::loadShellAssets(packs,gunId);
        gun.shellAsset=std::make_unique<GunVisual>();
        auto& asset=*gun.shellAsset;
        asset.model=std::move(loaded.model);
        asset.vertices=model::bake(asset.model,[](auto const&,auto const*) { return model::Visit::Draw; });
        if (asset.vertices.empty()) throw std::runtime_error("empty shell mesh");
        // Generic ammo geometry: no gun functional bones/additional magazine instancing.
        asset.rigid.groups.push_back({-1,false,asset.vertices});
        gpuStarted=true;
        if (!uploadTexture(client,loaded.png,"shell/"+loaded.textureId.ns+"/"+loaded.textureId.path,asset,loaded.textureId))
            throw std::runtime_error("shell texture upload failed");
        buildMesh(screen,asset,false); // immutable shared mesh, no per-instance/frame upload
        if (!asset.mesh || !asset.mesh->isValid()) throw std::runtime_error("invalid shell GPU mesh");
        return &asset;
    } catch (std::exception const& e) {
        if (gun.shellAsset) gun.shellAsset->failed=true;
        if (gpuStarted) logger().error("[shell-backend-open] gun={} {}; backend acceptance blocked",gunId.toString(),e.what());
        else logger().info("[shell-unavailable] gun={} {}; no substitute shell",gunId.toString(),e.what());
        return nullptr;
    }
}

MovingBlockActorRenderer* movingBlockRenderer(IClientInstance& client) {
    auto& dispatcher = client.getBlockEntityRenderDispatcher();
    return static_cast<MovingBlockActorRenderer*>(dispatcher.mRenderers.get()[BlockActorRendererId::MovingBlock].get());
}

bool isMaterialResolved(mce::MaterialPtr const& mat) {
    auto const* info = mat.mRenderMaterialInfoPtr.get();
    return info && info->mPtr.get() != nullptr;
}

mce::MaterialPtr const* gunMaterial(int index, ItemInHandRenderer& renderer, IClientInstance& client) {
    if (index < 0 || index >= MaterialCount) return nullptr;
    auto& slot = materials[index];
    if (!slot) {
        switch (index) {
        case 0:
            // TACZ draws guns with entityCutout (alpha test); entity_alphatest lives in switchable().
            slot.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"entity_alphatest"});
            if (!isMaterialResolved(*slot)) {
                slot.emplace(mce::RenderMaterialGroup::common(), HashedString{"entity_alphatest"});
            }
            break;
        case 1:
            slot.emplace(renderer.mEntityMaterial.get());
            break;
        case 2:
            slot.emplace(renderer.mStaticMaterial.get());
            break;
        case 3:
            slot.emplace(renderer.mMatAlphaBlock.get());
            break;
        case 4:
            slot.emplace(mce::RenderMaterialGroup::common(), HashedString{"debug"});
            break;
        case 5:
            slot.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"holo_hand_pointer"});
            break;
        case 6:
        case 7:
            if (resourceKey->lighting == 1 && index == 6) {
                slot.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"entity_alphatest"});
            } else if (auto* selected=model::heldMaterial(renderer,resourceKey->lighting,index==7,
                [&](bool blend) -> mce::MaterialPtr const* {
                    auto* moving=movingBlockRenderer(client);
                    if (!moving) return nullptr;
                    auto layer=blend ? BlockRenderLayer::RenderlayerBlend : BlockRenderLayer::RenderlayerAlphatest;
                    return &moving->mBlockMaterials[static_cast<int>(layer)].get();
                })) {
                slot.emplace(*selected);
            } else {
                // The default constructor is not exported; an unknown name gives an empty material.
                slot.emplace(mce::RenderMaterialGroup::common(), HashedString{"tacz_missing_material"});
            }
            if (!isMaterialResolved(*slot)) {
                if (auto* fallback=model::heldMaterial(renderer,resourceKey->lighting,index==7,
                    [&](bool blend) -> mce::MaterialPtr const* {
                        auto* moving=movingBlockRenderer(client);
                        if (!moving) return nullptr;
                        auto layer=blend ? BlockRenderLayer::RenderlayerBlend : BlockRenderLayer::RenderlayerAlphatest;
                        return &moving->mBlockMaterials[static_cast<int>(layer)].get();
                    })) {
                    slot.emplace(*fallback);
                }
            }
            break;
        }
    }
    return isMaterialResolved(*slot) ? &*slot : nullptr;
}

std::string str(glm::vec3 v) { return fmt::format("({:.3f}, {:.3f}, {:.3f})", v.x, v.y, v.z); }

std::string str(glm::mat4 const& m) {
    std::string out;
    for (int row = 0; row < 4; ++row) {
        out += fmt::format("[{:.3f} {:.3f} {:.3f} {:.3f}]", m[0][row], m[1][row], m[2][row], m[3][row]);
    }
    return out;
}

// Pops a pushed matrix (the MatrixStackRef destructor is not relied on; see Lamium CellMesh).
void pop(MatrixStack::MatrixStackRef& ref) {
    ref.stack->_isDirty = true;
    if (ref.stack->sortOrigin->has_value() && (ref.stack->stack->size() - 1) <= ref.stack->sortOrigin->value()) {
        ref.stack->sortOrigin->reset();
    }
    ref.stack->stack->pop_back();
    ref.mat   = nullptr;
    ref.stack = nullptr;
}

bool drawRigidGroup(ScreenContext& screen, model::BoneFrame const& frame, int bone, GunVisual::GroupMesh& mesh,
    mce::MaterialPtr const& material, TextureVariant const& texture,
    GunVisual const* pbrOwner = nullptr, bool twoSided = false, bool pbrBlended = false,
    bool previewTranslucent = false) {
    if (!model::drawableRigidBone(frame, bone)) return false;
    auto matrix = screen.camera.worldMatrixStack->push(false);
    matrix.stack->_isDirty = true;
    matrix.mat->_m = matrix.mat->_m.get() * model::localMeshMatrix(frame.world[bone], mesh.origin);
    try {
        if (previewTranslucent) {
            if (!mesh.previewMesh && !mesh.localVertices.empty()) {
                mesh.previewMesh.emplace(uploadPreviewMesh(screen, mesh.localVertices, twoSided, mesh.previewCount));
            }
            if (mesh.previewMesh && mesh.previewCount > 0) {
                model::hole::SingleBlockScope const sbScope(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
                mesh.previewMesh->renderMesh(
                    screen, material, texture, 0, mesh.previewCount, OffscreenCaptureDescription{}, nullptr
                );
            } else {
                mesh.mesh->renderMesh(screen, material, texture, 0, mesh.count, OffscreenCaptureDescription{}, nullptr);
            }
        } else {
            bool pbrDrawn = false;
            if (resourceKey && resourceKey->lighting == 2 && pbrOwner
                && (pbrOwner->pbrMersData || pbrOwner->pbrNormalData) && !mesh.localVertices.empty()) {
                if (!mesh.pbrAttempted) {
                    mesh.pbrAttempted = true;
                    auto box = std::make_unique<pbr::SkinnedMeshBox>();
                    if (box->build(screen, mesh.localVertices, twoSided, "tacz gun pbr")) {
                        mesh.pbrMesh = std::move(box);
                    }
                }
                if (mesh.pbrMesh) {
                    pbrDrawn = pbr::draw(
                        screen,
                        *mesh.pbrMesh,
                        texture,
                        pbrOwner->pbrMersData,
                        pbrOwner->pbrNormalData,
                        pbrBlended,
                        nullptr,
                        true
                    );
                }
            }
            if (!pbrDrawn) {
                mesh.mesh->renderMesh(screen, material, texture, 0, mesh.count, OffscreenCaptureDescription{}, nullptr);
            }
        }
    } catch (...) { pop(matrix); throw; }
    pop(matrix);
    return true;
}

void drawShells(ItemInHandRenderer& renderer,BaseActorRenderContext& context,GunVisual& gun,
    anim::Snapshot const& pose,glm::mat4 const& base,glm::mat4 const& correction,int materialIndex) {
    gun.thirdPersonShells.clear();
    gun.shells.begin({pose.world,pose.shellEpoch,resourceSerial,pose.dimension});
    auto requests=anim::takeShellRequests(pose.world,pose.shellEpoch);
    if (!requests) { gun.shells.clear(); return; } // old published pose after a selection/session clear
    if (!gun.shellSettings || !model::shell::valid(*gun.shellSettings)) { gun.shells.clear(); return; }
    auto const& settings=*gun.shellSettings;
    int64_t now=shellWallMillis();
    gun.shells.expire(settings,now);
    if (requests->empty() && gun.shells.entries.empty()) return;
    auto& screen=context.mScreenContext;
    auto* asset=shellAssetFor(screen,context.mClientInstance,gun,*pose.gun);
    now=shellWallMillis(); // first GPU/asset preparation must not restart or pause the lifetime
    for (auto const& request:*requests) {
        bool locator=request.window>=0 && static_cast<size_t>(request.window)<gun.shellWindows.size();
        int bone=locator ? gun.shellWindows[request.window] : -1;
        // gunVisibility deliberately hides the locator's own cubes. Its PARENT
        // visibility governs the functional renderer, not that artificial hide.
        if (bone<0) continue;
        bool spawned=gun.shells.enqueue(request,asset!=nullptr);
        if (request.diagnostic && !spawned) logger().info("[shell-capture] gun={} locator={} requestMs={} status=no-assets origin=unresolved",
            pose.gun->toString(),request.window,request.at);
    }
    gun.shells.expire(settings,now); // delayed first render never revives an expired request
    if (!asset) return;
    for (auto const& [window,queue]:gun.shells.entries) {
        int bone=gun.shellWindows[window];
        if (!gun.frame.parentVisible[bone]) continue;
        auto captured=gun.modelView*gun.frame.world[bone];
        for (auto const& shell:queue) if (!shell.captured && shell.request.diagnostic) {
            auto projectedView=correction*captured[3];
            auto view=glm::vec3(projectedView)/(projectedView.w!=0 ? projectedView.w : 1.f);
            auto world=glm::vec3(base*glm::vec4(view,1))+screen.camera.mPosition.get();
            logger().info("[shell-capture] gun={} locator={} requestMs={} captureMs={} viewOrigin=({:.6f},{:.6f},{:.6f}) worldOrigin=({:.6f},{:.6f},{:.6f}) lifetimeMs={}",
                pose.gun->toString(),window ? "shell_"+std::to_string(window) : "shell",shell.request.at,now,
                view.x,view.y,view.z,world.x,world.y,world.z,model::shell::lifetime(settings));
        }
        gun.shells.capture(window,captured);
    }
    // ShellRender always uses entityCutout, even for a translucent gun display.
    int cutoutIndex=materialIndex==7 ? 6 : materialIndex;
    auto const* material=gunMaterial(cutoutIndex,renderer,context.mClientInstance);
    if (!material || !asset->mesh || !asset->mesh->isValid()) {
        if (!gun.shellBackendWarning) logger().error("[shell-backend-open] gun={} shell material/mesh unavailable; backend acceptance blocked",pose.gun->toString());
        gun.shellBackendWarning=true; return;
    }
    auto const& texture=(cutoutIndex==4 || cutoutIndex==5) ? TextureVariant{} : asset->cutoutTexture;
    for (auto const& [window,queue]:gun.shells.entries) for (auto const& shell:queue) {
        if (!shell.captured || !gun.frame.parentVisible[gun.shellWindows[window]]) continue;
        auto matrix=screen.camera.worldMatrixStack->push(false);
        matrix.stack->_isDirty=true;
        matrix.mat->_m=base*model::shell::viewMatrix(correction,*shell.captured,settings,shell.request,shellWallMillis());
        try { asset->mesh->renderMesh(screen,*material,texture,0,asset->vertexCount,OffscreenCaptureDescription{},nullptr); }
        catch (...) { pop(matrix); throw; }
        pop(matrix);
    }
}

void drawThirdPersonShells(BaseActorRenderContext& context,GunVisual& gun,anim::Snapshot const& pose,
    model::BoneFrame const& tpFrame,glm::mat4 const& placement,mce::MaterialPtr const& cutout) {
    gun.shells.clear();
    if (!context.mImpl || !pose.gun) { gun.thirdPersonShells.clear(); return; }
    gun.thirdPersonShells.begin({pose.world,pose.shellEpoch,resourceSerial,pose.dimension});
    auto requests=anim::takeShellRequests(pose.world,pose.shellEpoch);
    if (!requests) { gun.thirdPersonShells.clear(); return; }
    if (!gun.shellSettings || !model::shell::valid(*gun.shellSettings)) { gun.thirdPersonShells.clear(); return; }
    auto const& settings=*gun.shellSettings;
    int64_t now=shellWallMillis();
    gun.thirdPersonShells.expire(settings,now);
    if (requests->empty() && gun.thirdPersonShells.entries.empty()) return;
    auto& screen=context.mScreenContext;
    auto* asset=shellAssetFor(screen,context.mClientInstance,gun,*pose.gun);
    now=shellWallMillis();
    for (auto const& request:*requests) {
        bool locator=request.window>=0 && static_cast<size_t>(request.window)<gun.shellWindows.size();
        int bone=locator ? gun.shellWindows[request.window] : -1;
        if (bone<0) continue;
        bool spawned=gun.thirdPersonShells.enqueue(request,asset!=nullptr);
        if (request.diagnostic && !spawned) logger().info("[3p-shell-capture] gun={} locator={} requestMs={} status=no-assets origin=unresolved",
            pose.gun->toString(),request.window,request.at);
    }
    gun.thirdPersonShells.expire(settings,now);
    if (!asset || !asset->mesh || !asset->mesh->isValid()) return;
    auto camera=context.mImpl->mCameraPosition.get();
    glm::vec3 camPos{camera.x,camera.y,camera.z};
    for (auto const& [window,queue]:gun.thirdPersonShells.entries) {
        int bone=gun.shellWindows[window];
        if (!tpFrame.parentVisible[bone]) continue;
        auto captured=model::shell::captureWorldPose(placement*tpFrame.world[bone],camPos);
        for (auto const& shell:queue) if (!shell.captured && shell.request.diagnostic) {
            auto origin=glm::vec3(captured[3]);
            logger().info("[3p-shell-capture] gun={} locator={} requestMs={} captureMs={} worldOrigin=({:.6f},{:.6f},{:.6f}) lifetimeMs={}",
                pose.gun->toString(),window ? "shell_"+std::to_string(window) : "shell",shell.request.at,now,
                origin.x,origin.y,origin.z,model::shell::lifetime(settings));
        }
        gun.thirdPersonShells.capture(window,captured);
    }
    for (auto const& [window,queue]:gun.thirdPersonShells.entries) for (auto const& shell:queue) {
        if (!shell.captured || !tpFrame.parentVisible[gun.shellWindows[window]]) continue;
        auto matrix=screen.camera.worldMatrixStack->push(false);
        matrix.stack->_isDirty=true;
        matrix.mat->_m=model::shell::worldMatrix(*shell.captured,camPos,settings,shell.request,shellWallMillis());
        try { asset->mesh->renderMesh(screen,cutout,asset->cutoutTexture,0,asset->vertexCount,OffscreenCaptureDescription{},nullptr); }
        catch (...) { pop(matrix); throw; }
        pop(matrix);
    }
}

GunVisual* muzzleAssetFor(ScreenContext& screen,IClientInstance& client,GunVisual& gun,pack::ResourceId const& gunId) {
    if (gun.muzzleAssetAttempted) return gun.muzzleAsset && !gun.muzzleAsset->failed ? gun.muzzleAsset.get() : nullptr;
    gun.muzzleAssetAttempted=true;
    bool gpuStarted=false;
    try {
        auto loaded=pack::loadMuzzleAssets(TaczMod::getInstance().gunPacks(),gunId);
        gun.muzzleAsset=std::make_unique<GunVisual>();
        auto& asset=*gun.muzzleAsset;
        asset.vertices=model::muzzle::slotVertices();
        asset.enableTransparency=true;
        asset.rigid.groups.push_back({-1,true,asset.vertices});
        gpuStarted=true;
        if (!uploadTexture(client,loaded.png,"muzzle/"+loaded.textureId.ns+"/"+loaded.textureId.path,asset))
            throw std::runtime_error("muzzle texture upload failed");
        int ew = 0, eh = 0, ech = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decodedEnergy(
            stbi_load_from_memory(reinterpret_cast<stbi_uc const*>(loaded.png.data()),
                static_cast<int>(loaded.png.size()), &ew, &eh, &ech, 4),
            stbi_image_free);
        if (auto group = client.getTextureGroup(); decodedEnergy && group) {
            std::vector<uint8_t> energyPixels(
                decodedEnergy.get(), decodedEnergy.get() + static_cast<size_t>(ew) * static_cast<size_t>(eh) * 4);
            model::muzzle::premultiplyEnergyRgba(energyPixels);
            mce::Image energyImage(static_cast<uint32_t>(ew), static_cast<uint32_t>(eh),
                mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
            energyImage.mAlphaUsage = mce::AlphaUsage::Transparent;
            energyImage.setRawImage(mce::Blob(energyPixels.data(), energyPixels.size()));
            auto energyPath = fmt::format("tacz/runtime/{}/{}/{}/muzzle/{}/{}/energy",
                resourceKey->world, resourceSerial, ++textureSerial, loaded.textureId.ns, loaded.textureId.path);
            asset.energyLocation = std::make_unique<ResourceLocation>(Core::PathView(energyPath), ResourceFileSystem::Raw);
            auto& energyTex = uploadGunImage(*group, *asset.energyLocation, std::move(energyImage));
            asset.energyTexture = mce::TexturePtr(energyTex, *asset.energyLocation, cg::TextureSetLayerType::Color);
        }
        buildMesh(screen,asset,false);
        if (!asset.mesh || !asset.mesh->isValid()) throw std::runtime_error("muzzle GPU mesh invalid");
        return &asset;
    } catch (std::exception const& e) {
        if (gun.muzzleAsset) gun.muzzleAsset->failed=true;
        if (gpuStarted) logger().error("[muzzle-backend-open] gun={} {}; backend acceptance blocked",gunId.toString(),e.what());
        else logger().info("[muzzle-unavailable] gun={} {}; no substitute texture",gunId.toString(),e.what());
        return nullptr;
    }
}

mce::MaterialPtr const* muzzleMaterial(bool glow) {
    auto& material=muzzleMaterials[glow ? 1 : 0];
    if (!material) {
        // Native translucent + charged-creeper additive energy pass. Never substitute
        // another material on resolution failure; RTX uses a separate fixed cutout route.
        // User-approved native culling/alpha-test differences; do not mutate a
        // shared material or resolve these entity names from common.json again.
        material.emplace(model::muzzle::materialGroup<mce::RenderMaterialGroup>(),
            HashedString{model::muzzle::materialName(glow)});
        auto* info=material->mRenderMaterialInfoPtr.get();
        auto* native=info ? info->mPtr.get() : nullptr;
        auto uv=model::muzzle::uvAnimation(glow);
        if (native) logger().info("[muzzle-material] layer={} material={} src={} dst={} blend={} depthWrite={} uvAnim=({},{},{},{}) (native descriptor only; normal/deferred/RTX GPU acceptance pending)",
            glow ? "energy" : "background",native->mFullMaterialName.get(),
            static_cast<int>(native->blendStateDescription->blendSource),static_cast<int>(native->blendStateDescription->blendDestination),
            native->blendStateDescription->enableBlend,static_cast<int>(native->depthStencilStateDescription->depthWriteMask),
            uv[0],uv[1],uv[2],uv[3]);
    }
    auto* info=material->mRenderMaterialInfoPtr.get();
    return info && info->mPtr ? &*material : nullptr;
}

GunVisual* attachmentVisualFor(IClientInstance& client,pack::ResourceId const& id,bool trackFirstPerson=true,bool* noModelOut=nullptr) {
    if (noModelOut) *noModelOut = false;
    auto [it,inserted]=attachmentCache.try_emplace(id);
    auto& asset=it->second;
    if (trackFirstPerson) ++(inserted ? counters.cacheMisses : counters.cacheHits);
    if (!inserted) {
        if (noModelOut) *noModelOut = asset.noModel;
        return asset.failed || asset.noModel ? nullptr : &asset;
    }
    try {
        auto const& packs = TaczMod::getInstance().gunPacks();
        auto loadedOpt=pack::loadOptionalAttachmentAssets(packs,id,activeOcularInflate());
        if (!loadedOpt) {
            // Attachments such as built-in OEM stocks declare no 3D mesh or texture; treat cleanly like Java.
            asset.noModel = true;
            if (noModelOut) *noModelOut = true;
            return nullptr;
        }
        auto loaded = std::move(*loadedOpt);
        asset.model=std::move(loaded.model);
        asset.laserBones = model::laser::attachmentLaserBones(asset.model);
        auto const* entry = packs.attachment(id);
        if (entry && entry->index.display) {
            if (auto const* display = packs.attachmentDisplay(*entry->index.display)) {
                asset.laserConfig = gun::laser::configOf(display->raw);
                asset.idleScopeHeightAdjust = display->idleScopeHeightAdjust;
                asset.scopeViews = display->views;
                asset.isScope = display->scope;
                asset.isSight = display->sight;
                asset.textShows = display->textShows;
                asset.lensConfig = model::scope::parseScopeLensConfig(display->raw);
            }
        }
        asset.scopeViewBone=model::scope::scopeViewBone(asset.model,asset.scopeViews);
        asset.oculars = model::scope::collectOculars(asset.model);
        asset.impactPredictionBone = asset.model.find("rangefinder_impact_prediction_pos");
        asset.opticModel = (asset.isScope || asset.isSight) && !asset.oculars.empty();
        asset.rigid=model::compileRigidGunModel(asset.model);
        model::evaluateBoneFrame(asset.model,asset.rigid,{},model::attachmentVisibility,asset.frame);
        if (asset.opticModel) {
            model::evaluateBoneFrame(asset.model,asset.rigid,{},model::scope::acogVisibility,asset.opticFrame);
        }
        asset.vertices=model::bake(asset.model,model::attachmentVisibility);
        if (asset.vertices.empty()) {
            if (!asset.laserBones.empty()) return &asset;
            throw std::runtime_error("empty physical attachment mesh");
        }
        // Attachments use Java entityCutout, independently of gun display transparency.
        if (!uploadTexture(client,loaded.png,"attachment/"+loaded.textureId.ns+"/"+loaded.textureId.path,asset,loaded.textureId,true))
            throw std::runtime_error("attachment texture upload failed");
        if (asset.opticModel && asset.isScope && asset.lensConfig.hasOverlay()) {
            auto group = client.getTextureGroup();
            int pw = 0, ph = 0, pch = 0;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> lensPng(
                stbi_load_from_memory(
                    reinterpret_cast<stbi_uc const*>(loaded.png.data()),
                    static_cast<int>(loaded.png.size()),
                    &pw,
                    &ph,
                    &pch,
                    4
                ),
                stbi_image_free
            );
            if (group && lensPng && pw > 0 && ph > 0) {
                std::span<uint8_t const> const pngRgba(
                    lensPng.get(),
                    static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4
                );
                model::BoneFrame fullRest;
                model::evaluateBoneFrame(
                    asset.model,
                    asset.rigid,
                    {},
                    [](auto const&, auto const*) { return model::Visit::Draw; },
                    fullRest
                );
                auto const& drawFrame = asset.scopeDrawFrame();
                std::vector<model::Vertex> ringVerts;
                for (auto const& rg : asset.rigid.groups) {
                    if (model::scope::part(asset.model, rg.bone) != model::scope::Part::Ring) continue;
                    glm::mat4 const& bm = drawFrame.world[rg.bone];
                    glm::mat3 const  nm(bm);
                    for (auto const& v : rg.vertices) {
                        model::Vertex tv = v;
                        tv.pos           = glm::vec3(bm * glm::vec4(v.pos, 1.f));
                        float const nl   = glm::length(nm * v.normal);
                        tv.normal        = nl > 1e-6f ? (nm * v.normal) / nl : v.normal;
                        ringVerts.push_back(tv);
                    }
                }
                asset.ringAperturePolys.assign(asset.oculars.size(), {});
                std::vector<glm::vec3> candidateViews;
                for (size_t b = 0; b < asset.model.bones.size() && b < fullRest.world.size(); ++b) {
                    std::string_view const bn = asset.model.bones[b].name;
                    if (bn == "scope_view" || bn.starts_with("scope_view_")) {
                        candidateViews.emplace_back(fullRest.world[b][3]);
                    }
                }
                for (size_t s = 0; s < asset.oculars.size(); ++s) {
                    bool const isScopeOcular = asset.isScope && (!asset.isSight || asset.oculars[s].isScopeOcular);
                    if (!isScopeOcular) continue;
                    std::vector<model::Vertex> ocularVerts;
                    glm::vec3                  ocularCenter{0.f};
                    for (auto const& rg : asset.rigid.groups) {
                        if (model::scope::part(asset.model, rg.bone) != model::scope::Part::Ocular) continue;
                        auto slotOpt = model::scope::ocularSlot(asset.model, asset.oculars, rg.bone);
                        if (!slotOpt || static_cast<size_t>(*slotOpt) != s) continue;
                        glm::mat4 const& bm = drawFrame.world[rg.bone];
                        glm::mat3 const  nm(bm);
                        for (auto const& v : rg.vertices) {
                            model::Vertex tv = v;
                            tv.pos           = glm::vec3(bm * glm::vec4(v.pos, 1.f));
                            float const nl   = glm::length(nm * v.normal);
                            tv.normal        = nl > 1e-6f ? (nm * v.normal) / nl : v.normal;
                            ocularCenter += tv.pos;
                            ocularVerts.push_back(tv);
                        }
                    }
                    if (!ocularVerts.empty()) {
                        ocularCenter /= static_cast<float>(ocularVerts.size());
                    }
                    int const viewBone = model::scope::scopeViewBoneForIndex(asset.model, asset.oculars[s].order);
                    glm::vec3 const fallbackEyePos =
                        (viewBone >= 0 && static_cast<size_t>(viewBone) < fullRest.world.size())
                            ? glm::vec3(fullRest.world[static_cast<size_t>(viewBone)][3])
                            : glm::vec3{0.f, 0.f, 10.f};
                    glm::vec3 const eyePos =
                        model::scope::selectScopeViewEyePos(ocularCenter, candidateViews, fallbackEyePos);
                    auto builtMult = model::scope::buildScopeLensSlot(
                        ocularVerts,
                        eyePos,
                        pngRgba,
                        pw,
                        ph,
                        asset.lensConfig,
                        512,
                        ringVerts,
                        model::scope::ScopeLensBlendMode::Multiplicative
                    );
                    if (!builtMult.valid()) continue;
                    if (!builtMult.ringAperturePoly.empty()) {
                        asset.ringAperturePolys[s] = std::move(builtMult.ringAperturePoly);
                    }

                    GunVisual::ScopeLensSlotVisual slotVis;
                    slotVis.slot          = s;
                    slotVis.sourceQuad    = std::move(builtMult.quad);
                    slotVis.d3dTextureKey = ++lensD3dTextureSerial;
                    slotVis.d3dTexSize    = static_cast<uint32_t>(builtMult.size);
                    slotVis.d3dRgba       = std::make_shared<std::vector<uint8_t> const>(std::move(builtMult.rgba));
                    slotVis.d3dDistTexKey = ++lensD3dTextureSerial;
                    slotVis.d3dDistR16    = std::make_shared<std::vector<uint16_t> const>(std::move(builtMult.distR16));

                    mce::Image multImg(
                        static_cast<uint32_t>(builtMult.size),
                        static_cast<uint32_t>(builtMult.size),
                        mce::ImageFormat::RGBA8Unorm,
                        mce::ImageUsage::SRGB
                    );
                    multImg.mAlphaUsage = mce::AlphaUsage::Transparent;
                    multImg.setRawImage(mce::Blob(slotVis.d3dRgba->data(), slotVis.d3dRgba->size()));
                    auto multPath = fmt::format(
                        "tacz/runtime/{}/{}/{}/scope-lens-mult/{}/{}/{}",
                        resourceKey->world,
                        resourceSerial,
                        ++textureSerial,
                        loaded.textureId.ns,
                        loaded.textureId.path,
                        s
                    );
                    slotVis.multTextureLocation =
                        std::make_unique<ResourceLocation>(Core::PathView(multPath), ResourceFileSystem::Raw);
                    auto& multGpuTex = uploadGunImage(*group, *slotVis.multTextureLocation, std::move(multImg));
                    slotVis.multTexture = mce::TexturePtr(
                        multGpuTex, *slotVis.multTextureLocation, cg::TextureSetLayerType::Color
                    );

                    asset.lensSlots.push_back(std::move(slotVis));
                }
                if (!asset.lensSlots.empty()) {
                    logger().info(
                        "[scope-lens] built id={} slots={} tint=#{:06X} tintStr={:.2f} vigStr={:.2f} vigW={:.2f} mode={}",
                        id.toString(),
                        asset.lensSlots.size(),
                        asset.lensConfig.tintRgb,
                        asset.lensConfig.tintStrength,
                        asset.lensConfig.vignetteStrength,
                        asset.lensConfig.vignetteWidth,
                        static_cast<int>(asset.lensConfig.visionMode)
                    );
                }
            }
        }
        return &asset;
    } catch (std::exception const& e) {
        logger().warn("[attachment-unavailable] id={} {}; no substitute model/texture (once per resource scope)",id.toString(),e.what());
        asset.failed=true;
        return nullptr;
    }
}

GunVisual* standaloneAttachmentVisualFor(
    IClientInstance&             client,
    pack::GunPackRegistry const& packs,
    pack::ResourceId const&      id
) {
    bool noModel = false;
    if (auto* v = attachmentVisualFor(client, id, false, &noModel)) return v;
    if (!noModel) return nullptr;

    auto [it, inserted] = attachmentIconCache.try_emplace(id);
    auto& asset         = it->second;
    if (!inserted) return asset.failed || asset.noModel ? nullptr : &asset;
    try {
        auto icon = pack::itemIcon(packs, {pack::ItemKind::Attachment, id});
        if (!icon) {
            asset.noModel = true;
            return nullptr;
        }
        auto bytes = packs.readFile(*icon, pack::ResourceLookup::Direct);
        if (!bytes || bytes->empty() || bytes->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            throw std::runtime_error("attachment icon PNG missing or invalid");
        }
        int w = 0, h = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(
                reinterpret_cast<stbi_uc const*>(bytes->data()),
                static_cast<int>(bytes->size()),
                &w,
                &h,
                nullptr,
                4
            ),
            stbi_image_free
        );
        if (!pixels) throw std::runtime_error("attachment icon PNG decode failed");
        asset.model    = model::buildItemIconGeoModel({pixels.get(), static_cast<size_t>(w) * h * 4}, w, h);
        asset.is2dIcon = true;
        asset.rigid    = model::compileRigidGunModel(asset.model);
        if (asset.rigid.groups.empty()) throw std::runtime_error("empty attachment 2d mesh");
        model::evaluateBoneFrame(
            asset.model,
            asset.rigid,
            {},
            [](model::Bone const&, model::Bone const*) { return model::Visit::Draw; },
            asset.frame
        );
        if (!uploadTexture(client, *bytes, "attachment_2d/" + id.ns + "/" + id.path, asset)) {
            throw std::runtime_error("attachment 2d texture upload failed");
        }
        return &asset;
    } catch (std::exception const& e) {
        logger().warn(
            "[attachment-2d-unavailable] id={} {}; no substitute icon (once per resource scope)",
            id.toString(),
            e.what()
        );
        asset.failed = true;
        return nullptr;
    }
}

GunVisual* ammoVisualFor(IClientInstance& client, pack::GunPackRegistry const& packs, pack::ResourceId const& id) {
    auto [it, inserted] = ammoCache.try_emplace(id);
    auto& asset = it->second;
    if (!inserted) return asset.failed || asset.noModel ? nullptr : &asset;
    try {
        auto loaded = pack::loadAmmoModelAssets(packs, id);
        std::string png;
        std::string textureName;
        std::optional<pack::ResourceId> pbrSourceId;
        if (loaded) {
            asset.model = std::move(loaded->model);
            asset.thirdPersonScale = loaded->thirdPersonScale;
            asset.groundScale = loaded->groundScale;
            asset.fixedScale = loaded->fixedScale;
            png = std::move(loaded->png);
            textureName = "ammo/" + loaded->textureId.ns + "/" + loaded->textureId.path;
            pbrSourceId = std::move(loaded->textureId);
        } else {
            auto icon = pack::itemIcon(packs, {pack::ItemKind::Ammo, id});
            if (!icon) {
                asset.noModel = true;
                return nullptr;
            }
            auto bytes = packs.readFile(*icon, pack::ResourceLookup::Direct);
            if (!bytes || bytes->empty() || bytes->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
                throw std::runtime_error("ammo icon PNG missing or invalid");
            }
            int w = 0, h = 0;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(reinterpret_cast<stbi_uc const*>(bytes->data()), static_cast<int>(bytes->size()),
                    &w, &h, nullptr, 4), stbi_image_free);
            if (!pixels) throw std::runtime_error("ammo icon PNG decode failed");
            asset.model = model::buildItemIconGeoModel({pixels.get(), static_cast<size_t>(w) * h * 4}, w, h);
            asset.is2dIcon = true;
            asset.thirdPersonScale = {0.55f, 0.55f, 0.55f};
            asset.groundScale = {0.5f, 0.5f, 0.5f};
            asset.fixedScale = {1.0f, 1.0f, 1.0f};
            png = std::move(*bytes);
            textureName = "ammo_2d/" + id.ns + "/" + id.path;
        }
        asset.rigid = model::compileRigidGunModel(asset.model);
        if (asset.rigid.groups.empty()) throw std::runtime_error("empty ammo mesh");
        model::evaluateBoneFrame(asset.model, asset.rigid, {},
            [](model::Bone const&, model::Bone const*) { return model::Visit::Draw; }, asset.frame);
        if (!uploadTexture(client, png, textureName, asset, std::move(pbrSourceId))) {
            throw std::runtime_error("ammo texture upload failed");
        }
        return &asset;
    } catch (std::exception const& e) {
        logger().warn("[ammo-unavailable] id={} {} (once per resource scope)", id.toString(), e.what());
        asset.failed = true;
        return nullptr;
    }
}

GunVisual* slotAdapterVisualFor(IClientInstance& client,pack::ResourceId const& id,bool trackFirstPerson=true) {
    auto [it,inserted]=adapterCache.try_emplace(id);
    auto& asset=it->second;
    if (trackFirstPerson) ++(inserted ? counters.cacheMisses : counters.cacheHits);
    if (!inserted) return asset.failed ? nullptr : &asset;
    try {
        auto loaded=pack::loadSlotAdapterAssets(TaczMod::getInstance().gunPacks(),id);
        asset.model=std::move(loaded.model);
        asset.mountOffset=loaded.mountOffset;
        asset.rigid=model::compileRigidGunModel(asset.model);
        model::evaluateBoneFrame(asset.model,asset.rigid,{},model::attachmentVisibility,asset.frame);
        asset.vertices=model::bake(asset.model,model::attachmentVisibility);
        if (asset.vertices.empty()) throw std::runtime_error("empty physical slot adapter mesh");
        if (!uploadTexture(client,loaded.png,"slot_adapter/"+loaded.textureId.ns+"/"+loaded.textureId.path,asset,loaded.textureId))
            throw std::runtime_error("slot adapter texture upload failed");
        return &asset;
    } catch (std::exception const& e) {
        logger().warn("[slot-adapter-unavailable] id={} {}; no substitute model/texture (once per resource scope)",id.toString(),e.what());
        asset.failed=true;
        return nullptr;
    }
}

struct ScopeFrame {
    bool merged=false;
    float aimProgress = 0.f;
    std::vector<model::scope::Window> ocularPolys;
    std::vector<model::scope::Window> ocularWindowPolys;
    std::vector<model::scope::Window> lensWindowPolys;
    std::vector<uint8_t> ocularIsScope;
    std::vector<uint8_t> d3dSlotStencilRef;
    std::vector<uint8_t> rtxMagnifiedOpen;
    bool rtxAnyMagnifiedOpen = false;
    model::scope::Window bodySubtractMask;
    model::scope::Window gunSubtractMask;
    glm::mat4 clipFromGun{1};
    glm::mat4 mount{1};
    model::scope::Stats stats;
    size_t uploads=0,groups=0,reused=0;
    std::array<double,6> ms{}; // bounds, clipping, upload, submit, Buffered end subset, group preparation
};
using ScopeClock=std::chrono::steady_clock;
double scopeElapsed(ScopeClock::time_point start) {
    return std::chrono::duration<double,std::milli>(ScopeClock::now()-start).count();
}
bool sameVertices(std::vector<model::Vertex> const& a,std::vector<model::Vertex> const& b) {
    if (a.size()!=b.size()) return false;
    for (size_t i=0;i<a.size();++i) if (a[i].pos!=b[i].pos || a[i].uv!=b[i].uv || a[i].normal!=b[i].normal) return false;
    return true;
}

void drawMuzzle(ItemInHandRenderer& renderer,BaseActorRenderContext& context,GunVisual& gun,anim::Snapshot const& pose,
    glm::mat4 const& base,glm::mat4 const& correction,ScopeFrame const* scope=nullptr) {
    auto& state=gun.muzzle;
    state.begin({pose.world,pose.shellEpoch,resourceSerial,pose.dimension});
    if (!anim::effectScopeCurrent(pose.world,pose.shellEpoch) || pose.puttingAway) { state.clear(); return; }
    auto request=anim::takeMuzzleRequest(pose.world,pose.shellEpoch);
    bool available=model::muzzle::available(gun.muzzleSettings,gun.muzzleBone);
    if (request) {
        state.trigger(*request,available && !model::muzzle::suppressedByAttachment(pose.muzzleFlashScale));
        if (!available && !gun.muzzleMissingLogged) {
            logger().info("[muzzle-unavailable] gun={} missing texture/locator or invalid scale; no substitute flash",pose.gun->toString());
            gun.muzzleMissingLogged=true;
        }
    }
    if (!state.expire(shellWallMillis()) || !available || model::muzzle::suppressedByAttachment(pose.muzzleFlashScale)) return;
    int bone=gun.muzzleBone;
    // Functional locator cubes are hidden by gunVisibility; only ancestors gate it.
    if (!gun.frame.parentVisible[bone]) return;
    auto& screen=context.mScreenContext;
    auto* asset=muzzleAssetFor(screen,context.mClientInstance,gun,*pose.gun);
    int lighting=resourceKey ? resourceKey->lighting : -1;
    bool rtxCutout=model::muzzle::usesRtxCutout(lighting);
    auto* background=rtxCutout ? gunMaterial(model::muzzle::RtxCutoutMaterialIndex,renderer,context.mClientInstance) : muzzleMaterial(false);
    auto* energy=rtxCutout ? background : muzzleMaterial(true);
    auto native=[](mce::MaterialPtr const* material) {
        auto* info=material ? material->mRenderMaterialInfoPtr.get() : nullptr;
        return info ? info->mPtr.get() : nullptr;
    };
    auto group=rtxCutout ? "MovingBlockActorRenderer::mBlockMaterials" : model::muzzle::MaterialGroupName;
    auto* light=context.mClientInstance.getLightTexture();
    if (muzzleResolutionDiagnostic.take(pose.world)) {
        for (int layer=0;layer<2;++layer) {
            auto* material=layer ? energy : background;
            auto* info=rtxCutout ? (material ? material->mRenderMaterialInfoPtr.get() : nullptr)
                : muzzleMaterials[layer]->mRenderMaterialInfoPtr.get();
            auto resolution=model::muzzle::materialResolution(info!=nullptr,info && info->mPtr);
            logger().info("[muzzle-resolution] world={} serial={} backend={} component={} group={} name={} status={}",
                pose.world,resourceSerial,lighting,
                layer ? "energy" : "background",group,rtxCutout ? "RenderlayerAlphatest" : model::muzzle::materialName(layer==1),
                model::muzzle::resolutionName(resolution));
        }
        logger().info("[muzzle-resolution] world={} serial={} backend={} component=light source=IClientInstance::getLightTexture status={}",
            pose.world,resourceSerial,resourceKey ? resourceKey->lighting : -1,light ? "resolved" : "missing");
    }
    if (!asset || !native(background) || !native(energy) || !light) {
        if (rtxCutout) {
            if (!gun.muzzleBackendWarning)
                logger().error("[muzzle-rtx-open] world={} materialIndex={} group={} name=RenderlayerAlphatest asset={} backgroundNative={} energyNative={} light={}; no RTX flash drawn, no fallback",
                    pose.world,model::muzzle::RtxCutoutMaterialIndex,group,
                    asset!=nullptr,native(background)!=nullptr,native(energy)!=nullptr,light!=nullptr);
        } else if (asset && !gun.muzzleBackendWarning) logger().error("[muzzle-backend-open] gun={} backend={} background={} energy={} light={} group={} names={}/{}; no cutout/opaque fallback",
            pose.gun->toString(),lighting,background!=nullptr,energy!=nullptr,light!=nullptr,
            model::muzzle::MaterialGroupName,model::muzzle::BackgroundMaterial,model::muzzle::EnergyMaterial);
        gun.muzzleBackendWarning=true; return;
    }
    auto now=shellWallMillis();
    if (!state.expire(now)) return; // first asset upload does not extend/restart 50 ms
    bool captured=state.capture(gun.modelView*gun.frame.world[bone]);
    auto const& shot=*state.shot;
    auto const& settings=*gun.muzzleSettings;
    if (captured && shot.diagnostic) {
        auto origin=glm::vec3((*state.captured)[3]);
        logger().info("[muzzle-capture] gun={} serial={} triggerMs={} captureMs={} locator=muzzle_flash viewOrigin=({:.6f},{:.6f},{:.6f}) configuredScale={} renderScale={} texture={}",
            pose.gun->toString(),shot.serial,shot.at,now,origin.x,origin.y,origin.z,settings.scale,
            model::muzzle::scale(settings.scale,now-shot.at),settings.texture->toString());
    }
    // SlotModel(true) supplies maximum sky AND block light in both Java layers.
    // These are draw constants, not a light actor or an environmental light source.
    BrightnessPair full; full.sky->mValue=15; full.block->mValue=15;
    auto* player=context.mClientInstance.getLocalPlayer();
    if (!player) return;
    auto const view=screen.camera.viewMatrixStack->top()._m.get();
    auto const projection=screen.camera.projectionMatrixStack->top()._m.get();
    for (int layer=0;layer<2;++layer) {
        glm::mat4 const worldM=base*correction*(*state.captured)
            *model::muzzle::layerTransform(settings.scale*pose.muzzleFlashScale,now-shot.at,shot.rotation,layer==1);
        mce::Mesh const* drawMesh=&*asset->mesh;
        uint drawCount=asset->vertexCount;
        if (lighting != 1 && scope && !scope->gunSubtractMask.empty()) {
            glm::mat4 const clipFromLocal=projection*view*worldM;
            if (!model::scope::disjoint(asset->vertices,clipFromLocal,scope->gunSubtractMask)) {
                auto cut=model::scope::subtract(asset->vertices,clipFromLocal,scope->gunSubtractMask);
                std::vector<model::Vertex> clipped;
                clipped.reserve(cut.untouched.size()+cut.clipped.size());
                clipped.insert(clipped.end(),cut.untouched.begin(),cut.untouched.end());
                clipped.insert(clipped.end(),cut.clipped.begin(),cut.clipped.end());
                if (clipped.empty()) continue;
                if (asset->windowMeshes.size()<2) asset->windowMeshes.resize(2);
                if (!asset->windowMeshes[layer]) asset->windowMeshes[layer]=std::make_unique<GunVisual::WindowMesh>();
                auto& entry=*asset->windowMeshes[layer];
                if (!sameVertices(entry.changingVertices,clipped) || !entry.changing.mesh) {
                    entry.changingVertices=std::move(clipped);
                    retireDynamicMesh(entry.changing);
                    entry.changing.mesh=std::make_unique<mce::Mesh>(uploadMesh(screen,entry.changingVertices,false,entry.changing.count,nullptr,nullptr,false));
                }
                if (!entry.changing.mesh || !entry.changing.mesh->isValid() || !entry.changing.count) continue;
                drawMesh=&*entry.changing.mesh;
                drawCount=entry.changing.count;
            }
        }
        // Normal/deferred retain energySwirl's fixed whole-tile offset. RTX uses
        // the same unshifted block-cutout constants as the live-tested cutout route.
        auto uv=model::muzzle::drawUvAnimation(lighting,layer==1);
        ActorShaderManager::setupShaderParameters(screen,player->getDimensionBlockSource(),full,
            glm::vec4{1,1,1,1},1.f,true,*light,Vec2{1,1},Vec4{uv[0],uv[1],uv[2],uv[3]});
        auto matrix=screen.camera.worldMatrixStack->push(false);
        matrix.stack->_isDirty=true;
        matrix.mat->_m=worldM;
        try {
            if (muzzleLayerDiagnostic.draws(layer==1)) {
                auto* material=layer==1 ? energy : background;
                auto const& texture=rtxCutout ? asset->cutoutTexture
                    : (layer==1 && !std::holds_alternative<std::monostate>(asset->energyTexture)) ? asset->energyTexture
                    : asset->texture;
                drawMesh->renderMesh(screen,*material,texture,0,drawCount,OffscreenCaptureDescription{},nullptr);
                if (rtxCutout && muzzleRtxDrawDiagnostic.take(pose.world))
                    logger().info("[muzzle-rtx-draw] world={} serial={} firstLayer={} materialIndex={} material={} texture=java-cutout-.1 uvAnim=({},{},{},{}) (shared by both layers; hard edges, no additive glow)",
                        pose.world,resourceSerial,layer ? "energy" : "background",
                        model::muzzle::RtxCutoutMaterialIndex,native(material)->mFullMaterialName.get(),
                        uv[0],uv[1],uv[2],uv[3]);
            }
        }
        catch (...) { pop(matrix); throw; }
        pop(matrix);
    }
}
std::unique_ptr<mce::Mesh> uploadWindowMesh(
    ScreenContext&               screen,
    std::span<model::Vertex const> vertices,
    bool                         twoSided,
    uint&                        uploadedCount,
    double*                      bufferedEndMs = nullptr
) {
    auto safeVertices = model::packedRepeatUVQuads(vertices);
    std::vector<model::Vertex> quads;
    quads.reserve(safeVertices.size() * (twoSided ? 2 : 1));
    auto nonDegenerateTri = [](model::Vertex const& a, model::Vertex const& b, model::Vertex const& c) {
        glm::vec3 const cr = glm::cross(b.pos - a.pos, c.pos - a.pos);
        return glm::dot(cr, cr) >= 1e-18f;
    };
    auto pushQuad = [&](model::Vertex const& a, model::Vertex const& b, model::Vertex const& c, model::Vertex const& d) {
        quads.push_back(a);
        quads.push_back(b);
        quads.push_back(c);
        quads.push_back(d);
    };
    auto flipNormal = [](model::Vertex v) {
        v.normal = -v.normal;
        return v;
    };
    for (size_t q = 0; q + 4 <= safeVertices.size(); q += 4) {
        auto const& v0      = safeVertices[q];
        auto const& v1      = safeVertices[q + 1];
        auto const& v2      = safeVertices[q + 2];
        auto const& v3      = safeVertices[q + 3];
        bool const  t012    = nonDegenerateTri(v0, v1, v2);
        bool const  t023    = glm::length(v3.pos - v2.pos) > 1e-6f && nonDegenerateTri(v0, v2, v3);
        if (t012 && t023) {
            pushQuad(v0, v1, v2, v3);
            if (twoSided) pushQuad(flipNormal(v3), flipNormal(v2), flipNormal(v1), flipNormal(v0));
        } else if (t012) {
            pushQuad(v0, v1, v2, v2);
            if (twoSided) pushQuad(flipNormal(v0), flipNormal(v2), flipNormal(v1), flipNormal(v1));
        } else if (t023) {
            pushQuad(v0, v2, v3, v3);
            if (twoSided) pushQuad(flipNormal(v0), flipNormal(v3), flipNormal(v2), flipNormal(v2));
        }
    }
    uploadedCount = static_cast<uint>(quads.size());
    if (quads.empty()) return nullptr;
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(quads.size()), false);
    batch.color(1.f, 1.f, 1.f, 1.f);
    for (auto const& v : quads) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    auto uploadStart = ScopeClock::now();
    auto out         = std::make_unique<mce::Mesh>(
        batch.end(Tessellator::UploadMode::Buffered, "tacz scope window", SupplementaryFieldAutoGenerationMode{})
    );
    if (bufferedEndMs) *bufferedEndMs += scopeElapsed(uploadStart);
    return out;
}

size_t drawWindowGroupMode(ScreenContext& screen,GunVisual& asset,size_t index,glm::mat4 const& clip,
    model::scope::Window const& mask,bool twoSided,bool keepInside,mce::MaterialPtr const& material,TextureVariant const& texture,ScopeFrame& frame) {
    auto const& group=asset.rigid.groups[index];
    auto const& drawFrame = asset.scopeDrawFrame();
    if (!model::drawableRigidBone(drawFrame,group.bone)) return 0;
    if (keepInside && mask.empty()) return 0;
    ++frame.groups;
    auto prepareStart=ScopeClock::now();
    // Repeat UVs are split before clipping, while they still have parser rectangular topology.
    if (asset.windowSource.size()!=asset.rigid.groups.size()) {
        asset.windowSource.clear(); asset.windowSource.reserve(asset.rigid.groups.size());
        for (auto const& g:asset.rigid.groups) asset.windowSource.push_back(model::packedRepeatUVQuads(g.vertices));
    }
    auto localClip=clip*drawFrame.world[group.bone];
    frame.ms[5]+=scopeElapsed(prepareStart);
    model::scope::Cut cut;
    auto boundsStart=ScopeClock::now();
    bool distant=model::scope::disjoint(asset.windowSource[index],localClip,mask);
    frame.ms[0]+=scopeElapsed(boundsStart);
    size_t const variant = twoSided ? 1 : 0;
    bool const   hasStatic = variant < asset.rigidMeshes.size() && index < asset.rigidMeshes[variant].size()
                        && asset.rigidMeshes[variant][index] && asset.rigidMeshes[variant][index]->mesh
                        && asset.rigidMeshes[variant][index]->mesh->isValid();
    if (!keepInside && (mask.empty() || distant) && hasStatic) {
        ++frame.reused;
        if (index < asset.windowMeshes.size() && asset.windowMeshes[index]) {
            retireDynamicMesh(asset.windowMeshes[index]->outside);
            retireDynamicMesh(asset.windowMeshes[index]->changing);
            asset.windowMeshes[index]->outsideVertices.clear();
            asset.windowMeshes[index]->changingVertices.clear();
        }
        auto submitStart = ScopeClock::now();
        bool const drawn = drawRigidGroup(screen, drawFrame, group.bone, *asset.rigidMeshes[variant][index], material, texture, &asset, twoSided, false);
        frame.ms[3] += scopeElapsed(submitStart);
        if (drawn) {
            ++counters.draws;
            return 1;
        }
        return 0;
    }
    if (distant) {
        if (!keepInside) {
            cut.untouched=asset.windowSource[index];
            cut.stats.triangles=cut.stats.output=cut.untouched.size()/2;
        } else {
            cut.stats.triangles=asset.windowSource[index].size()/2;
        }
    } else {
        auto clipStart=ScopeClock::now();
        cut=keepInside
            ? model::scope::clipInside(asset.windowSource[index],localClip,mask)
            : model::scope::subtract(asset.windowSource[index],localClip,mask);
        frame.ms[1]+=scopeElapsed(clipStart);
    }
    frame.stats.triangles+=cut.stats.triangles; frame.stats.intersecting+=cut.stats.intersecting;
    frame.stats.output+=cut.stats.output;
    if (asset.windowMeshes.size()!=asset.rigid.groups.size()) asset.windowMeshes.resize(asset.rigid.groups.size());
    auto& entry=asset.windowMeshes[index];
    if (!entry) entry=std::make_unique<GunVisual::WindowMesh>();
    bool const useDynamicPbr = (resourceKey && resourceKey->lighting == 2 && (asset.pbrMersData || asset.pbrNormalData));
    auto update=[&](GunVisual::DynamicGroupMesh& mesh,std::vector<model::Vertex>& old,std::vector<model::Vertex> const& vertices) {
        if (entry->twoSided==twoSided && sameVertices(old,vertices) && (vertices.empty() || mesh.mesh)) { ++frame.reused; return; }
        old=vertices;
        retireDynamicMesh(mesh);
        if (vertices.empty()) return;
        mesh.origin=model::localMeshOrigin(vertices);
        auto local=vertices; for (auto& v:local) v.pos-=mesh.origin;
        auto uploadStart=ScopeClock::now();
        mesh.mesh=uploadWindowMesh(screen,local,twoSided,mesh.count,&frame.ms[4]);
        if (useDynamicPbr && !local.empty()) {
            auto box = std::make_unique<pbr::SkinnedMeshBox>();
            if (box->build(screen, local, twoSided, "tacz scope window pbr")) {
                mesh.pbrMesh = std::move(box);
            }
        }
        if (mesh.mesh) ++frame.uploads;
        frame.ms[2]+=scopeElapsed(uploadStart);
    };
    update(entry->outside,entry->outsideVertices,cut.untouched);
    update(entry->changing,entry->changingVertices,cut.clipped);
    entry->twoSided=twoSided;
    size_t calls=0;
    for (auto const* mesh:{&entry->outside,&entry->changing}) {
        if (!mesh->count) continue;
        if (!mesh->mesh || !mesh->mesh->isValid()) throw std::runtime_error("scope CPU window mesh invalid");
        auto matrix=screen.camera.worldMatrixStack->push(false); matrix.stack->_isDirty=true;
        matrix.mat->_m=matrix.mat->_m.get()*model::localMeshMatrix(drawFrame.world[group.bone],mesh->origin);
        try {
            auto submitStart=ScopeClock::now();
            bool pbrDrawn = false;
            if (useDynamicPbr && mesh->pbrMesh && mesh->pbrMesh->isValid()) {
                pbrDrawn = pbr::draw(
                    screen,
                    *mesh->pbrMesh,
                    texture,
                    asset.pbrMersData,
                    asset.pbrNormalData,
                    false,
                    nullptr,
                    true
                );
            }
            if (!pbrDrawn) {
                mesh->mesh->renderMesh(screen,material,texture,0,mesh->count,OffscreenCaptureDescription{},nullptr);
            }
            frame.ms[3]+=scopeElapsed(submitStart); ++calls; ++counters.draws;
        }
        catch (...) { pop(matrix); throw; }
        pop(matrix);
    }
    return calls;
}
struct WindowDraw { model::scope::Range range; bool immutable=false; };
void appendWindowGroup(GunVisual& asset,size_t index,glm::mat4 const& clip,
    model::scope::Window const& window,ScopeFrame& frame,model::scope::Batch& batch,std::vector<WindowDraw>& draws) {
    auto const& group=asset.rigid.groups[index];
    auto const& drawFrame = asset.scopeDrawFrame();
    if (!model::drawableRigidBone(drawFrame,group.bone)) return;
    ++frame.groups;
    auto prepareStart=ScopeClock::now();
    if (asset.windowSource.size()!=asset.rigid.groups.size()) {
        asset.windowSource.clear(); asset.windowSource.reserve(asset.rigid.groups.size());
        for (auto const& g:asset.rigid.groups) asset.windowSource.push_back(model::packedRepeatUVQuads(g.vertices));
    }
    if (!asset.windowBatch) asset.windowBatch=std::make_unique<GunVisual::WindowBatch>();
    auto& entry=*asset.windowBatch;
    if (entry.staticRanges.empty()) {
        for (size_t i=0;i<asset.windowSource.size();++i) {
            auto const& source=asset.windowSource[i];
            model::scope::Range range{i,entry.staticBatch.vertices.size(),source.size(),model::localMeshOrigin(source)};
            entry.staticRanges.push_back(range);
            entry.staticBatch.append(i,source,range.origin);
        }
    }
    auto localClip=clip*drawFrame.world[group.bone];
    frame.ms[5]+=scopeElapsed(prepareStart);
    model::scope::Cut cut;
    auto boundsStart=ScopeClock::now();
    bool distant=model::scope::disjoint(asset.windowSource[index],localClip,window);
    frame.ms[0]+=scopeElapsed(boundsStart);
    if (distant) {
        auto triangles=asset.windowSource[index].size()/2;
        frame.stats.triangles+=triangles; frame.stats.output+=triangles;
        if (entry.staticRanges[index].count) draws.push_back({entry.staticRanges[index],true});
        ++frame.reused;
        return;
    } else {
        auto clipStart=ScopeClock::now();
        cut=model::scope::subtract(asset.windowSource[index],localClip,window);
        frame.ms[1]+=scopeElapsed(clipStart);
    }
    frame.stats.triangles+=cut.stats.triangles; frame.stats.intersecting+=cut.stats.intersecting;
    frame.stats.output+=cut.stats.output;
    // Preserve precisely the old per-piece local frame. Animated bone matrices
    // remain draw constants, never baked into half-precision vertex positions.
    prepareStart=ScopeClock::now();
    for (auto const* piece:{&cut.untouched,&cut.clipped}) {
        if (piece->empty()) continue;
        auto first=batch.vertices.size(); auto origin=model::localMeshOrigin(*piece);
        batch.append(index,*piece,origin);
        // Combine the old outside/changing calls only when their local frames match.
        if (!draws.empty() && !draws.back().immutable && draws.back().range.group==index
            && draws.back().range.origin==origin && draws.back().range.first+draws.back().range.count==first)
            draws.back().range.count+=piece->size();
        else draws.push_back({{index,first,piece->size(),origin},false});
    }
    frame.ms[5]+=scopeElapsed(prepareStart);
}
size_t drawWindowBatch(ScreenContext& screen,GunVisual& asset,model::scope::Batch batch,std::vector<WindowDraw> const& draws,bool twoSided,
    mce::MaterialPtr const& material,TextureVariant const& texture,ScopeFrame& frame) {
    if (!asset.windowBatch) asset.windowBatch=std::make_unique<GunVisual::WindowBatch>();
    auto& entry=*asset.windowBatch;
    if (!entry.staticReady || entry.twoSided!=twoSided) {
        entry.staticGpu.mesh.reset(); entry.staticGpu.count=0;
        if (!entry.staticBatch.vertices.empty()) {
            auto start=ScopeClock::now();
            entry.staticGpu.mesh.emplace(uploadMesh(screen,entry.staticBatch.vertices,twoSided,entry.staticGpu.count,nullptr,&frame.ms[4]));
            frame.ms[2]+=scopeElapsed(start); ++frame.uploads;
        }
        entry.staticReady=true;
    }
    if (entry.twoSided==twoSided && model::scope::reusable(entry.previous,batch)
        && (batch.vertices.empty() || entry.gpu.mesh)) ++frame.reused;
    else {
        retireDynamicMesh(entry.gpu);
        if (!batch.vertices.empty()) {
            auto start=ScopeClock::now();
            entry.gpu.mesh=std::make_unique<mce::Mesh>(uploadMesh(screen,batch.vertices,twoSided,entry.gpu.count,nullptr,&frame.ms[4]));
            frame.ms[2]+=scopeElapsed(start); ++frame.uploads;
        }
        entry.previous=std::move(batch); entry.twoSided=twoSided;
    }
    size_t calls=0;
    uint sides=twoSided ? 2 : 1;
    for (auto const& draw:draws) {
        auto const& range=draw.range;
        mce::Mesh const* gpuMesh = draw.immutable ? (entry.staticGpu.mesh ? &*entry.staticGpu.mesh : nullptr) : entry.gpu.mesh.get();
        if (!gpuMesh || !gpuMesh->isValid()) throw std::runtime_error("scope CPU window batch invalid");
        if (range.first && !entry.loggedRange) {
            auto const& data=gpuMesh->mMeshData.get();
            auto nativeCount=gpuMesh->mVertexCount.get();
            logger().warn("[scope-range] EXPERIMENTAL firstVertex={} vertexCount={} sides={} passedStart={} passedCount={} nativeMode={} nativeVertexCount={} CPUpositions={} CPUindices={} (CPU metadata only; does not prove GPU range units; /taczscope perf 0 restores safe submissions)",
                range.first,range.count,sides,range.first*sides,range.count*sides,
                static_cast<int>(gpuMesh->mPrimitiveMode),nativeCount.value_or(0),data.mPositions->size(),data.mIndices->size());
            entry.loggedRange=true;
        }
        auto const& group=asset.rigid.groups[range.group];
        auto matrix=screen.camera.worldMatrixStack->push(false); matrix.stack->_isDirty=true;
        matrix.mat->_m=matrix.mat->_m.get()*model::localMeshMatrix(asset.scopeDrawFrame().world[group.bone],range.origin);
        try {
            auto start=ScopeClock::now();
            // Deliberately retained only for opt-in diagnosis of the failed
            // 0.4.87 experiment. These are vertex offsets, not verified engine
            // index offsets. Do not infer a 6/4 fix from the QuadList enum.
            gpuMesh->renderMesh(screen,material,texture,static_cast<uint>(range.first)*sides,
                static_cast<uint>(range.count)*sides,OffscreenCaptureDescription{},nullptr);
            frame.ms[3]+=scopeElapsed(start); ++calls; ++counters.draws;
        } catch (...) { pop(matrix); throw; }
        pop(matrix);
    }
    return calls;
}
bool windowNearScreenCenter(model::scope::Window const& w) {
    if (w.empty()) return false;
    double minX = std::numeric_limits<double>::max(), maxX = -std::numeric_limits<double>::max();
    double minY = std::numeric_limits<double>::max(), maxY = -std::numeric_limits<double>::max();
    bool   any  = false;
    for (auto const& poly : w) {
        for (auto const& p : poly) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
            any  = true;
        }
    }
    return any && minX <= 0.35 && maxX >= -0.35 && minY <= 0.35 && maxY >= -0.35;
}

double projectedQuadsArea(std::span<model::Vertex const> verts, glm::mat4 const& clipFromLocal) {
    auto   polys = model::scope::projectQuads(verts, clipFromLocal);
    double total = 0.0;
    for (auto const& poly : polys) {
        if (poly.size() < 3) continue;
        double a = 0.0;
        for (size_t i = 0; i < poly.size(); ++i) {
            auto const& p0 = poly[i];
            auto const& p1 = poly[(i + 1) % poly.size()];
            a += p0.x * p1.y - p0.y * p1.x;
        }
        total += std::abs(a) * 0.5;
    }
    return total;
}

model::scope::Window inflateWindow(model::scope::Window const& w, double scale) {
    model::scope::Window out;
    out.reserve(w.size());
    for (auto const& poly : w) {
        if (poly.size() < 3) continue;
        glm::dvec2 centroid{0.0, 0.0};
        for (auto const& p : poly) centroid += p;
        centroid /= static_cast<double>(poly.size());
        model::scope::Polygon expanded;
        expanded.reserve(poly.size());
        for (auto const& p : poly) expanded.push_back(centroid + (p - centroid) * scale);
        out.push_back(std::move(expanded));
    }
    return out;
}

model::scope::Cut subtractInFrontOfNear(
    std::span<model::Vertex const> quads, glm::mat4 const& m, model::scope::Window const& window
) {
    std::vector<model::Vertex> frontQuads;
    std::vector<model::Vertex> behindQuads;
    glm::dmat4 const           dm(m);
    for (size_t q = 0; q + 4 <= quads.size(); q += 4) {
        bool anyInFront = false;
        for (size_t k = 0; k < 4; ++k) {
            auto const c = dm * glm::dvec4(quads[q + k].pos, 1.0);
            if (c.w > 1e-4 && c.z >= 0.0) {
                anyInFront = true;
                break;
            }
        }
        auto& dst = anyInFront ? frontQuads : behindQuads;
        dst.insert(
            dst.end(), quads.begin() + static_cast<ptrdiff_t>(q), quads.begin() + static_cast<ptrdiff_t>(q + 4)
        );
    }
    if (frontQuads.empty()) {
        model::scope::Cut out;
        out.untouched = std::move(behindQuads);
        return out;
    }
    auto cut = model::scope::subtract(frontQuads, m, window);
    cut.untouched.insert(cut.untouched.end(), behindQuads.begin(), behindQuads.end());
    return cut;
}

GunVisual::DynamicGroupMesh uploadStaticDynamicMesh(
    ScreenContext& screen, std::span<model::Vertex const> verts, bool twoSided
) {
    GunVisual::DynamicGroupMesh out;
    if (verts.empty()) return out;
    out.origin = model::localMeshOrigin(verts);
    std::vector<model::Vertex> local(verts.begin(), verts.end());
    if (out.origin != glm::vec3(0.f)) {
        for (auto& v : local) v.pos -= out.origin;
    }
    out.mesh = uploadWindowMesh(screen, local, twoSided, out.count, nullptr);
    return out;
}

bool drawDynamicRigidGroup(
    ScreenContext&                      screen,
    model::BoneFrame const&             frame,
    int                                 bone,
    GunVisual::DynamicGroupMesh const&  mesh,
    mce::MaterialPtr const&             material,
    TextureVariant const&               texture
) {
    if (!model::drawableRigidBone(frame, bone)) return false;
    if (!mesh.mesh || !mesh.mesh->isValid() || mesh.count == 0) return false;
    auto matrix            = screen.camera.worldMatrixStack->push(false);
    matrix.stack->_isDirty = true;
    matrix.mat->_m         = matrix.mat->_m.get() * model::localMeshMatrix(frame.world[bone], mesh.origin);
    try {
        mesh.mesh->renderMesh(screen, material, texture, 0, mesh.count, OffscreenCaptureDescription{}, nullptr);
    } catch (...) {
        pop(matrix);
        throw;
    }
    pop(matrix);
    return true;
}

void ensureRtxScopeStaticCache(ScreenContext& screen, GunVisual& asset, bool twoSided) {
    auto& rtxCache = asset.rtxScopeCache[twoSided ? 1 : 0];
    if (rtxCache.ready) return;
    rtxCache.ready    = true;
    size_t const n    = asset.rigid.groups.size();
    rtxCache.adsCutBodyMeshes.resize(n);
    rtxCache.bodyModified.assign(n, 0);
    rtxCache.adsClippedDivMeshes.resize(n);
    rtxCache.divClippedValid.assign(n, 0);

    // opticFrame hides scope_view* via acogVisibility, so evaluate rest pose with full visibility to locate view bones.
    model::BoneFrame fullRest;
    model::evaluateBoneFrame(
        asset.model, asset.rigid, {}, [](auto const&, auto const*) { return model::Visit::Draw; }, fullRest
    );
    auto const& drawFrame = asset.scopeDrawFrame();

    for (size_t s = 0; s < asset.oculars.size(); ++s) {
        bool const isScopeOcular = asset.isScope && (!asset.isSight || asset.oculars[s].isScopeOcular);
        if (!isScopeOcular) continue;
        int const viewBone = model::scope::scopeViewBoneForIndex(asset.model, asset.oculars[s].order);
        if (viewBone < 0 || static_cast<size_t>(viewBone) >= fullRest.world.size()) continue;
        glm::mat4 const eyeFromScope = glm::inverse(fullRest.world[viewBone]);

        double avgZ     = 0.0;
        size_t vCount   = 0;
        for (auto const& group : asset.rigid.groups) {
            if (model::scope::part(asset.model, group.bone) != model::scope::Part::Ocular) continue;
            auto slotOpt = model::scope::ocularSlot(asset.model, asset.oculars, group.bone);
            if (!slotOpt || static_cast<size_t>(*slotOpt) != s) continue;
            glm::mat4 const m = eyeFromScope * drawFrame.world[group.bone];
            for (auto const& v : group.vertices) {
                avgZ += (m * glm::vec4(v.pos, 1.f)).z;
                ++vCount;
            }
        }
        if (vCount == 0) continue;
        avgZ /= static_cast<double>(vCount);
        if (std::abs(avgZ) < 1e-4) continue;

        glm::mat4 orientedEye = eyeFromScope;
        if (avgZ > 0.0) {
            orientedEye = glm::scale(glm::mat4(1.f), glm::vec3(1.f, 1.f, -1.f)) * eyeFromScope;
        }
        float const     nearPlane     = std::clamp(static_cast<float>(std::abs(avgZ)) * 0.1f, 0.002f, 0.05f);
        glm::mat4 const adsProj       = glm::perspectiveRH_ZO(glm::radians(120.f), 1.f, nearPlane, 500.f);
        glm::mat4 const clipFromScope = adsProj * orientedEye;

        model::scope::Window clipPolys;
        for (auto const& group : asset.rigid.groups) {
            if (model::scope::part(asset.model, group.bone) != model::scope::Part::Ocular) continue;
            auto slotOpt = model::scope::ocularSlot(asset.model, asset.oculars, group.bone);
            if (!slotOpt || static_cast<size_t>(*slotOpt) != s) continue;
            auto contour = model::scope::projectQuads(group.vertices, clipFromScope * drawFrame.world[group.bone]);
            clipPolys.insert(clipPolys.end(), contour.begin(), contour.end());
        }
        if (clipPolys.empty()) continue;

        auto subtractPolys = inflateWindow(clipPolys, 1.04);
        rtxCache.magnifiedSlots.push_back(
            GunVisual::RtxScopeStaticCache::MagnifiedSlotClip{
                s, asset.oculars[s].order, clipFromScope, std::move(subtractPolys), std::move(clipPolys)
            }
        );
    }

    if (rtxCache.magnifiedSlots.empty()) return;

    for (size_t i = 0; i < n; ++i) {
        auto const partKind = model::scope::part(asset.model, asset.rigid.groups[i].bone);
        if (partKind == model::scope::Part::Body) {
            std::vector<model::Vertex> current  = model::packedRepeatUVQuads(asset.rigid.groups[i].vertices);
            bool                       modified = false;
            for (auto const& slotClip : rtxCache.magnifiedSlots) {
                if (current.empty()) break;
                glm::mat4 const localClip = slotClip.clipFromScope * drawFrame.world[asset.rigid.groups[i].bone];
                if (model::scope::disjoint(current, localClip, slotClip.subtractPolys)) continue;
                auto cut = subtractInFrontOfNear(current, localClip, slotClip.subtractPolys);
                if (cut.stats.intersecting > 0) {
                    modified = true;
                    std::vector<model::Vertex> next;
                    next.reserve(cut.untouched.size() + cut.clipped.size());
                    next.insert(next.end(), cut.untouched.begin(), cut.untouched.end());
                    next.insert(next.end(), cut.clipped.begin(), cut.clipped.end());
                    current = std::move(next);
                }
            }
            if (modified) {
                rtxCache.bodyModified[i]     = 1;
                rtxCache.adsCutBodyMeshes[i] = uploadStaticDynamicMesh(screen, current, twoSided);
            }
        } else if (partKind == model::scope::Part::Division) {
            auto         divSlot = model::scope::divisionSlot(asset.model, asset.rigid.groups[i].bone);
            size_t const idx =
                (divSlot && static_cast<size_t>(*divSlot) < asset.oculars.size()) ? static_cast<size_t>(*divSlot) : 0;
            GunVisual::RtxScopeStaticCache::MagnifiedSlotClip const* matched = nullptr;
            for (auto const& sc : rtxCache.magnifiedSlots) {
                if (sc.slot == idx) {
                    matched = &sc;
                    break;
                }
            }
            if (!matched) continue;
            auto const src = model::packedRepeatUVQuads(asset.rigid.groups[i].vertices);
            auto const cut =
                model::scope::clipInside(src, matched->clipFromScope * drawFrame.world[asset.rigid.groups[i].bone], matched->clipPolys);
            rtxCache.divClippedValid[i] = 1;
            if (!cut.clipped.empty()) {
                rtxCache.adsClippedDivMeshes[i] = uploadStaticDynamicMesh(screen, cut.clipped, twoSided);
            }
        }
    }
}

void ensureRtxGunAdsCutCache(
    ScreenContext&                         screen,
    GunVisual&                             gun,
    GunVisual const&                       scopeAsset,
    pack::ResourceId const&                scopeId,
    std::optional<std::array<float, 3>> const& mountOffset,
    bool                                   twoSided
) {
    auto&       gunCut     = gun.rtxGunAdsCut[twoSided ? 1 : 0];
    auto const& scopeCache = scopeAsset.rtxScopeCache[twoSided ? 1 : 0];
    if (gunCut.ready && gunCut.scopeId == scopeId && gunCut.mountOffset == mountOffset) return;

    for (auto& m : gunCut.cutMeshes) retireDynamicMesh(m);
    gunCut.cutMeshes.clear();
    gunCut.modified.clear();
    gunCut.scopeId     = scopeId;
    gunCut.mountOffset = mountOffset;
    gunCut.ready       = true;

    if (!scopeCache.ready || scopeCache.magnifiedSlots.empty()) return;
    int const scopeLoc = gun.model.find("scope_pos");
    if (scopeLoc < 0) return;

    model::BoneFrame gunRest;
    model::evaluateBoneFrame(
        gun.model, gun.rigid, {}, [](auto const&, auto const*) { return model::Visit::Draw; }, gunRest
    );
    if (static_cast<size_t>(scopeLoc) >= gunRest.world.size()) return;

    glm::mat4 const invMount = glm::inverse(model::attachmentPlacement(gunRest.world[scopeLoc], mountOffset));
    size_t const    n        = gun.rigid.groups.size();
    gunCut.cutMeshes.resize(n);
    gunCut.modified.assign(n, 0);

    for (size_t i = 0; i < n; ++i) {
        std::vector<model::Vertex> current  = model::packedRepeatUVQuads(gun.rigid.groups[i].vertices);
        bool                       modified = false;
        for (auto const& slotClip : scopeCache.magnifiedSlots) {
            if (current.empty()) break;
            glm::mat4 const localClip = slotClip.clipFromScope * invMount * gunRest.world[gun.rigid.groups[i].bone];
            if (model::scope::disjoint(current, localClip, slotClip.subtractPolys)) continue;
            auto cut = subtractInFrontOfNear(current, localClip, slotClip.subtractPolys);
            if (cut.stats.intersecting > 0) {
                modified = true;
                std::vector<model::Vertex> next;
                next.reserve(cut.untouched.size() + cut.clipped.size());
                next.insert(next.end(), cut.untouched.begin(), cut.untouched.end());
                next.insert(next.end(), cut.clipped.begin(), cut.clipped.end());
                current = std::move(next);
            }
        }
        if (modified) {
            gunCut.modified[i] = 1;
            gunCut.cutMeshes[i] = uploadStaticDynamicMesh(screen, current, twoSided);
        }
    }
}

model::scope::Polygon projectRingAperturePolygon(std::span<glm::vec3 const> pts, glm::mat4 const& clipMat) {
    model::scope::Polygon poly;
    if (pts.size() < 3) return poly;
    poly.reserve(pts.size());
    glm::dmat4 const m(clipMat);
    for (auto const& p : pts) {
        glm::dvec4 const c = m * glm::dvec4(p, 1.0);
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.w) || c.w <= 1e-5) {
            return {};
        }
        poly.emplace_back(c.x / c.w, c.y / c.w);
    }
    double area2 = 0.0;
    for (size_t i = 0; i < poly.size(); ++i) {
        auto const& a = poly[i];
        auto const& b = poly[(i + 1) % poly.size()];
        area2 += a.x * b.y - a.y * b.x;
    }
    if (!std::isfinite(area2) || std::abs(area2) < 1e-10) return {};
    if (area2 < 0.0) std::reverse(poly.begin(), poly.end());
    return poly;
}

ScopeFrame scopeFrame(ScreenContext& screen,GunVisual const& gun,GunVisual const& asset,glm::mat4 const& selectedBase,
    float progress,std::optional<std::array<float, 3>> const& mountOffset) {
    ScopeFrame out;
    out.merged=scopePerformance.mergedRanges();
    out.aimProgress = progress;
    auto viewBase=screen.camera.viewMatrixStack->top()._m.get()*selectedBase;
    auto projection=screen.camera.projectionMatrixStack->top()._m.get();
    out.clipFromGun=projection*viewBase*gun.transform;
    int locator=gun.model.find("scope_pos");
    out.mount=model::attachmentPlacement(gun.frame.world[locator],mountOffset);
    auto clip=out.clipFromGun*out.mount;
    size_t const ocularCount = asset.oculars.size();
    out.ocularPolys.resize(ocularCount);
    out.ocularWindowPolys.resize(ocularCount);
    out.lensWindowPolys.resize(ocularCount);
    out.ocularIsScope.resize(ocularCount, 0);
    out.rtxMagnifiedOpen.resize(ocularCount, 0);
    auto const& scopeDraw = asset.scopeDrawFrame();
    for (auto const& group:asset.rigid.groups) if (model::scope::part(asset.model,group.bone)==model::scope::Part::Ocular) {
        auto slotOpt = model::scope::ocularSlot(asset.model, asset.oculars, group.bone);
        if (!slotOpt || static_cast<size_t>(*slotOpt) >= ocularCount) continue;
        auto contour=model::scope::projectQuads(group.vertices,clip*scopeDraw.world[group.bone]);
        auto& dst = out.ocularPolys[static_cast<size_t>(*slotOpt)];
        dst.insert(dst.end(),contour.begin(),contour.end());
    }
    bool hasCorrection = std::abs(glm::determinant(viewBase))>1e-10f && std::abs(glm::determinant(gun.modelView))>1e-10f;
    glm::mat4 viewProjection{1};
    if (hasCorrection) {
        auto correction=gun.transform*glm::inverse(gun.modelView); // includes frozen model's captured correction
        viewProjection=projection*viewBase*correction*glm::inverse(viewBase);
    }
    for (size_t s = 0; s < ocularCount; ++s) {
        bool const isScopeOcular = asset.isScope && (!asset.isSight || asset.oculars[s].isScopeOcular);
        out.ocularIsScope[s] = isScopeOcular ? 1 : 0;
        if (isScopeOcular) {
            if (hasCorrection) {
                auto origin=viewBase*gun.modelView*out.mount*scopeDraw.world[asset.oculars[s].bone]*glm::vec4(0,0,0,1);
                out.ocularWindowPolys[s] = model::scope::intersect(out.ocularPolys[s],
                    model::scope::eyeBox(glm::vec3(origin), viewProjection, progress));
                out.lensWindowPolys[s] = out.ocularWindowPolys[s];
                if (s < asset.ringAperturePolys.size() && !asset.ringAperturePolys[s].empty()) {
                    auto ringAp = projectRingAperturePolygon(asset.ringAperturePolys[s], clip);
                    if (ringAp.size() >= 3) {
                        out.lensWindowPolys[s] = model::scope::intersect(out.ocularWindowPolys[s], ringAp);
                    }
                }
            }
            if (progress >= 0.65f && windowNearScreenCenter(out.ocularWindowPolys[s])) {
                out.rtxMagnifiedOpen[s] = 1;
                out.rtxAnyMagnifiedOpen = true;
            }
            out.bodySubtractMask.insert(out.bodySubtractMask.end(), out.ocularPolys[s].begin(), out.ocularPolys[s].end());
            out.gunSubtractMask.insert(out.gunSubtractMask.end(), out.ocularWindowPolys[s].begin(), out.ocularWindowPolys[s].end());
        } else {
            // Holographic / reflex sights clip their division reticles against the lens polygon directly with no eye-box tunnel.
            out.ocularWindowPolys[s] = out.ocularPolys[s];
            out.lensWindowPolys[s] = out.ocularPolys[s];
        }
    }
    return out;
}
std::vector<model::Vertex> filterNonDegenerateQuads(std::span<model::Vertex const> quads) {
    auto nonDegenerateTri = [](model::Vertex const& a, model::Vertex const& b, model::Vertex const& c) {
        glm::vec3 const cr = glm::cross(b.pos - a.pos, c.pos - a.pos);
        return glm::dot(cr, cr) >= 1e-18f;
    };
    std::vector<model::Vertex> filtered;
    filtered.reserve(quads.size());
    for (size_t q = 0; q + 4 <= quads.size(); q += 4) {
        auto const& v0   = quads[q];
        auto const& v1   = quads[q + 1];
        auto const& v2   = quads[q + 2];
        auto const& v3   = quads[q + 3];
        bool const  t012 = nonDegenerateTri(v0, v1, v2);
        bool const  t023 = glm::length(v3.pos - v2.pos) > 1e-6f && nonDegenerateTri(v0, v2, v3);
        if (t012 && t023) {
            filtered.push_back(v0);
            filtered.push_back(v1);
            filtered.push_back(v2);
            filtered.push_back(v3);
        } else if (t012) {
            filtered.push_back(v0);
            filtered.push_back(v1);
            filtered.push_back(v2);
            filtered.push_back(v2);
        } else if (t023) {
            filtered.push_back(v0);
            filtered.push_back(v2);
            filtered.push_back(v3);
            filtered.push_back(v3);
        }
    }
    return filtered;
}

std::unique_ptr<mce::Mesh> uploadScopeLensMesh(
    ScreenContext&                 screen,
    std::span<model::Vertex const> quads,
    int                            lighting,
    uint&                          uploadedCount
) {
    auto filtered = filterNonDegenerateQuads(quads);
    uploadedCount = static_cast<uint>(filtered.size());
    if (filtered.empty()) return nullptr;
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(filtered.size()), false);
    batch.color(1.f, 1.f, 1.f, 1.f);
    for (auto const& v : filtered) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    // Never pass UVBias (bit 2) unless rendering with moving_block_blend; Entity/overlay shaders do
    // not decode UVBias, which otherwise shifts quad-min UVs by +0.5 and halves quad-max UVs.
    auto const fields = (lighting != 0) ? SupplementaryFieldAutoGenerationMode::NormalsAndTangents
                                        : SupplementaryFieldAutoGenerationMode::None;
    return std::make_unique<mce::Mesh>(batch.end(Tessellator::UploadMode::Buffered, "tacz scope lens", fields));
}

std::string formatSamplerSlot0Hex(mce::RenderMaterial const& rm) {
    static_assert(sizeof(rm.samplerStateDescriptions) == 96);
    std::array<uint8_t, 12> bytes{};
    std::memcpy(bytes.data(), &rm.samplerStateDescriptions.get(), bytes.size());
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) out += fmt::format("{:02x}", b);
    return out;
}

std::optional<mce::MaterialPtr> resolveLensGroupMaterial(char const* name) {
    mce::MaterialPtr sw(mce::RenderMaterialGroup::switchable(), HashedString{name});
    if (isMaterialResolved(sw)) return sw;
    mce::MaterialPtr common(mce::RenderMaterialGroup::common(), HashedString{name});
    if (isMaterialResolved(common)) return common;
    return std::nullopt;
}

mce::MaterialPtr const* scopeLensMaterial(ScopeLensPipelineMode mode) {
    if (mode != ScopeLensPipelineMode::NormalMult) return nullptr;
    int const lighting = resourceKey ? resourceKey->lighting : 0;
    if (scopeLensMatCache.built && scopeLensMatCache.lighting == lighting && scopeLensMatCache.mode == mode) {
        return scopeLensMatCache.mat ? &*scopeLensMatCache.mat : nullptr;
    }
    scopeLensMatCache.reset();
    scopeLensMatCache.lighting = lighting;
    scopeLensMatCache.mode     = mode;
    scopeLensMatCache.built    = true;

    auto shadowOverlayOpt = resolveLensGroupMaterial("shadow_overlay");
    auto overlayTplOpt    = resolveLensGroupMaterial("overlay_quad");
    auto entityAlphaTest  = resolveLensGroupMaterial("entity_alphatest");
    if (!shadowOverlayOpt || !overlayTplOpt) {
        logger().warn("[scope-lens-mat] required vanilla templates (shadow_overlay/overlay_quad) unresolved");
        return nullptr;
    }

    try {
        scopeLensMatCache.info = std::make_shared<mce::RenderMaterialInfo>();
        scopeLensMatCache.info->mHashedName = HashedString{"tacz_scope_lens_overlay_quad_mult"};
        scopeLensMatCache.info->mPtr =
            std::make_unique<mce::RenderMaterial>(*overlayTplOpt->mRenderMaterialInfoPtr->mPtr);
        auto& rm = *scopeLensMatCache.info->mPtr;

        std::string const s0Hex = formatSamplerSlot0Hex(rm);
        auto const&       soBlend = shadowOverlayOpt->mRenderMaterialInfoPtr->mPtr->blendStateDescription.get();
        auto&             dstBlend = rm.blendStateDescription.get();
        dstBlend.enableBlend      = true;
        dstBlend.blendSource      = soBlend.blendSource;
        dstBlend.blendDestination = soBlend.blendDestination;
        dstBlend.alphaSource      = soBlend.alphaSource;
        dstBlend.alphaDestination = soBlend.alphaDestination;
        dstBlend.colorWriteMask   = 0x0Fu;

        auto mask = static_cast<uint16_t>(rm.mStateMask);
        mask |= static_cast<uint16_t>(mce::RenderState::Blending)
              | static_cast<uint16_t>(mce::RenderState::DisableCulling)
              | static_cast<uint16_t>(mce::RenderState::DisableDepthWrite);
        mask &= ~(static_cast<uint16_t>(mce::RenderState::DisableDepthTest)
                  | static_cast<uint16_t>(mce::RenderState::DisableColorWrite)
                  | static_cast<uint16_t>(mce::RenderState::EnableStencilTest)
                  | static_cast<uint16_t>(mce::RenderState::StencilWrite));
        rm.mStateMask                                     = static_cast<mce::RenderState>(mask);
        rm.depthStencilStateDescription->depthTestEnabled = true;
        rm.depthStencilStateDescription->depthWriteMask   = static_cast<mce::DepthWriteMask>(0);
        if (entityAlphaTest) {
            rm.depthStencilStateDescription->depthFunc =
                entityAlphaTest->mRenderMaterialInfoPtr->mPtr->depthStencilStateDescription->depthFunc;
        }

        mce::MaterialPtr cloned(*overlayTplOpt);
        cloned.mRenderMaterialInfoPtr = scopeLensMatCache.info;
        scopeLensMatCache.mat         = std::move(cloned);
        logger().info(
            "[scope-lens-mat] lighting={} mode=NormalMult parent=\"overlay_quad\" "
            "blend(en={},src={},dst={},aSrc={},aDst={}) depth(test={},func={},wMask={}) s0={}",
            lighting,
            dstBlend.enableBlend,
            static_cast<int>(dstBlend.blendSource),
            static_cast<int>(dstBlend.blendDestination),
            static_cast<int>(dstBlend.alphaSource),
            static_cast<int>(dstBlend.alphaDestination),
            rm.depthStencilStateDescription->depthTestEnabled,
            static_cast<int>(rm.depthStencilStateDescription->depthFunc),
            static_cast<int>(rm.depthStencilStateDescription->depthWriteMask),
            s0Hex
        );
        return &*scopeLensMatCache.mat;
    } catch (std::exception const& e) {
        logger().warn("[scope-lens-mat] failed to clone lens material: {}", e.what());
        scopeLensMatCache.reset();
        return nullptr;
    }
}

void appendScopeLensD3D12Slots(
    GunVisual const&                  asset,
    ScopeFrame const&                 frame,
    glm::mat4 const&                  clip,
    int                               lighting,
    std::vector<scopelens::DrawSlot>& outSlots
) {
    if (asset.lensSlots.empty() || frame.aimProgress <= 0.01f) return;

    int visionMode = static_cast<int>(asset.lensConfig.visionMode);
    if (visionMode >= static_cast<int>(model::scope::ScopeVisionMode::ThermalWhiteHot)
        && !enableScopeThermalAtomic.load(std::memory_order_relaxed)) {
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::Normal);
    }
    switch (scopelens::getVisionOverride()) {
    case scopelens::VisionOverride::Normal:
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::Normal);
        break;
    case scopelens::VisionOverride::Nvg:
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::NightVisionGreen);
        break;
    case scopelens::VisionOverride::Nvw:
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::NightVisionWhite);
        break;
    case scopelens::VisionOverride::ThermalWhiteHot:
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::ThermalWhiteHot);
        break;
    case scopelens::VisionOverride::ThermalBlackHot:
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::ThermalBlackHot);
        break;
    case scopelens::VisionOverride::ThermalIronbow:
        visionMode = static_cast<int>(model::scope::ScopeVisionMode::ThermalIronbow);
        break;
    case scopelens::VisionOverride::Auto:
    default:
        break;
    }

    uint32_t const tintRgb    = asset.lensConfig.tintRgb;
    float const    tintStr    = asset.lensConfig.tintStrength;
    float const    tintR      = 1.0f + (static_cast<float>((tintRgb >> 16) & 0xFFu) / 255.0f - 1.0f) * tintStr;
    float const    tintG      = 1.0f + (static_cast<float>((tintRgb >> 8) & 0xFFu) / 255.0f - 1.0f) * tintStr;
    float const    tintB      = 1.0f + (static_cast<float>(tintRgb & 0xFFu) / 255.0f - 1.0f) * tintStr;
    float const    sensorTime = static_cast<float>(shellWallMillis() % 60000LL) / 1000.0f;

    model::scope::Window const       emptyWin;
    std::vector<scopelens::DrawSlot> opticalSlots;
    opticalSlots.reserve(asset.lensSlots.size());
    for (auto const& slotVis : asset.lensSlots) {
        uint8_t const sRef = (slotVis.slot < frame.d3dSlotStencilRef.size()) ? frame.d3dSlotStencilRef[slotVis.slot] : 0;
        auto const&   clipWin = (sRef != 0 && slotVis.slot < frame.ocularWindowPolys.size())
                                  ? frame.ocularWindowPolys[slotVis.slot]
                                  : (slotVis.slot < frame.lensWindowPolys.size() ? frame.lensWindowPolys[slotVis.slot] : emptyWin);
        if (clipWin.empty()) continue;
        if (lighting == 1 && (slotVis.slot >= frame.rtxMagnifiedOpen.size() || !frame.rtxMagnifiedOpen[slotVis.slot])) {
            continue;
        }
        if (!slotVis.d3dDistR16 || slotVis.d3dTexSize == 0 || slotVis.d3dDistTexKey == 0) continue;

        auto const bounds = model::scope::computeLensScreenBounds(slotVis.sourceQuad, clip);
        if (!bounds.valid) continue;

        scopelens::DrawSlot ds;
        ds.mode             = scopelens::DrawMode::OpticalLens;
        ds.texFormat        = scopelens::TexFormat::R16Unorm;
        ds.textureKey       = slotVis.d3dDistTexKey;
        ds.texWidth         = slotVis.d3dTexSize;
        ds.texHeight        = slotVis.d3dTexSize;
        ds.distR16          = slotVis.d3dDistR16;
        ds.stencilRef       = sRef;
        ds.fullAds          = (frame.aimProgress >= 0.98f);
        ds.lensCenterU      = bounds.centerU;
        ds.lensCenterV      = bounds.centerV;
        ds.distortion       = asset.lensConfig.distortion;
        ds.aberration       = asset.lensConfig.aberration;
        ds.edgeWidth        = asset.lensConfig.edgeWidth;
        ds.vignetteStrength = asset.lensConfig.vignetteStrength;
        ds.vignetteWidth    = asset.lensConfig.vignetteWidth;
        ds.tint[0]          = tintR;
        ds.tint[1]          = tintG;
        ds.tint[2]          = tintB;
        ds.visionMode       = visionMode;
        ds.visionGain       = asset.lensConfig.visionGain;
        ds.visionNoise      = asset.lensConfig.visionNoise;
        ds.sensorTime       = sensorTime;
        if (sRef != 0) {
            ds.verts.reserve(slotVis.sourceQuad.size() / 4 * 6);
            model::scope::packScopeLensClipTriangles(slotVis.sourceQuad, clip, ds.verts);
        } else {
            auto const cut = model::scope::clipInside(slotVis.sourceQuad, clip, clipWin);
            ds.verts.reserve((cut.untouched.size() + cut.clipped.size()) / 4 * 6);
            model::scope::packScopeLensClipTriangles(cut.untouched, clip, ds.verts);
            model::scope::packScopeLensClipTriangles(cut.clipped, clip, ds.verts);
        }
        if (!ds.verts.empty()) {
            opticalSlots.push_back(std::move(ds));
        }
    }
    if (opticalSlots.empty()) return;

    if (model::scope::isThermalVisionMode(static_cast<model::scope::ScopeVisionMode>(visionMode))) {
        std::unordered_map<uint64_t, ThermalBatch> batches;
        size_t                                     totalThermalVerts = 0;
        float                                      capProjY          = 0.0f;
        float                                      capFallbackP22    = 0.0f;
        float                                      capFallbackP32    = 0.0f;
        uint32_t                                   actors            = 0;
        std::string                                samples;
        std::string                                rejected;
        bool                                       logFirst          = false;
        bool                                       logEmpty          = false;
        bool                                       logSteady         = false;
        bool                                       logAlpha          = false;
        uint32_t                                   steadyNonEmpty    = 0;
        bool                                       hasDiag           = false;
        int                                        srcKindDiag       = 0;
        size_t                                     partsDiag         = 0;
        int                                        primModeDiag      = -1;
        size_t                                     posDiag           = 0;
        size_t                                     boneDiag          = 0;
        uint32_t                                   maxBoneDiag       = 0;
        glm::vec3                                  b0c3Diag{0.0f};
        glm::vec3                                  b0r3Diag{0.0f};
        glm::vec3                                  w3Diag{0.0f};
        glm::vec4                                  clip0Diag{0.0f};
        glm::vec3                                  pos0Diag{0.0f};
        glm::vec3                                  pos1Diag{0.0f};
        glm::vec3                                  wDiag{0.0f};
        glm::vec3                                  b0Diag{0.0f};
        glm::vec3                                  ndcMinDiag{1e9f};
        glm::vec3                                  ndcMaxDiag{-1e9f};
        {
            std::lock_guard lock(thermalCapture.mutex);
            batches.swap(thermalCapture.batches);
            totalThermalVerts = thermalCapture.totalVerts;
            capProjY          = thermalCapture.entityProjY;
            capFallbackP22    = thermalCapture.fallbackProjP22;
            capFallbackP32    = thermalCapture.fallbackProjP32;
            thermalCapture.totalVerts = 0;
            actors  = thermalCapture.actorCount;
            samples = std::move(thermalCapture.sampleActors);
            thermalCapture.actorCount = 0;
            thermalCapture.sampleActors.clear();
            if (totalThermalVerts > 0) {
                if (!thermalCapture.loggedAlphaDiag) {
                    for (auto const& [k, b] : batches) {
                        if (k != 0 && !b.verts.empty()) {
                            thermalCapture.loggedAlphaDiag = true;
                            logAlpha                       = true;
                            break;
                        }
                    }
                }
                if (!thermalCapture.loggedFirst) {
                    thermalCapture.loggedFirst = true;
                    thermalCapture.loggedFirstAtomic.store(true, std::memory_order_relaxed);
                    logFirst                   = true;
                    hasDiag                    = thermalCapture.hasSampleDiag;
                    srcKindDiag                = thermalCapture.firstSourceKind;
                    partsDiag                  = thermalCapture.firstPartCount;
                    primModeDiag               = thermalCapture.firstPrimMode;
                    posDiag                    = thermalCapture.firstPosCount;
                    boneDiag                   = thermalCapture.firstBoneCount;
                    maxBoneDiag                = thermalCapture.firstMaxBoneId;
                    b0c3Diag                   = thermalCapture.firstBone0Col3;
                    b0r3Diag                   = thermalCapture.firstBone0Row3;
                    w3Diag                     = thermalCapture.firstWorldCol3;
                    clip0Diag                  = thermalCapture.firstSampleClip;
                    pos0Diag                   = thermalCapture.firstPos0;
                    pos1Diag                   = thermalCapture.firstPos1;
                    wDiag                      = thermalCapture.firstWorldDiag;
                    b0Diag                     = thermalCapture.firstBone0Diag;
                    ndcMinDiag                 = thermalCapture.ndcMin;
                    ndcMaxDiag                 = thermalCapture.ndcMax;
                    rejected                   = thermalCapture.rejectedSamples;
                }
            } else if (!thermalCapture.loggedFirst && !thermalCapture.loggedEmptyDiag) {
                if (++thermalCapture.emptyThermalFrames >= 60u) {
                    thermalCapture.loggedEmptyDiag = true;
                    logEmpty                       = true;
                    rejected                       = thermalCapture.rejectedSamples;
                }
            }
            if (thermalCapture.loggedFirst && !thermalCapture.loggedSteady) {
                ++thermalCapture.postFirstFrames;
                if (totalThermalVerts > 0) ++thermalCapture.postFirstNonEmpty;
                if (thermalCapture.postFirstFrames >= 60u) {
                    thermalCapture.loggedSteady = true;
                    logSteady                   = true;
                    steadyNonEmpty              = thermalCapture.postFirstNonEmpty;
                }
            }
        }
        if (capProjY != 0.0f || std::abs(capFallbackP32) > 1e-6f) {
            for (auto& ds : opticalSlots) {
                ds.entityProjY     = capProjY;
                ds.fallbackProjP22 = capFallbackP22;
                ds.fallbackProjP32 = capFallbackP32;
            }
        }
        if (logFirst) {
            logger().info(
                "[thermal-capture] first-frame actors={} verts={} batches={} visionMode={} sample=[{}] shadowMask=0x{:x} "
                "tryAdd={}/{} act={} dd={} skin={} src={} parts={} miss={} diag={} primMode={} pos={} bones={} maxB={} "
                "b0c3=({:.2f},{:.2f},{:.2f}) b0r3=({:.2f},{:.2f},{:.2f}) w3=({:.2f},{:.2f},{:.2f}) "
                "clip0=({:.2f},{:.2f},{:.2f},{:.2f}) pos0=({:.2f},{:.2f},{:.2f}) pos1=({:.2f},{:.2f},{:.2f}) "
                "wDiag=({:.3f},{:.3f},{:.3f}) b0Diag=({:.3f},{:.3f},{:.3f}) "
                "ndcX=[{:.2f}..{:.2f}] ndcY=[{:.2f}..{:.2f}] ndcZ=[{:.3f}..{:.3f}] rej=[{}]",
                actors,
                totalThermalVerts,
                batches.size(),
                visionMode,
                samples,
                thermalCapture.shadowCtxMask.load(std::memory_order_relaxed),
                thermalCapture.tryAddRouted.load(std::memory_order_relaxed),
                thermalCapture.tryAddSeen.load(std::memory_order_relaxed),
                thermalCapture.actorRenderHits.load(std::memory_order_relaxed),
                thermalCapture.dataDrivenHits.load(std::memory_order_relaxed),
                thermalCapture.skinnedHits.load(std::memory_order_relaxed),
                srcKindDiag,
                partsDiag,
                thermalCapture.cacheMisses.load(std::memory_order_relaxed),
                hasDiag,
                primModeDiag,
                posDiag,
                boneDiag,
                maxBoneDiag,
                b0c3Diag.x,
                b0c3Diag.y,
                b0c3Diag.z,
                b0r3Diag.x,
                b0r3Diag.y,
                b0r3Diag.z,
                w3Diag.x,
                w3Diag.y,
                w3Diag.z,
                clip0Diag.x,
                clip0Diag.y,
                clip0Diag.z,
                clip0Diag.w,
                pos0Diag.x,
                pos0Diag.y,
                pos0Diag.z,
                pos1Diag.x,
                pos1Diag.y,
                pos1Diag.z,
                wDiag.x,
                wDiag.y,
                wDiag.z,
                b0Diag.x,
                b0Diag.y,
                b0Diag.z,
                ndcMinDiag.x,
                ndcMaxDiag.x,
                ndcMinDiag.y,
                ndcMaxDiag.y,
                ndcMinDiag.z,
                ndcMaxDiag.z,
                rejected
            );
        } else if (logEmpty) {
            logger().info(
                "[thermal-capture] empty-after-60f shadowMask=0x{:x} tryAdd={}/{} act={} dd={} skin={} "
                "miss={} emptyParts={} heldThermal={} visOverride={} rej=[{}]",
                thermalCapture.shadowCtxMask.load(std::memory_order_relaxed),
                thermalCapture.tryAddRouted.load(std::memory_order_relaxed),
                thermalCapture.tryAddSeen.load(std::memory_order_relaxed),
                thermalCapture.actorRenderHits.load(std::memory_order_relaxed),
                thermalCapture.dataDrivenHits.load(std::memory_order_relaxed),
                thermalCapture.skinnedHits.load(std::memory_order_relaxed),
                thermalCapture.cacheMisses.load(std::memory_order_relaxed),
                thermalCapture.emptyPartMeshes.load(std::memory_order_relaxed),
                gHeldGunHasThermalScope.load(std::memory_order_relaxed),
                static_cast<int>(scopelens::getVisionOverride()),
                rejected
            );
        }
        if (logSteady) {
            logger().info(
                "[thermal-capture] steady-60f nonEmpty={}/60 lastActors={} lastVerts={} tryAdd={}/{} act={} skin={}",
                steadyNonEmpty,
                actors,
                totalThermalVerts,
                thermalCapture.tryAddRouted.load(std::memory_order_relaxed),
                thermalCapture.tryAddSeen.load(std::memory_order_relaxed),
                thermalCapture.actorRenderHits.load(std::memory_order_relaxed),
                thermalCapture.skinnedHits.load(std::memory_order_relaxed)
            );
        }

        size_t opaqueVerts      = 0;
        size_t alphaVerts       = 0;
        size_t alphaBucketCount = 0;
        std::vector<ThermalBatch> orderedBatches;
        orderedBatches.reserve(batches.size());
        if (auto itOpaque = batches.find(0); itOpaque != batches.end() && !itOpaque->second.verts.empty()) {
            opaqueVerts = itOpaque->second.verts.size();
            orderedBatches.push_back(std::move(itOpaque->second));
        }
        for (auto& [key, batch] : batches) {
            if (key == 0 || batch.verts.empty()) continue;
            ++alphaBucketCount;
            alphaVerts += batch.verts.size();
            orderedBatches.push_back(std::move(batch));
        }
        if (logAlpha) {
            logger().info(
                "[thermal-alpha] buckets={} alphaBuckets={} opaqueVerts={} alphaVerts={}",
                orderedBatches.size(),
                alphaBucketCount,
                opaqueVerts,
                alphaVerts
            );
        }
        for (auto& batch : orderedBatches) {
            scopelens::DrawSlot ts;
            ts.mode       = scopelens::DrawMode::ThermalEntityMask;
            ts.textureKey = batch.texKey;
            if (batch.texKey != 0 && batch.r8) {
                ts.texFormat = scopelens::TexFormat::R8Unorm;
                ts.texWidth  = batch.texWidth;
                ts.texHeight = batch.texHeight;
                ts.rgba      = std::move(batch.r8);
            }
            ts.verts = std::move(batch.verts);
            outSlots.push_back(std::move(ts));
        }
        if (scopelens::getThermalDebugBox()) {
            using V = model::scope::ScopeLensClipVertex;
            float const r = 0.15f;
            scopelens::DrawSlot dbg;
            dbg.mode             = scopelens::DrawMode::ThermalEntityMask;
            dbg.ignoreWorldDepth = true;
            dbg.verts            = {
                V{{-r, -r, 0.5f, 1.0f}, {0.0f, 0.0f}},
                V{{ r, -r, 0.5f, 1.0f}, {0.0f, 0.0f}},
                V{{ r,  r, 0.5f, 1.0f}, {0.0f, 0.0f}},
                V{{-r, -r, 0.5f, 1.0f}, {0.0f, 0.0f}},
                V{{ r,  r, 0.5f, 1.0f}, {0.0f, 0.0f}},
                V{{-r,  r, 0.5f, 1.0f}, {0.0f, 0.0f}},
            };
            outSlots.push_back(std::move(dbg));
        }
    }

    outSlots.reserve(outSlots.size() + opticalSlots.size());
    for (auto& ds : opticalSlots) {
        outSlots.push_back(std::move(ds));
    }
}

size_t drawScopeLensOverlay(
    BaseActorRenderContext&          context,
    GunVisual&                       asset,
    ScopeFrame const&                frame,
    glm::mat4 const&                 clip,
    std::vector<scopelens::DrawSlot> deferredReticles = {}
) {
    if (!enableExperimentalScopeLensAtomic.load(std::memory_order_relaxed)) return 0;
    if ((asset.lensSlots.empty() && deferredReticles.empty()) || frame.aimProgress <= 0.01f) return 0;
    if (scopelens::getBackendOverride() == scopelens::BackendOverride::Off) return 0;

    int const lighting = resourceKey ? resourceKey->lighting : 0;
    if (scopelens::isD3D12Ready()) {
        bool const hudOnly = context.mClientInstance.getScreenName().starts_with("hud_screen")
                          && !modal::isOpen()
                          && !settings::isOpen();
        if (!hudOnly) return 0;

        std::vector<scopelens::DrawSlot> drawSlots;
        appendScopeLensD3D12Slots(asset, frame, clip, lighting, drawSlots);
        for (auto& retSlot : deferredReticles) {
            if (!retSlot.verts.empty()) {
                drawSlots.push_back(std::move(retSlot));
            }
        }
        if (!drawSlots.empty()) {
            size_t const count = drawSlots.size();
            if (scopelens::submitFrame(std::move(drawSlots))) return count;
        }
        return 0;
    }

    ScopeLensPipelineMode const mode     = activeScopeLensPipelineMode(lighting);
    mce::MaterialPtr const*     lensMat  = scopeLensMaterial(mode);
    if (!lensMat) return 0;

    auto& screen = context.mScreenContext;
    struct RestoreColor {
        ShaderColor&     shader;
        mce::Color const prev;
        bool const       prevDirty;
        ~RestoreColor() {
            shader.color = prev;
            shader.dirty = prevDirty;
        }
    } const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color, screen.currentShaderColor.dirty};
    screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
    screen.currentShaderColor.dirty = true;

    size_t calls = 0;
    for (auto& slotVis : asset.lensSlots) {
        if (slotVis.slot >= frame.lensWindowPolys.size() || frame.lensWindowPolys[slotVis.slot].empty()) continue;
        if (std::holds_alternative<std::monostate>(slotVis.multTexture)) continue;

        auto const cut = model::scope::clipInside(slotVis.sourceQuad, clip, frame.lensWindowPolys[slotVis.slot]);
        std::vector<model::Vertex> verts;
        verts.reserve(cut.untouched.size() + cut.clipped.size());
        verts.insert(verts.end(), cut.untouched.begin(), cut.untouched.end());
        verts.insert(verts.end(), cut.clipped.begin(), cut.clipped.end());
        if (verts.empty()) continue;

        if (!sameVertices(slotVis.cachedClipped, verts) || !slotVis.gpu.mesh || !slotVis.gpu.mesh->isValid()) {
            slotVis.cachedClipped = verts;
            retireDynamicMesh(slotVis.gpu);
            slotVis.gpu.origin = model::localMeshOrigin(verts);
            std::vector<model::Vertex> local = std::move(verts);
            if (slotVis.gpu.origin != glm::vec3(0.f)) {
                for (auto& v : local) v.pos -= slotVis.gpu.origin;
            }
            slotVis.gpu.mesh = uploadScopeLensMesh(screen, local, lighting, slotVis.gpu.count);
        }
        if (!slotVis.gpu.mesh || !slotVis.gpu.mesh->isValid() || slotVis.gpu.count == 0) continue;

        auto matrix            = screen.camera.worldMatrixStack->push(false);
        matrix.stack->_isDirty = true;
        matrix.mat->_m         = matrix.mat->_m.get() * glm::translate(glm::mat4(1.f), slotVis.gpu.origin);
        try {
            slotVis.gpu.mesh->renderMesh(
                screen,
                *lensMat,
                slotVis.multTexture,
                0,
                slotVis.gpu.count,
                OffscreenCaptureDescription{},
                nullptr
            );
            ++calls;
            ++counters.draws;
        } catch (...) {
            pop(matrix);
            throw;
        }
        pop(matrix);
    }
    return calls;
}

size_t drawScope(ItemInHandRenderer& renderer,BaseActorRenderContext& context,GunVisual& asset,
    ScopeFrame& frame,bool twoSided,int materialIndex,bool alphaCompatibility,
    std::vector<scopelens::DrawSlot>* deferredOut = nullptr) {
    int cutout=materialIndex==7 ? 6 : materialIndex;
    auto* material=gunMaterial(cutout,renderer,context.mClientInstance);
    if (!material) return 0;
    auto& screen=context.mScreenContext;
    auto const& texture=(cutout==4 || cutout==5) ? TextureVariant{} : alphaCompatibility ? asset.cutoutTexture : asset.texture;
    auto matrix=screen.camera.worldMatrixStack->push(false); matrix.stack->_isDirty=true;
    matrix.mat->_m=matrix.mat->_m.get()*frame.mount;
    auto clip=frame.clipFromGun*frame.mount;
    size_t calls=0;
    model::scope::Window const empty;
    model::scope::Batch batch;
    std::vector<WindowDraw> draws;
    auto* player = context.mClientInstance.getLocalPlayer();
    auto* light = context.mClientInstance.getLightTexture();
    bool const isRtx = resourceKey && resourceKey->lighting == 1;
    try {
        if (isRtx) {
            // Bedrock RTX caches BLAS by raw mce::Mesh* for 2001 frames with a 32,768 global handle cap.
            // Use persistent static rigidMeshes plus pre-cut ADS caches so zero per-frame meshes are uploaded.
            ensureRigidMeshes(screen, asset, twoSided, true);
            ensureRtxScopeStaticCache(screen, asset, twoSided);
            auto const& meshes     = asset.rigidMeshes[twoSided ? 1 : 0];
            auto const& rtxCache   = asset.rtxScopeCache[twoSided ? 1 : 0];
            auto const& drawFrame  = asset.scopeDrawFrame();
            auto const* reticleMat = material;
            TextureVariant const& reticleTex = (cutout == 4 || cutout == 5) ? TextureVariant{} : asset.texture;

            for (auto phase : {model::scope::Part::Ring, model::scope::Part::Body, model::scope::Part::Ocular, model::scope::Part::Division, model::scope::Part::Physical}) {
                for (size_t i = 0; i < asset.rigid.groups.size() && i < meshes.size(); ++i) {
                    if (model::scope::part(asset.model, asset.rigid.groups[i].bone) != phase) continue;
                    if (phase == model::scope::Part::Ring && !asset.isScope) continue;

                    if (phase == model::scope::Part::Ocular) {
                        auto slot = model::scope::ocularSlot(asset.model, asset.oculars, asset.rigid.groups[i].bone);
                        if (!slot || static_cast<size_t>(*slot) >= frame.ocularIsScope.size()) continue;
                        if (!frame.ocularIsScope[static_cast<size_t>(*slot)]) continue;
                        if (frame.rtxMagnifiedOpen[static_cast<size_t>(*slot)]) continue;
                        if (meshes[i] && meshes[i]->mesh && meshes[i]->mesh->isValid()
                            && drawRigidGroup(screen, drawFrame, asset.rigid.groups[i].bone, *meshes[i], *material, texture, &asset, twoSided, false)) {
                            ++calls; ++counters.draws;
                        }
                        continue;
                    }

                    if (phase == model::scope::Part::Body) {
                        if (frame.rtxAnyMagnifiedOpen && i < rtxCache.bodyModified.size() && rtxCache.bodyModified[i]) {
                            if (i < rtxCache.adsCutBodyMeshes.size()
                                && drawDynamicRigidGroup(screen, drawFrame, asset.rigid.groups[i].bone, rtxCache.adsCutBodyMeshes[i], *material, texture)) {
                                ++calls; ++counters.draws;
                            }
                        } else if (meshes[i] && meshes[i]->mesh && meshes[i]->mesh->isValid()
                                   && drawRigidGroup(screen, drawFrame, asset.rigid.groups[i].bone, *meshes[i], *material, texture, &asset, twoSided, false)) {
                            ++calls; ++counters.draws;
                        }
                        continue;
                    }

                    if (phase == model::scope::Part::Division) {
                        auto divSlot = model::scope::divisionSlot(asset.model, asset.rigid.groups[i].bone);
                        size_t idx = (divSlot && static_cast<size_t>(*divSlot) < frame.lensWindowPolys.size()) ? static_cast<size_t>(*divSlot) : 0;
                        if (idx >= frame.lensWindowPolys.size()) continue;
                        bool const isMagSlot = idx < frame.ocularIsScope.size() && frame.ocularIsScope[idx] != 0;

                        GunVisual::DynamicGroupMesh const* preClippedDiv = nullptr;
                        GunVisual::GroupMesh*              staticDiv     = nullptr;
                        if (isMagSlot) {
                            if (idx >= frame.rtxMagnifiedOpen.size() || !frame.rtxMagnifiedOpen[idx]) continue;
                            if (i < rtxCache.divClippedValid.size() && rtxCache.divClippedValid[i]) {
                                preClippedDiv = &rtxCache.adsClippedDivMeshes[i];
                            } else {
                                staticDiv = meshes[i].get();
                            }
                        } else {
                            if (frame.lensWindowPolys[idx].empty()) continue;
                            glm::mat4 const localClip = clip * drawFrame.world[asset.rigid.groups[i].bone];
                            auto const cut = model::scope::clipInside(asset.rigid.groups[i].vertices, localClip, frame.lensWindowPolys[idx]);
                            if (cut.clipped.empty()) continue;
                            double const origArea    = projectedQuadsArea(asset.rigid.groups[i].vertices, localClip);
                            double const clippedArea = projectedQuadsArea(cut.clipped, localClip);
                            if (origArea > 1e-8 && clippedArea < origArea * 0.50) continue;
                            staticDiv = meshes[i].get();
                        }

                        bool const illum = model::scope::isIlluminatedBone(asset.model, asset.rigid.groups[i].bone);
                        if (illum && player && light) {
                            BrightnessPair full; full.sky->mValue = 15; full.block->mValue = 15;
                            ActorShaderManager::setupShaderParameters(screen, player->getDimensionBlockSource(), full,
                                glm::vec4{1,1,1,1}, 1.f, false, *light, Vec2{1,1}, Vec4{0,0,0,0});
                        }
                        bool drawn = false;
                        if (preClippedDiv) {
                            drawn = drawDynamicRigidGroup(screen, drawFrame, asset.rigid.groups[i].bone, *preClippedDiv, *reticleMat, reticleTex);
                        } else if (staticDiv && staticDiv->mesh && staticDiv->mesh->isValid()) {
                            drawn = drawRigidGroup(screen, drawFrame, asset.rigid.groups[i].bone, *staticDiv, *reticleMat, reticleTex, &asset, twoSided, false);
                        }
                        if (drawn) {
                            ++calls; ++counters.draws;
                        }
                        if (illum && player) {
                            model::setupHeldLighting(renderer, screen, context, *player);
                        }
                        continue;
                    }

                    if (meshes[i] && meshes[i]->mesh && meshes[i]->mesh->isValid()
                        && drawRigidGroup(screen, drawFrame, asset.rigid.groups[i].bone, *meshes[i], *material, texture, &asset, twoSided, false)) {
                        ++calls; ++counters.draws;
                    }
                }
            }
            calls += drawScopeLensOverlay(context, asset, frame, clip);
            pop(matrix);
            return calls;
        }
        bool const hudOnly = context.mClientInstance.getScreenName().starts_with("hud_screen")
                          && !modal::isOpen()
                          && !settings::isOpen();
        bool const deferScopeDivision = enableExperimentalScopeLensAtomic.load(std::memory_order_relaxed)
            && scopelens::isD3D12Ready()
            && hudOnly
            && frame.aimProgress > 0.01f
            && asset.d3dDiffuseRgba != nullptr
            && asset.d3dDiffuseTexKey != 0;
        std::vector<scopelens::DrawSlot> deferredReticlesNonIllum;
        std::vector<scopelens::DrawSlot> deferredReticlesIllum;
        float ambientDivTint = 1.0f;
        if (deferScopeDivision && player) {
            auto const bp  = player->getDimensionBlockSource().getBrightnessPair(BlockPos{player->getHeadPos()});
            int const  lvl = std::max(int(bp.sky->mValue), int(bp.block->mValue));
            ambientDivTint = 0.2f + 0.8f * (static_cast<float>(std::clamp(lvl, 0, 15)) / 15.0f);
        }
        auto const& drawFrame = asset.scopeDrawFrame();
        scopelens::DrawSlot              ringDepthSlot;
        std::vector<scopelens::DrawSlot> ocularMaskSlots;
        frame.d3dSlotStencilRef.assign(frame.ocularWindowPolys.size(), 0);
        if (deferredOut && frame.aimProgress > 0.01f && hudOnly) {
            if (asset.windowSource.size() != asset.rigid.groups.size()) {
                asset.windowSource.clear();
                asset.windowSource.reserve(asset.rigid.groups.size());
                for (auto const& g : asset.rigid.groups) {
                    asset.windowSource.push_back(model::packedRepeatUVQuads(g.vertices));
                }
            }
            ringDepthSlot.mode      = scopelens::DrawMode::RingDepthMask;
            ringDepthSlot.texFormat = scopelens::TexFormat::Rgba8;
            if (asset.d3dDiffuseRgba && asset.d3dDiffuseTexKey != 0) {
                ringDepthSlot.textureKey  = asset.d3dDiffuseTexKey;
                ringDepthSlot.texWidth    = asset.d3dDiffuseWidth;
                ringDepthSlot.texHeight   = asset.d3dDiffuseHeight;
                ringDepthSlot.rgba        = asset.d3dDiffuseRgba;
                ringDepthSlot.alphaCutoff = 0.1f;
            }
            for (size_t i = 0; i < asset.rigid.groups.size(); ++i) {
                auto const& g = asset.rigid.groups[i];
                if (model::scope::part(asset.model, g.bone) != model::scope::Part::Ring || !asset.isScope) continue;
                if (!model::drawableRigidBone(drawFrame, g.bone)) continue;
                model::scope::packScopeLensRawClipTriangles(
                    asset.windowSource[i], clip * drawFrame.world[g.bone], ringDepthSlot.verts);
            }
            for (size_t s = 0; s < frame.ocularWindowPolys.size(); ++s) {
                if (s >= frame.ocularIsScope.size() || !frame.ocularIsScope[s] || frame.ocularWindowPolys[s].empty()) continue;
                scopelens::DrawSlot maskSlot;
                maskSlot.mode       = scopelens::DrawMode::OcularStencilMask;
                uint8_t const ref   = static_cast<uint8_t>((s % 254u) + 1u);
                maskSlot.stencilRef = ref;
                for (size_t i = 0; i < asset.rigid.groups.size(); ++i) {
                    auto const& g = asset.rigid.groups[i];
                    if (model::scope::part(asset.model, g.bone) != model::scope::Part::Ocular) continue;
                    auto gSlot = model::scope::ocularSlot(asset.model, asset.oculars, g.bone);
                    if (!gSlot || static_cast<size_t>(*gSlot) != s || !model::drawableRigidBone(drawFrame, g.bone)) continue;
                    glm::mat4 const localClip = clip * drawFrame.world[g.bone];
                    auto const      cut       = model::scope::clipInside(g.vertices, localClip, frame.ocularWindowPolys[s]);
                    model::scope::packScopeLensRawClipTriangles(cut.untouched, localClip, maskSlot.verts);
                    model::scope::packScopeLensRawClipTriangles(cut.clipped, localClip, maskSlot.verts);
                }
                if (!maskSlot.verts.empty()) {
                    frame.d3dSlotStencilRef[s] = ref;
                    ocularMaskSlots.push_back(std::move(maskSlot));
                }
            }
        }

        // Ring is physical geometry and is never included in the subtraction mask.
        for (auto phase : {model::scope::Part::Ring, model::scope::Part::Body, model::scope::Part::Ocular, model::scope::Part::Division, model::scope::Part::Physical})
            for (size_t i = 0; i < asset.rigid.groups.size(); ++i) if (model::scope::part(asset.model, asset.rigid.groups[i].bone) == phase) {
                if (phase == model::scope::Part::Ring && !asset.isScope) continue;
                if (phase == model::scope::Part::Ocular) {
                    auto slot = model::scope::ocularSlot(asset.model, asset.oculars, asset.rigid.groups[i].bone);
                    if (!slot || static_cast<size_t>(*slot) >= frame.ocularWindowPolys.size()) continue;
                    if (!frame.ocularIsScope[static_cast<size_t>(*slot)]) continue;
                    calls += drawWindowGroupMode(screen, asset, i, clip, frame.ocularWindowPolys[static_cast<size_t>(*slot)], twoSided, false, *material, texture, frame);
                    continue;
                }
                if (phase == model::scope::Part::Division) {
                    auto divSlot = model::scope::divisionSlot(asset.model, asset.rigid.groups[i].bone);
                    size_t idx = (divSlot && static_cast<size_t>(*divSlot) < frame.lensWindowPolys.size()) ? static_cast<size_t>(*divSlot) : 0;
                    bool const illum       = model::scope::isIlluminatedBone(asset.model, asset.rigid.groups[i].bone);
                    bool const isScopeSlot = idx < frame.ocularIsScope.size() && frame.ocularIsScope[idx] != 0;
                    uint8_t const sRef     = (deferScopeDivision && isScopeSlot && idx < frame.d3dSlotStencilRef.size())
                                               ? frame.d3dSlotStencilRef[idx]
                                               : 0;
                    auto const& divClipWin = (sRef != 0 && idx < frame.ocularWindowPolys.size())
                                               ? frame.ocularWindowPolys[idx]
                                               : (idx < frame.lensWindowPolys.size() ? frame.lensWindowPolys[idx] : empty);
                    if (divClipWin.empty()) continue;
                    if (deferScopeDivision && isScopeSlot) {
                        if (!model::drawableRigidBone(drawFrame, asset.rigid.groups[i].bone)) continue;
                        if (asset.windowSource.size() != asset.rigid.groups.size()) {
                            asset.windowSource.clear();
                            asset.windowSource.reserve(asset.rigid.groups.size());
                            for (auto const& g : asset.rigid.groups) {
                                asset.windowSource.push_back(model::packedRepeatUVQuads(g.vertices));
                            }
                        }
                        glm::mat4 const localClip = clip * drawFrame.world[asset.rigid.groups[i].bone];
                        auto const      retWin    = (sRef != 0) ? inflateWindow(divClipWin, 1.03) : divClipWin;
                        auto const      cut       = model::scope::clipInside(asset.windowSource[i], localClip, retWin);
                        scopelens::DrawSlot ds;
                        ds.mode        = scopelens::DrawMode::ReticleAlpha;
                        ds.texFormat   = scopelens::TexFormat::Rgba8;
                        ds.textureKey  = asset.d3dDiffuseTexKey;
                        ds.texWidth    = asset.d3dDiffuseWidth;
                        ds.texHeight   = asset.d3dDiffuseHeight;
                        ds.rgba        = asset.d3dDiffuseRgba;
                        ds.alphaMul    = 1.0f;
                        ds.alphaCutoff = 0.1f;
                        ds.stencilRef  = sRef;
                        float const t  = illum ? 1.0f : ambientDivTint;
                        ds.tint[0]     = t;
                        ds.tint[1]     = t;
                        ds.tint[2]     = t;
                        ds.verts.reserve((cut.untouched.size() + cut.clipped.size()) / 4 * 6);
                        model::scope::packScopeLensClipTriangles(cut.untouched, localClip, ds.verts);
                        model::scope::packScopeLensClipTriangles(cut.clipped, localClip, ds.verts);
                        if (!ds.verts.empty()) {
                            (illum ? deferredReticlesIllum : deferredReticlesNonIllum).push_back(std::move(ds));
                        }
                        continue;
                    }
                    if (illum && player && light) {
                        BrightnessPair full; full.sky->mValue = 15; full.block->mValue = 15;
                        ActorShaderManager::setupShaderParameters(screen, player->getDimensionBlockSource(), full,
                            glm::vec4{1,1,1,1}, 1.f, false, *light, Vec2{1,1}, Vec4{0,0,0,0});
                    }
                    calls += drawWindowGroupMode(screen, asset, i, clip, divClipWin, twoSided, true, *material, texture, frame);
                    if (illum && player) {
                        model::setupHeldLighting(renderer, screen, context, *player);
                    }
                    continue;
                }
                auto const& mask = phase == model::scope::Part::Body ? frame.bodySubtractMask : empty;
                if (frame.merged && !mask.empty()) appendWindowGroup(asset, i, clip, mask, frame, batch, draws);
                else calls += drawWindowGroupMode(screen, asset, i, clip, mask, twoSided, false, *material, texture, frame);
            }
        if (frame.merged && !draws.empty()) calls += drawWindowBatch(screen, asset, std::move(batch), draws, twoSided, *material, texture, frame);
        if (deferredOut) {
            if (frame.aimProgress > 0.01f) {
                if (!ocularMaskSlots.empty()) {
                    if (!ringDepthSlot.verts.empty()) {
                        deferredOut->push_back(std::move(ringDepthSlot));
                    }
                    for (auto& ms : ocularMaskSlots) {
                        deferredOut->push_back(std::move(ms));
                    }
                }
                int const lightingMode = resourceKey ? resourceKey->lighting : 0;
                appendScopeLensD3D12Slots(asset, frame, clip, lightingMode, *deferredOut);
                for (auto& s : deferredReticlesNonIllum) {
                    if (!s.verts.empty()) deferredOut->push_back(std::move(s));
                }
                for (auto& s : deferredReticlesIllum) {
                    if (!s.verts.empty()) deferredOut->push_back(std::move(s));
                }
            }
        } else {
            std::vector<scopelens::DrawSlot> deferredReticles;
            deferredReticles.reserve(deferredReticlesNonIllum.size() + deferredReticlesIllum.size());
            for (auto& s : deferredReticlesNonIllum) deferredReticles.push_back(std::move(s));
            for (auto& s : deferredReticlesIllum) deferredReticles.push_back(std::move(s));
            calls += drawScopeLensOverlay(context, asset, frame, clip, std::move(deferredReticles));
        }
    } catch (...) { pop(matrix); throw; }
    pop(matrix); return calls;
}

bool ensureTextShowResources(IClientInstance& client) {
    if (textShowResources.failed) return false;
    auto group = client.getTextureGroup();
    if (!group) return false;
    if (textShowResources.owner.lock() == group && textShowResources.fontLocation && textShowResources.whiteLocation) {
        return true;
    }
    try {
        auto attachEmissiveMers = [&](BedrockTexture& baseTex, std::string const& basePath,
                                      std::unique_ptr<ResourceLocation>& mersLocOut) {
            std::array<uint8_t, 4> const mersPx{0, 254, 255, 0};
            mce::Image mers(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
            mers.mAlphaUsage = mce::AlphaUsage::Data;
            mers.setRawImage(mce::Blob(mersPx.data(), mersPx.size()));
            mersLocOut = std::make_unique<ResourceLocation>(Core::PathView(basePath + "_mer"), ResourceFileSystem::Raw);
            auto& mersTex = group->uploadTexture(*mersLocOut, cg::ImageBuffer(std::move(mers)));
            baseTex.mBedrockMERSTextureData = mersTex.mBedrockTextureData;
        };

        auto rgba = model::textshow::buildFontAtlasRgba();
        mce::Image fontImg(model::textshow::FontAtlasWidth, model::textshow::FontAtlasHeight,
            mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
        fontImg.mAlphaUsage = mce::AlphaUsage::Transparent;
        fontImg.setRawImage(mce::Blob(rgba.data(), rgba.size()));
        auto fontPath = fmt::format("tacz/runtime/{}/{}/textshow-font", resourceKey->world, resourceSerial);
        textShowResources.fontLocation = std::make_unique<ResourceLocation>(Core::PathView(fontPath), ResourceFileSystem::Raw);
        auto& fontTex = uploadGunImage(*group, *textShowResources.fontLocation, std::move(fontImg));
        attachEmissiveMers(fontTex, fontPath, textShowResources.fontMersLocation);
        textShowResources.fontTexture   = mce::TexturePtr(fontTex, *textShowResources.fontLocation, cg::TextureSetLayerType::Color);
        textShowResources.d3dFontTexKey = ++lensD3dTextureSerial;
        textShowResources.d3dFontRgba   = std::make_shared<std::vector<uint8_t> const>(std::move(rgba));

        std::array<uint8_t, 4> const whitePx{255, 255, 255, 255};
        mce::Image whiteImg(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
        whiteImg.mAlphaUsage = mce::AlphaUsage::Transparent;
        whiteImg.setRawImage(mce::Blob(whitePx.data(), whitePx.size()));
        auto whitePath = fmt::format("tacz/runtime/{}/{}/textshow-white", resourceKey->world, resourceSerial);
        textShowResources.whiteLocation = std::make_unique<ResourceLocation>(Core::PathView(whitePath), ResourceFileSystem::Raw);
        auto& whiteTex = uploadGunImage(*group, *textShowResources.whiteLocation, std::move(whiteImg));
        attachEmissiveMers(whiteTex, whitePath, textShowResources.whiteMersLocation);
        textShowResources.whiteTexture   = mce::TexturePtr(whiteTex, *textShowResources.whiteLocation, cg::TextureSetLayerType::Color);
        textShowResources.d3dWhiteTexKey = ++lensD3dTextureSerial;
        textShowResources.d3dWhiteRgba   = std::make_shared<std::vector<uint8_t> const>(whitePx.begin(), whitePx.end());
        textShowResources.owner = group;
        return true;
    } catch (std::exception const& e) {
        textShowResources.failed = true;
        logger().warn("[text-show] failed to upload procedural font/white textures: {}", e.what());
        return false;
    }
}

void updateRangefinder(LocalPlayer& player, pack::RangefinderConfig const& cfg, float progress,
    pack::ResourceId const& gunId, pack::GunData const& gunData, gun::InstalledAttachments const& attachments, float currentWorldFov) {
    uint64_t const world = shooter::worldToken();
    if (!world) {
        rangefinderState.reset();
        return;
    }
    if (rangefinderState.world != world || rangefinderState.gun != gunId) {
        rangefinderState.reset();
        rangefinderState.world = world;
        rangefinderState.gun = gunId;
    }
    int64_t const now = shellWallMillis();
    if (rangefinderState.lastUpdateMs != 0
        && now - rangefinderState.lastUpdateMs < static_cast<int64_t>(cfg.refreshTick) * 50
        && cfg.refreshTick == rangefinderState.lastRefreshTick) {
        return;
    }
    rangefinderState.lastUpdateMs = now;
    rangefinderState.lastRefreshTick = cfg.refreshTick;
    rangefinderState.impactColor = cfg.impactPredictionColor;
    rangefinderState.impactScale = cfg.impactPredictionScale;

    if (progress < 0.9f) {
        rangefinderState.text = "---";
        rangefinderState.hitEntity = false;
        rangefinderState.showImpactPrediction = false;
        return;
    }

    float const maxDist = cfg.maxDistance;
    Vec3 const eyeRaw = player.getEyePos();
    Vec3 const lookRaw = player.getViewVector(1.0f);
    glm::dvec3 const start{eyeRaw.x, eyeRaw.y, eyeRaw.z};
    glm::dvec3 const look{lookRaw.x, lookRaw.y, lookRaw.z};
    glm::dvec3 const end = start + look * static_cast<double>(maxDist);

    auto& region = player.getDimensionBlockSource();
    auto const blockHit = region.clip(
        Vec3{static_cast<float>(start.x), static_cast<float>(start.y), static_cast<float>(start.z)},
        Vec3{static_cast<float>(end.x), static_cast<float>(end.y), static_cast<float>(end.z)},
        false,
        ShapeType::Collision,
        static_cast<int>(maxDist) * 2 + 4,
        false,
        false,
        nullptr,
        [](BlockSource const&, Block const& block, bool) { return !block.isAir(); },
        false
    );
    double blockDistance = std::numeric_limits<double>::max();
    if (blockHit.mType == HitResultType::Tile) {
        glm::dvec3 const hitPt{blockHit.mPos.x, blockHit.mPos.y, blockHit.mPos.z};
        blockDistance = glm::length(hitPt - start);
    }

    constexpr double EntityXzExpand = 0.25;
    constexpr double EntityYExpand = 8.0;
    glm::dvec3 const minPt = glm::min(start, end) - glm::dvec3{EntityXzExpand, EntityYExpand, EntityXzExpand};
    glm::dvec3 const maxPt = glm::max(start, end) + glm::dvec3{EntityXzExpand, EntityYExpand, EntityXzExpand};
    AABB const scanBox{
        Vec3{static_cast<float>(minPt.x), static_cast<float>(minPt.y) - 2.5f, static_cast<float>(minPt.z)},
        Vec3{static_cast<float>(maxPt.x), static_cast<float>(maxPt.y), static_cast<float>(maxPt.z)}
    };

    // ClientLevel::getEntities misses synced mobs on BDS; enumerate runtime actors directly as in HitboxDebug.
    auto& level = player.getLevel();
    auto const localDim = player.getDimensionId();
    std::vector<Actor*> candidates;
    auto pushUnique = [&](Actor* actor) {
        if (!actor || actor == &player || actor->mRemoved || actor->getDimensionId() != localDim) return;
        if (!scanBox.intersects(actor->getAABB())) return;
        if (std::find(candidates.begin(), candidates.end(), actor) == candidates.end()) {
            candidates.push_back(actor);
        }
    };
    for (Actor* candidate : level.getRuntimeActorList()) pushUnique(candidate);
    level.forEachPlayer([&](Player& other) { pushUnique(&other); return true; });

    auto containsPoint = [](gun::Box const& b, glm::dvec3 const& p) {
        return p.x >= b.min.x && p.x <= b.max.x
            && p.y >= b.min.y && p.y <= b.max.y
            && p.z >= b.min.z && p.z <= b.max.z;
    };
    auto isSkippedRangefinderEntity = [](std::string const& typeName) {
        return typeName == "minecraft:item" || typeName == "tacz:bullet" || typeName == "minecraft:xp_orb"
            || typeName == "minecraft:arrow" || typeName == "minecraft:thrown_trident"
            || typeName == "minecraft:snowball" || typeName == "minecraft:egg"
            || typeName == "minecraft:ender_pearl" || typeName == "minecraft:falling_block"
            || typeName == "minecraft:area_effect_cloud";
    };

    double closestEntityDist = std::min(static_cast<double>(maxDist), blockDistance);
    bool foundEntity = false;
    for (Actor* candidate : candidates) {
        if (!candidate->isAlive() || candidate->isDead() || candidate->isSpectator()) continue;
        std::string const& typeName = candidate->getTypeName();
        if (isSkippedRangefinderEntity(typeName)) continue;
        AABB const& rawBb = candidate->getAABB();
        glm::dvec3  boxMin{rawBb.min.x, rawBb.min.y, rawBb.min.z};
        glm::dvec3  boxMax{rawBb.max.x, rawBb.max.y, rawBb.max.z};
        if (typeName == "tacz:target_minecart") {
            double const cx = (boxMin.x + boxMax.x) * 0.5;
            double const cz = (boxMin.z + boxMax.z) * 0.5;
            boxMin          = {cx - 0.375, boxMin.y, cz - 0.375};
            boxMax          = {cx + 0.375, boxMin.y + 2.4, cz + 0.375};
        }
        gun::Box expanded{
            boxMin - glm::dvec3{EntityXzExpand, EntityYExpand, EntityXzExpand},
            boxMax + glm::dvec3{EntityXzExpand, EntityYExpand, EntityXzExpand}
        };
        std::optional<glm::dvec3> hit = containsPoint(expanded, start)
            ? std::optional<glm::dvec3>{start}
            : gun::clip(expanded, start, end);
        if (hit) {
            double const dist = glm::length(*hit - start);
            if (dist <= closestEntityDist) {
                closestEntityDist = dist;
                foundEntity = true;
            }
        }
    }

    if (foundEntity) {
        rangefinderState.hitEntity = true;
        rangefinderState.hitDistance = closestEntityDist;
        rangefinderState.text = model::textshow::formatRangefinderDistance(closestEntityDist, maxDist);
        rangefinderState.showImpactPrediction = false;
        if (cfg.showImpactPrediction && closestEntityDist > 0.0) {
            auto const shot = pack::attachmentShot(
                TaczMod::getInstance().gunPacks(), gunData, attachments, std::nullopt);
            float const speedMult = static_cast<float>(
                std::max(0.01, config::activeServerConfig().globalBulletSpeedModifier) / gun::GlobalBulletSpeedModifier
            );
            float const speedPerTick = static_cast<float>(shot.speedPerTick) * speedMult;
            if (speedPerTick > 0.0f) {
                double const drop = model::textshow::calculateBallisticDrop(
                    closestEntityDist, look.y, speedPerTick, gunData.bullet.gravity, gunData.bullet.friction);
                if (auto proj = model::textshow::computeImpactProjectionY(closestEntityDist, drop, currentWorldFov)) {
                    rangefinderState.impactProjectionY = *proj;
                    rangefinderState.showImpactPrediction = true;
                    if (textShowResources.loggedLockSerial != resourceSerial) {
                        textShowResources.loggedLockSerial = resourceSerial;
                        logger().info("[rangefinder] entity lock dist={:.2f} speedPerTick={:.2f} drop={:.4f} projY={:.4f}",
                            closestEntityDist, speedPerTick, drop, *proj);
                    }
                }
            }
        }
    } else if (blockDistance != std::numeric_limits<double>::max()) {
        rangefinderState.hitEntity = false;
        rangefinderState.hitDistance = blockDistance;
        rangefinderState.text = model::textshow::formatRangefinderDistance(blockDistance, maxDist);
        rangefinderState.showImpactPrediction = false;
    } else {
        rangefinderState.text = "---";
        rangefinderState.hitEntity = false;
        rangefinderState.showImpactPrediction = false;
    }
}

mce::MaterialPtr const* laserAdditiveMaterial(int lighting);

GunVisual::DynamicGroupMesh buildColoredMesh(ScreenContext& screen,
    std::span<model::textshow::GlyphVertex const> vertices, int textLight, int lighting, char const* label) {
    GunVisual::DynamicGroupMesh out;
    if (vertices.empty()) return out;
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(vertices.size() * 2), false);
    uint8_t const lv = static_cast<uint8_t>(std::clamp(textLight, 0, 15));
    glm::vec2 const lightUv{0.f, static_cast<float>((lv << 4) | lv) / 65535.f};
    auto emit = [&](model::textshow::GlyphVertex const& v) {
        batch.color(v.color.r, v.color.g, v.color.b, v.color.a);
        batch.mNextUV[0] = v.vertex.uv;
        batch.mNextUV[1] = lightUv;
        batch.mNextNormal = glm::vec4(0.f, 1.f, 0.f, 0.f);
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.vertex.pos.x, v.vertex.pos.y, v.vertex.pos.z);
    };
    for (size_t q = 0; q + 4 <= vertices.size(); q += 4) {
        for (size_t k = 0; k < 4; ++k) emit(vertices[q + k]);
        for (size_t k = 4; k-- > 0;) emit(vertices[q + k]);
    }
    static_assert(static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::NormalsAndTangents) == 1);
    // Do NOT set UVBias (bit 2): drawTextShowsAndPrediction renders through entity_alphatest (RTX) or
    // MeshFallbackForwardPBR (Deferred without isDrawingMovingBlock), neither of which decodes UVBias.
    // Leaving UVBias on shifts quad-min UVs by +0.5 and halves quad-max UVs, compressing half the font
    // atlas backwards into every glyph quad.
    auto const fields = lighting != 0
        ? SupplementaryFieldAutoGenerationMode::NormalsAndTangents
        : SupplementaryFieldAutoGenerationMode::None;
    auto mesh = batch.end(Tessellator::UploadMode::Buffered, label, fields);
    if (mesh.isValid()) {
        out.mesh  = std::make_unique<mce::Mesh>(std::move(mesh));
        out.count = static_cast<uint>(vertices.size() * 2);
    }
    return out;
}

uint64_t hashTextShowKey(std::string_view boneName, int textLight, std::string_view resolved) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint8_t b) {
        h ^= b;
        h *= 1099511628211ull;
    };
    for (char c : boneName) mix(static_cast<uint8_t>(c));
    mix(0xff);
    mix(static_cast<uint8_t>(textLight & 0xff));
    for (char c : resolved) mix(static_cast<uint8_t>(c));
    return h;
}

void renderColoredVertices(ScreenContext& screen, mce::MaterialPtr const& material, TextureVariant const& texture,
    std::span<model::textshow::GlyphVertex const> vertices, int textLight, int lighting, char const* label) {
    auto built = buildColoredMesh(screen, vertices, textLight, lighting, label);
    if (built.mesh && built.mesh->isValid() && built.count > 0) {
        built.mesh->renderMesh(screen, material, texture, 0, built.count, OffscreenCaptureDescription{}, nullptr);
    }
}

void drawTextShowsAndPrediction(ItemInHandRenderer& renderer, BaseActorRenderContext& context, LocalPlayer& player,
    GunVisual const& ownerVisual, glm::mat4 const& ownerMount, anim::Snapshot const& pose, pack::GunData const& gunData,
    nbt::GunItemState const* heldGunState, float aimProgress, int materialIndex, ScopeFrame const* scope,
    std::vector<scopelens::DrawSlot>* deferredScopeSlots = nullptr) {
    int const lighting = resourceKey ? resourceKey->lighting : 0;
    bool const isRtx = (lighting == 1);
    bool const predictionCandidate = ownerVisual.impactPredictionBone >= 0
        && rangefinderState.showImpactPrediction
        && aimProgress >= 0.9f
        && rangefinderState.lastUpdateMs != 0;
    if (ownerVisual.textShows.empty() && !predictionCandidate) return;
    auto& client = context.mClientInstance;
    if (!ensureTextShowResources(client)) return;
    int const cutout = materialIndex == 7 ? 6 : materialIndex;
    auto* mat = gunMaterial(cutout, renderer, client);
    auto* light = client.getLightTexture();
    if (!mat || !light) return;

    auto& screen = context.mScreenContext;
    auto const& packs = TaczMod::getInstance().gunPacks();
    std::string const locale = getI18n().getCurrentLanguage()->getFullLanguageCode();
    auto const installed = heldGunState ? heldGunState->attachments : gun::InstalledAttachments{};
    float const worldFov = aim::worldRenderFov().value_or(screen.camera.mFov);
    auto const projection = screen.camera.projectionMatrixStack->top()._m.get();
    auto const view = screen.camera.viewMatrixStack->top()._m.get();

    bool changedLighting = false;
    auto setupTextLight = [&](int textLight) {
        BrightnessPair pair;
        uint8_t const lv = static_cast<uint8_t>(std::clamp(textLight, 0, 15));
        pair.sky->mValue = lv;
        pair.block->mValue = lv;
        ActorShaderManager::setupShaderParameters(screen, player.getDimensionBlockSource(), pair,
            glm::vec4{1,1,1,1}, 1.f, lv >= 15, *light, Vec2{1,1}, Vec4{0,0,0,0});
        changedLighting = true;
    };

    auto const& drawFrame = ownerVisual.scopeDrawFrame();
    for (auto const& [boneName, cfg] : ownerVisual.textShows) {
        int const bone = ownerVisual.model.find(boneName);
        if (bone < 0 || !drawFrame.parentVisible[bone]) continue;
        if (cfg.rangefinder) {
            updateRangefinder(player, *cfg.rangefinder, aimProgress, *pose.gun, gunData, installed, worldFov);
        }
        model::textshow::TextShowContext ctx{
            pose.ammoCount,
            player.getRealName(),
            rangefinderState.text
        };
        std::string const resolved = model::textshow::resolveTextShowString(packs, cfg.textKey, locale, ctx);
        if (resolved.empty()) continue;

        auto glyphs = model::textshow::buildTextShowVertices(resolved, cfg);
        if (glyphs.empty()) continue;

        glm::mat4 const boneLocal = ownerMount * drawFrame.world[bone];
        if (scope) {
            if (auto divSlot = model::scope::divisionSlot(ownerVisual.model, bone)) {
                size_t const idx = static_cast<size_t>(*divSlot);
                if (idx >= scope->lensWindowPolys.size()) continue;
                bool const    isMag  = idx < scope->ocularIsScope.size() && scope->ocularIsScope[idx] != 0;
                uint8_t const sRef   = (deferredScopeSlots && !isRtx && isMag && idx < scope->d3dSlotStencilRef.size())
                                         ? scope->d3dSlotStencilRef[idx]
                                         : 0;
                auto const&   divWin = (sRef != 0 && idx < scope->ocularWindowPolys.size())
                                         ? scope->ocularWindowPolys[idx]
                                         : scope->lensWindowPolys[idx];
                if (divWin.empty()) continue;
                if (isRtx) {
                    if (isMag && (idx >= scope->rtxMagnifiedOpen.size() || !scope->rtxMagnifiedOpen[idx])) continue;
                }
                glm::mat4 const clipFromBone = scope->clipFromGun * boneLocal;
                if (deferredScopeSlots && !isRtx && isMag
                    && textShowResources.d3dFontRgba && textShowResources.d3dFontTexKey != 0) {
                    float const lightMul = 0.06f + 0.94f * (static_cast<float>(std::clamp(cfg.textLight, 0, 15)) / 15.0f);
                    for (size_t i = 0; i < glyphs.size();) {
                        glm::vec4 const runColor = glyphs[i].color;
                        std::vector<model::Vertex> runVerts;
                        while (i < glyphs.size() && glyphs[i].color == runColor) {
                            runVerts.push_back(glyphs[i].vertex);
                            ++i;
                        }
                        auto const cut = model::scope::clipInside(runVerts, clipFromBone, divWin);
                        scopelens::DrawSlot ds;
                        ds.mode        = scopelens::DrawMode::ReticleAlpha;
                        ds.texFormat   = scopelens::TexFormat::Rgba8;
                        ds.textureKey  = textShowResources.d3dFontTexKey;
                        ds.texWidth    = static_cast<uint32_t>(model::textshow::FontAtlasWidth);
                        ds.texHeight   = static_cast<uint32_t>(model::textshow::FontAtlasHeight);
                        ds.rgba        = textShowResources.d3dFontRgba;
                        ds.tint[0]     = runColor.r * lightMul;
                        ds.tint[1]     = runColor.g * lightMul;
                        ds.tint[2]     = runColor.b * lightMul;
                        ds.alphaMul    = runColor.a;
                        ds.alphaCutoff = 0.05f;
                        ds.stencilRef  = sRef;
                        ds.verts.reserve((cut.untouched.size() + cut.clipped.size()) / 4 * 6);
                        model::scope::packScopeLensClipTriangles(cut.untouched, clipFromBone, ds.verts);
                        model::scope::packScopeLensClipTriangles(cut.clipped, clipFromBone, ds.verts);
                        if (!ds.verts.empty()) {
                            deferredScopeSlots->push_back(std::move(ds));
                        }
                    }
                    continue;
                }
                std::vector<model::textshow::GlyphVertex> clippedGlyphs;
                // Clip each uniform-color run preserving vertex colors
                for (size_t i = 0; i < glyphs.size();) {
                    glm::vec4 const runColor = glyphs[i].color;
                    std::vector<model::Vertex> runVerts;
                    while (i < glyphs.size() && glyphs[i].color == runColor) {
                        runVerts.push_back(glyphs[i].vertex);
                        ++i;
                    }
                    auto cut = model::scope::clipInside(runVerts, clipFromBone, divWin);
                    for (auto const& v : cut.clipped) {
                        clippedGlyphs.push_back({v, runColor});
                    }
                }
                if (clippedGlyphs.empty()) continue;
                if (!isRtx) glyphs = std::move(clippedGlyphs);
            } else if (deferredScopeSlots && !isRtx && textShowResources.d3dFontRgba && textShowResources.d3dFontTexKey != 0) {
                // Scope attachment TextShows parented to scope_body that physically sit inside the
                // ocular opening (e.g. scope_xm157 rangefinder) must be deferred past PSOpticalLens so
                // lens tint and NVG/NVW do not darken or dye the readout. External turret text stays 3D.
                glm::mat4 const clipFromBone = scope->clipFromGun * boneLocal;
                float const     lightMul     = 0.06f + 0.94f * (static_cast<float>(std::clamp(cfg.textLight, 0, 15)) / 15.0f);
                for (size_t s = 0; s < scope->ocularWindowPolys.size(); ++s) {
                    if (s >= scope->ocularIsScope.size() || !scope->ocularIsScope[s]) continue;
                    uint8_t const sRef    = (s < scope->d3dSlotStencilRef.size()) ? scope->d3dSlotStencilRef[s] : 0;
                    auto const&   clipWin = (sRef != 0)
                                              ? scope->ocularWindowPolys[s]
                                              : (s < scope->lensWindowPolys.size() ? scope->lensWindowPolys[s] : scope->ocularWindowPolys[s]);
                    if (clipWin.empty()) continue;
                    bool deferredAny = false;
                    std::vector<model::textshow::GlyphVertex> outsideGlyphs;
                    for (size_t i = 0; i < glyphs.size();) {
                        glm::vec4 const runColor = glyphs[i].color;
                        std::vector<model::Vertex> runVerts;
                        while (i < glyphs.size() && glyphs[i].color == runColor) {
                            runVerts.push_back(glyphs[i].vertex);
                            ++i;
                        }
                        bool       deferredThisRun = false;
                        auto const cut             = model::scope::clipInside(runVerts, clipFromBone, clipWin);
                        if (!cut.untouched.empty() || !cut.clipped.empty()) {
                            scopelens::DrawSlot ds;
                            ds.mode        = scopelens::DrawMode::ReticleAlpha;
                            ds.texFormat   = scopelens::TexFormat::Rgba8;
                            ds.textureKey  = textShowResources.d3dFontTexKey;
                            ds.texWidth    = static_cast<uint32_t>(model::textshow::FontAtlasWidth);
                            ds.texHeight   = static_cast<uint32_t>(model::textshow::FontAtlasHeight);
                            ds.rgba        = textShowResources.d3dFontRgba;
                            ds.tint[0]     = runColor.r * lightMul;
                            ds.tint[1]     = runColor.g * lightMul;
                            ds.tint[2]     = runColor.b * lightMul;
                            ds.alphaMul    = runColor.a;
                            ds.alphaCutoff = 0.05f;
                            ds.stencilRef  = sRef;
                            ds.verts.reserve((cut.untouched.size() + cut.clipped.size()) / 4 * 6);
                            model::scope::packScopeLensClipTriangles(cut.untouched, clipFromBone, ds.verts);
                            model::scope::packScopeLensClipTriangles(cut.clipped, clipFromBone, ds.verts);
                            if (!ds.verts.empty()) {
                                deferredScopeSlots->push_back(std::move(ds));
                                deferredThisRun = true;
                                deferredAny     = true;
                            }
                        }
                        if (deferredThisRun) {
                            auto const sub = model::scope::subtract(runVerts, clipFromBone, clipWin);
                            for (auto const& v : sub.untouched) outsideGlyphs.push_back({v, runColor});
                            for (auto const& v : sub.clipped) outsideGlyphs.push_back({v, runColor});
                        } else {
                            for (auto const& v : runVerts) outsideGlyphs.push_back({v, runColor});
                        }
                    }
                    if (deferredAny) {
                        glyphs = std::move(outsideGlyphs);
                        if (glyphs.empty()) break;
                    }
                }
                if (glyphs.empty()) continue;
            }
        }

        setupTextLight(cfg.textLight);
        struct RestoreShaderColor {
            ShaderColor&     target;
            mce::Color const prev;
            bool const       prevDirty;
            ~RestoreShaderColor() {
                target.color = prev;
                target.dirty = prevDirty;
            }
        } const restoreTextColor{screen.currentShaderColor, screen.currentShaderColor.color, screen.currentShaderColor.dirty};
        screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
        screen.currentShaderColor.dirty = true;
        auto m = screen.camera.worldMatrixStack->push(false);
        m.stack->_isDirty = true;
        m.mat->_m = m.mat->_m.get() * boneLocal;
        try {
            if (isRtx) {
                uint64_t const cacheId = hashTextShowKey(boneName, cfg.textLight, resolved);
                auto it = textShowResources.rtxTextMeshes.find(cacheId);
                if (it == textShowResources.rtxTextMeshes.end()) {
                    if (textShowResources.rtxTextMeshes.size() >= 256) {
                        for (auto& [k, oldMesh] : textShowResources.rtxTextMeshes) retireDynamicMesh(oldMesh);
                        textShowResources.rtxTextMeshes.clear();
                    }
                    it = textShowResources.rtxTextMeshes.emplace(
                        cacheId, buildColoredMesh(screen, glyphs, cfg.textLight, lighting, "tacz text_show")
                    ).first;
                }
                if (it->second.mesh && it->second.mesh->isValid() && it->second.count > 0) {
                    it->second.mesh->renderMesh(
                        screen, *mat, textShowResources.fontTexture, 0, it->second.count, OffscreenCaptureDescription{}, nullptr
                    );
                }
            } else {
                renderColoredVertices(screen, *mat, textShowResources.fontTexture, glyphs, cfg.textLight, lighting, "tacz text_show");
            }
        } catch (...) { pop(m); if (changedLighting) model::setupHeldLighting(renderer, screen, context, player); throw; }
        pop(m);
    }

    int64_t const predNow = shellWallMillis();
    bool const predictionValid = ownerVisual.impactPredictionBone >= 0
        && rangefinderState.showImpactPrediction
        && aimProgress >= 0.9f
        && rangefinderState.lastUpdateMs != 0
        && (predNow - rangefinderState.lastUpdateMs) <= static_cast<int64_t>(rangefinderState.lastRefreshTick + 1) * 50
        && drawFrame.parentVisible[ownerVisual.impactPredictionBone];
    if (predictionValid) {
        int const bone = ownerVisual.impactPredictionBone;
        glm::mat4 const boneLocal = ownerMount * drawFrame.world[bone];
        auto m = screen.camera.worldMatrixStack->push(false);
        m.stack->_isDirty = true;
        m.mat->_m = m.mat->_m.get() * boneLocal;
        try {
            glm::mat4 const mvp = projection * view * m.mat->_m.get();
            glm::vec4 const c0 = mvp * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            constexpr float step = model::textshow::ModelTextScale;
            glm::vec4 const c1 = mvp * glm::vec4(0.0f, step, 0.0f, 1.0f);
            float yOffset = rangefinderState.impactProjectionY * model::textshow::FallbackPredictionHalfHeight;
            if (c0.w > 1e-4f && c1.w > 1e-4f) {
                float const ndc0 = c0.y / c0.w;
                float const ndc1 = c1.y / c1.w;
                float const ndcPerPx = ndc1 - ndc0;
                if (std::isfinite(ndc0) && std::isfinite(ndc1) && std::abs(ndcPerPx) > 1e-5f) {
                    yOffset = std::clamp((-rangefinderState.impactProjectionY - ndc0) / ndcPerPx, -1000.0f, 1000.0f);
                }
            }
            auto boxQuads = model::textshow::buildImpactPredictionQuads(yOffset, rangefinderState.impactScale);
            bool          skipBox            = false;
            bool          deferBoxToD3D12    = false;
            uint8_t       deferredBoxStencil = 0;
            std::vector<model::scope::ScopeLensClipVertex> deferredBoxVerts;
            if (scope) {
                if (auto divSlot = model::scope::divisionSlot(ownerVisual.model, bone)) {
                    size_t const idx = static_cast<size_t>(*divSlot);
                    if (idx >= scope->lensWindowPolys.size()) {
                        skipBox = true;
                    } else {
                        bool const    isScopeSlot = idx < scope->ocularIsScope.size() && scope->ocularIsScope[idx] != 0;
                        uint8_t const sRef        = (deferredScopeSlots && !isRtx && isScopeSlot && idx < scope->d3dSlotStencilRef.size())
                                                      ? scope->d3dSlotStencilRef[idx]
                                                      : 0;
                        auto const&   boxWin      = (sRef != 0 && idx < scope->ocularWindowPolys.size())
                                                      ? scope->ocularWindowPolys[idx]
                                                      : scope->lensWindowPolys[idx];
                        if (boxWin.empty()) {
                            skipBox = true;
                        } else {
                            glm::mat4 const clipFromBox = scope->clipFromGun * boneLocal;
                            auto            cut         = model::scope::clipInside(boxQuads, clipFromBox, boxWin);
                            if (deferredScopeSlots && !isRtx && isScopeSlot
                                && textShowResources.d3dWhiteRgba && textShowResources.d3dWhiteTexKey != 0) {
                                deferBoxToD3D12    = true;
                                deferredBoxStencil = sRef;
                                deferredBoxVerts.reserve((cut.untouched.size() + cut.clipped.size()) / 4 * 6);
                                model::scope::packScopeLensClipTriangles(cut.untouched, clipFromBox, deferredBoxVerts);
                                model::scope::packScopeLensClipTriangles(cut.clipped, clipFromBox, deferredBoxVerts);
                            } else if (cut.clipped.empty()) {
                                skipBox = true;
                            } else if (!isRtx) {
                                boxQuads = std::move(cut.clipped);
                            }
                        }
                    }
                }
            }
            if (deferBoxToD3D12) {
                if (!deferredBoxVerts.empty()) {
                    uint32_t const c = rangefinderState.impactColor;
                    scopelens::DrawSlot ds;
                    ds.mode        = scopelens::DrawMode::ReticleAlpha;
                    ds.texFormat   = scopelens::TexFormat::Rgba8;
                    ds.textureKey  = textShowResources.d3dWhiteTexKey;
                    ds.texWidth    = 1;
                    ds.texHeight   = 1;
                    ds.rgba        = textShowResources.d3dWhiteRgba;
                    ds.tint[0]     = static_cast<float>((c >> 16) & 0xFFu) / 255.0f;
                    ds.tint[1]     = static_cast<float>((c >> 8) & 0xFFu) / 255.0f;
                    ds.tint[2]     = static_cast<float>(c & 0xFFu) / 255.0f;
                    ds.alphaMul    = static_cast<float>((c >> 24) & 0xFFu) / 255.0f;
                    ds.alphaCutoff = 0.01f;
                    ds.stencilRef  = deferredBoxStencil;
                    ds.verts       = std::move(deferredBoxVerts);
                    deferredScopeSlots->push_back(std::move(ds));
                }
            } else if (!skipBox && !boxQuads.empty()) {
                uint32_t const c = rangefinderState.impactColor;
                glm::vec4 const col{
                    static_cast<float>((c >> 16) & 0xFFu) / 255.0f,
                    static_cast<float>((c >> 8) & 0xFFu) / 255.0f,
                    static_cast<float>(c & 0xFFu) / 255.0f,
                    static_cast<float>((c >> 24) & 0xFFu) / 255.0f
                };
                auto const* boxMat = model::laser::usesAdditiveMaterial(lighting)
                    ? laserAdditiveMaterial(lighting) : nullptr;
                if (!boxMat) boxMat = mat;
                setupTextLight(15);
                struct RestoreShaderColor {
                    ShaderColor& target;
                    mce::Color   prev;
                    ~RestoreShaderColor() {
                        target.color = prev;
                        target.dirty = true;
                    }
                } const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
                screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                screen.currentShaderColor.dirty = true;
                if (isRtx) {
                    if (!textShowResources.rtxPredMesh.mesh || textShowResources.rtxPredColor != c
                        || textShowResources.rtxPredScale != rangefinderState.impactScale) {
                        retireDynamicMesh(textShowResources.rtxPredMesh);
                        auto unitQuads = model::textshow::buildImpactPredictionQuads(0.f, rangefinderState.impactScale);
                        std::vector<model::textshow::GlyphVertex> unitColored;
                        unitColored.reserve(unitQuads.size());
                        for (auto const& v : unitQuads) unitColored.push_back({v, col});
                        textShowResources.rtxPredMesh = buildColoredMesh(screen, unitColored, 15, lighting, "tacz xm157 box");
                        textShowResources.rtxPredColor = c;
                        textShowResources.rtxPredScale = rangefinderState.impactScale;
                    }
                    if (textShowResources.rtxPredMesh.mesh && textShowResources.rtxPredMesh.mesh->isValid()
                        && textShowResources.rtxPredMesh.count > 0) {
                        m.mat->_m = glm::translate(m.mat->_m.get(), glm::vec3(0.f, yOffset * model::textshow::ModelTextScale, 0.f));
                        textShowResources.rtxPredMesh.mesh->renderMesh(
                            screen, *boxMat, textShowResources.whiteTexture, 0, textShowResources.rtxPredMesh.count,
                            OffscreenCaptureDescription{}, nullptr
                        );
                    }
                } else {
                    std::vector<model::textshow::GlyphVertex> colored;
                    colored.reserve(boxQuads.size());
                    for (auto const& v : boxQuads) colored.push_back({v, col});
                    renderColoredVertices(screen, *boxMat, textShowResources.whiteTexture, colored, 15, lighting, "tacz xm157 box");
                }
            }
        } catch (...) { pop(m); if (changedLighting) model::setupHeldLighting(renderer, screen, context, player); throw; }
        pop(m);
    }

    if (changedLighting) {
        model::setupHeldLighting(renderer, screen, context, player);
    }
}

size_t drawAttachments(ItemInHandRenderer& renderer,BaseActorRenderContext& context,GunVisual& gun,
    anim::Snapshot const& pose,int path,bool twoSided,int materialIndex,bool alphaCompatibility,
    bool scopeDrawn=false,ScopeFrame* scope=nullptr,int lighting=0) {
    auto& screen=context.mScreenContext;
    size_t calls=0;
    // Same held material resolver and actor-local lighting as the gun on all backends.
    // Java AttachmentRender always requests cutout, including on a translucent gun.
    auto cutout=materialIndex==7 ? 6 : materialIndex;
    auto* material=gunMaterial(cutout,renderer,context.mClientInstance);
    if (!material) return 0;
    bool const clipWithScope = (lighting != 1 && scope && !scope->gunSubtractMask.empty());
    bool const useRigid = (path != 0 || clipWithScope);
    auto drawMesh=[&](GunVisual& asset,pack::ResourceId const& id,glm::mat4 const& placement) {
        try {
            if (!useRigid) {
                if (!asset.mesh || asset.meshTwoSided!=twoSided) buildMesh(screen,asset,twoSided);
                if (!asset.mesh->isValid()) throw std::runtime_error("invalid attachment GPU mesh");
            } else {
                ensureRigidMeshes(screen,asset,twoSided);
                for (auto const& group:asset.rigidMeshes[twoSided ? 1 : 0])
                    if (!group->mesh || !group->mesh->isValid()) throw std::runtime_error("invalid attachment GPU group");
            }
        } catch (std::exception const& e) {
            asset.failed=true;
            logger().warn("[attachment-unavailable] id={} {}; no substitute mesh (once per resource scope)",id.toString(),e.what());
            return;
        }
        auto const& texture=(cutout==4 || cutout==5) ? TextureVariant{}
            : alphaCompatibility ? asset.cutoutTexture : asset.texture;
        auto matrix=screen.camera.worldMatrixStack->push(false);
        matrix.stack->_isDirty=true;
        matrix.mat->_m=matrix.mat->_m.get()*placement;
        try {
            if (!useRigid) {
                asset.mesh->renderMesh(screen,*material,texture,0,asset.vertexCount,OffscreenCaptureDescription{},nullptr);
                ++calls; ++counters.draws;
            } else if (clipWithScope) {
                auto const& meshes=asset.rigidMeshes[twoSided ? 1 : 0];
                glm::mat4 const attClip=scope->clipFromGun*placement;
                for (size_t i=0;i<asset.rigid.groups.size();++i) {
                    if (!meshes[i]->mesh->isValid()) continue;
                    calls+=drawWindowGroupMode(screen,asset,i,attClip,scope->gunSubtractMask,twoSided,false,*material,texture,*scope);
                }
            } else {
                auto const& meshes=asset.rigidMeshes[twoSided ? 1 : 0];
                for (size_t i=0;i<asset.rigid.groups.size();++i) {
                    auto const& group=asset.rigid.groups[i];
                    if (!meshes[i]->mesh->isValid()) continue;
                    if (drawRigidGroup(screen, asset.frame, group.bone, *meshes[i], *material, texture, &asset, twoSided, false)) {
                        ++calls; ++counters.draws;
                    }
                }
            }
        } catch (...) { pop(matrix); throw; }
        pop(matrix);
    };
    for (size_t slot=0;slot<pose.attachments.size();++slot) {
        if (!pose.attachments[slot]) continue;
        auto locator=std::string(gun::AttachmentTypes[slot].serialized)+"_pos";
        int bone=gun.model.find(locator);
        if (bone<0) {
            if (!gun.attachmentLocatorWarnings[slot]) logger().warn("[attachment-unavailable] gun={} locator={} missing; no guessed placement",pose.gun->toString(),locator);
            gun.attachmentLocatorWarnings[slot]=true;
            continue;
        }
        if (!gun.frame.parentVisible[bone]) continue;
        auto const& locatorWorld=gun.frame.world[bone];
        auto* adapter=pose.slotAdapters[slot] ? slotAdapterVisualFor(context.mClientInstance,*pose.slotAdapters[slot]) : nullptr;
        if (adapter) drawMesh(*adapter,*pose.slotAdapters[slot],model::attachmentPlacement(locatorWorld));
        if (slot==0 && scopeDrawn) continue;
        auto* asset=attachmentVisualFor(context.mClientInstance,*pose.attachments[slot]);
        if (asset && !asset->vertices.empty()) drawMesh(*asset,*pose.attachments[slot],
            model::attachmentPlacement(locatorWorld,adapter ? adapter->mountOffset : std::nullopt));
    }
    return calls;
}

mce::MaterialPtr const* laserAdditiveMaterial(int lighting) {
    auto& material = laserResources.additiveMaterial;
    bool firstLookup = !material;
    if (firstLookup) {
        material.emplace(mce::RenderMaterialGroup::switchable(), HashedString{model::laser::AdditiveMaterial});
    }
    auto* info = material->mRenderMaterialInfoPtr.get();
    auto* native = info ? info->mPtr.get() : nullptr;
    if (firstLookup) {
        if (native) {
            logger().info("[laser-material] material={} src={} dst={} blend={} depthWrite={} backend={}",
                native->mFullMaterialName.get(), static_cast<int>(native->blendStateDescription->blendSource),
                static_cast<int>(native->blendStateDescription->blendDestination), native->blendStateDescription->enableBlend,
                static_cast<int>(native->depthStencilStateDescription->depthWriteMask), lighting);
        } else {
            logger().warn("[laser-material] material={} group={} backend={} unresolved",
                model::laser::AdditiveMaterial, model::laser::AdditiveMaterialGroupName, lighting);
        }
    }
    return native ? &*material : nullptr;
}

void uploadLaserTexture(IClientInstance& client) {
    auto png = TaczMod::getInstance().gunPacks().readFile(
        "assets/tacz/textures/entity/beam.png", pack::ResourceLookup::Direct);
    if (!png || png->size() > std::numeric_limits<int>::max()) throw std::runtime_error("missing or oversized beam PNG");
    int width = 0, height = 0, channels = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(reinterpret_cast<stbi_uc const*>(png->data()), static_cast<int>(png->size()),
            &width, &height, &channels, 4), stbi_image_free);
    if (!pixels) throw std::runtime_error("invalid beam PNG");
    mce::Image image(static_cast<uint32_t>(width), static_cast<uint32_t>(height), mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
    image.mAlphaUsage = mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(pixels.get(), static_cast<size_t>(width) * height * 4));

    auto group = client.getTextureGroup();
    if (!group) throw std::runtime_error("beam texture group unavailable");
    auto name = fmt::format("tacz/runtime/{}/{}/laser-beam", resourceKey->world, resourceSerial);
    auto location = std::make_unique<ResourceLocation>(Core::PathView(name), ResourceFileSystem::Raw);
    auto& texture = uploadGunImage(*group, *location, std::move(image));
    // Deferred / ARKE reads PBR emissiveness from mBedrockMERSTextureData (channel G).
    std::array<uint8_t, 4> const mersPx{0, 254, 255, 0};
    mce::Image mers(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
    mers.mAlphaUsage = mce::AlphaUsage::Data;
    mers.setRawImage(mce::Blob(mersPx.data(), mersPx.size()));
    auto mersLocation = std::make_unique<ResourceLocation>(Core::PathView(name + "_mer"), ResourceFileSystem::Raw);
    auto& mersTex = group->uploadTexture(*mersLocation, cg::ImageBuffer(std::move(mers)));
    texture.mBedrockMERSTextureData = mersTex.mBedrockTextureData;
    laserResources.owner = group;
    laserResources.location = std::move(location);
    laserResources.mersLocation = std::move(mersLocation);
    laserResources.texture = mce::TexturePtr(texture, *laserResources.location, cg::TextureSetLayerType::Color);
}

mce::Mesh const& laserMesh(ScreenContext& screen, int color, bool fadeOut) {
    auto key = std::pair{static_cast<uint32_t>(gun::laser::rgb(color)), fadeOut};
    auto& meshes = laserResources.meshes;
    auto cached = std::find_if(meshes.begin(), meshes.end(), [&](auto const& entry) { return entry.key == key; });
    if (cached != meshes.end()) {
        meshes.splice(meshes.begin(), meshes, cached);
        return meshes.front().mesh;
    }

    auto vertices = model::laser::unitBeamVertices(fadeOut);
    auto rgb = model::laser::normalizedRgb(color);
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(vertices.size()), false);
    for (auto const& v : vertices) {
        batch.color(rgb.r, rgb.g, rgb.b, v.alpha);
        batch.mNextUV[0] = v.uv;
        batch.mNextUV[1] = model::ammo::lightUV(15);
        batch.mNextNormal = glm::vec4(v.normal, 0);
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    constexpr auto fields = static_cast<SupplementaryFieldAutoGenerationMode>(3);
    auto mesh = batch.end(Tessellator::UploadMode::Buffered, "tacz laser beam", fields);
    if (!mesh.isValid() || mesh.mMeshData->mTangents->size() != vertices.size()) {
        throw std::runtime_error("invalid beam mesh or tangents");
    }
    meshes.emplace_front(key, std::move(mesh));
    constexpr size_t MeshLimit = 24;
    if (meshes.size() > MeshLimit) meshes.pop_back();
    return meshes.front().mesh;
}

struct LaserPreview {
    std::optional<int> gun;
    std::array<std::optional<int>, gun::RenderAttachmentSlots> attachments{};
};

std::unique_ptr<mce::Mesh> uploadClippedLaserMesh(
    ScreenContext&                 screen,
    std::span<model::Vertex const> quads,
    int                            color,
    bool                           fadeOut,
    uint&                          uploadedCount,
    int                            sky = 15
) {
    auto filtered = filterNonDegenerateQuads(quads);
    uploadedCount = static_cast<uint>(filtered.size());
    if (filtered.empty()) return nullptr;
    auto const      rgb     = model::laser::normalizedRgb(color);
    glm::vec2 const lightUv = model::ammo::lightUV(sky);
    Tessellator     batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(filtered.size()), false);
    for (auto const& v : filtered) {
        float const alpha        = model::laser::beamFadeAlpha(v.uv.x, fadeOut);
        batch.color(rgb.r, rgb.g, rgb.b, alpha);
        batch.mNextUV[0]         = v.uv;
        batch.mNextUV[1]         = lightUv;
        batch.mNextNormal        = glm::vec4(v.normal, 0.f);
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    constexpr auto fields = static_cast<SupplementaryFieldAutoGenerationMode>(3);
    return std::make_unique<mce::Mesh>(batch.end(Tessellator::UploadMode::Buffered, "tacz clipped laser beam", fields));
}

struct LaserDraw {
    ItemInHandRenderer&     renderer;
    BaseActorRenderContext& context;
    Actor&                  actor;
    ScopeFrame const*       scope       = nullptr;
    int                     lighting    = 0;
    size_t                  clippedSlot = 0;
    mce::MaterialPtr const* material    = nullptr;
    bool                    additive    = false;
    int                     skyLight    = 15;
    size_t                  submitted   = 0;

    void emit(glm::mat4 const& anchor, model::laser::BeamDimensions dimensions, int color) {
        auto&           client    = context.mClientInstance;
        auto&           screen    = context.mScreenContext;
        glm::mat4 const beamModel = glm::scale(anchor, glm::vec3(dimensions.width, dimensions.width, dimensions.length));
        if (lighting == 1 && scope && scope->rtxAnyMagnifiedOpen) return;

        bool const fadeOut = enableLaserFadeOutAtomic.load(std::memory_order_relaxed);
        mce::Mesh const* drawMeshPtr = nullptr;
        uint             vertexCount = 0;
        glm::vec3        localOrigin{0.f};

        if (!material) {
            auto* light = client.getLightTexture();
            if (!light) return;
            if (model::laser::usesAdditiveMaterial(lighting)) material = laserAdditiveMaterial(lighting);
            additive = material != nullptr;
            if (!additive) {
                material = gunMaterial(7, renderer, client);
                if (!material) return;
            }
            if (!laserResources.location) uploadLaserTexture(client);
            BrightnessPair bp;
            if (lighting == 2) {
                bp = actor.getDimensionBlockSource().getBrightnessPair(BlockPos{actor.getHeadPos()});
                bp.block->mValue = 15;
                skyLight         = std::clamp(int(bp.sky->mValue), 0, 15);
            } else {
                bp.sky->mValue   = 15;
                bp.block->mValue = 15;
                skyLight         = 15;
            }
            ActorShaderManager::setupShaderParameters(
                screen,
                actor.getDimensionBlockSource(),
                bp,
                glm::vec4(1),
                1.f,
                additive,
                *light,
                Vec2{1, 1},
                Vec4{0, 0, 0, 0}
            );
        }

        if (lighting == 2) {
            static auto const          unitVerts = model::laser::unitBeamQuadVertices();
            std::vector<model::Vertex> localVerts;
            std::span<model::Vertex const> sourceVerts(unitVerts.data(), unitVerts.size());
            if (scope && !scope->gunSubtractMask.empty()) {
                glm::mat4 const clipFromBeam = scope->clipFromGun * beamModel;
                if (!model::scope::disjoint(unitVerts, clipFromBeam, scope->gunSubtractMask)) {
                    auto const cut = model::scope::subtract(unitVerts, clipFromBeam, scope->gunSubtractMask);
                    localVerts.reserve(cut.untouched.size() + cut.clipped.size());
                    localVerts.insert(localVerts.end(), cut.untouched.begin(), cut.untouched.end());
                    localVerts.insert(localVerts.end(), cut.clipped.begin(), cut.clipped.end());
                    if (localVerts.empty()) return;
                    sourceVerts = localVerts;
                }
            }
            glm::mat4 const bakeMat = screen.camera.worldMatrixStack->top()._m.get() * beamModel;
            auto            baked   = model::laser::transformBeamVertices(sourceVerts, bakeMat);
            if (baked.empty()) return;

            size_t const slotIdx = clippedSlot++;
            if (laserResources.clippedMeshes.size() <= slotIdx) {
                laserResources.clippedMeshes.resize(slotIdx + 1);
            }
            auto& entry = laserResources.clippedMeshes[slotIdx];
            if (entry.color != color || entry.fadeOut != fadeOut || entry.sky != skyLight
                || !sameVertices(entry.vertices, baked) || !entry.gpu.mesh || !entry.gpu.mesh->isValid()) {
                entry.vertices = baked;
                entry.color    = color;
                entry.fadeOut  = fadeOut;
                entry.sky      = skyLight;
                retireDynamicMesh(entry.gpu);
                entry.gpu.origin = glm::vec3(0.f);
                entry.gpu.mesh   = uploadClippedLaserMesh(screen, baked, color, fadeOut, entry.gpu.count, skyLight);
            }
            if (!entry.gpu.mesh || !entry.gpu.mesh->isValid() || entry.gpu.count == 0) return;
            drawMeshPtr = entry.gpu.mesh.get();
            vertexCount = entry.gpu.count;
        } else {
            if (lighting != 1 && scope && !scope->gunSubtractMask.empty()) {
                static auto const unitVerts    = model::laser::unitBeamQuadVertices();
                glm::mat4 const   clipFromBeam = scope->clipFromGun * beamModel;
                if (!model::scope::disjoint(unitVerts, clipFromBeam, scope->gunSubtractMask)) {
                    auto const                 cut = model::scope::subtract(unitVerts, clipFromBeam, scope->gunSubtractMask);
                    std::vector<model::Vertex> clipped;
                    clipped.reserve(cut.untouched.size() + cut.clipped.size());
                    clipped.insert(clipped.end(), cut.untouched.begin(), cut.untouched.end());
                    clipped.insert(clipped.end(), cut.clipped.begin(), cut.clipped.end());
                    if (clipped.empty()) return;

                    size_t const slotIdx = clippedSlot++;
                    if (laserResources.clippedMeshes.size() <= slotIdx) {
                        laserResources.clippedMeshes.resize(slotIdx + 1);
                    }
                    auto& entry = laserResources.clippedMeshes[slotIdx];
                    if (entry.color != color || entry.fadeOut != fadeOut || entry.sky != 15
                        || !sameVertices(entry.vertices, clipped) || !entry.gpu.mesh || !entry.gpu.mesh->isValid()) {
                        entry.vertices = clipped;
                        entry.color    = color;
                        entry.fadeOut  = fadeOut;
                        entry.sky      = 15;
                        retireDynamicMesh(entry.gpu);
                        entry.gpu.origin = model::localMeshOrigin(clipped);
                        std::vector<model::Vertex> local = std::move(clipped);
                        if (entry.gpu.origin != glm::vec3(0.f)) {
                            for (auto& v : local) v.pos -= entry.gpu.origin;
                        }
                        entry.gpu.mesh = uploadClippedLaserMesh(screen, local, color, fadeOut, entry.gpu.count, 15);
                    }
                    if (!entry.gpu.mesh || !entry.gpu.mesh->isValid() || entry.gpu.count == 0) return;
                    drawMeshPtr = entry.gpu.mesh.get();
                    vertexCount = entry.gpu.count;
                    localOrigin = entry.gpu.origin;
                }
            }

            if (!drawMeshPtr) {
                auto const& staticMesh = laserMesh(screen, color, fadeOut);
                drawMeshPtr            = &staticMesh;
                vertexCount            = static_cast<uint>(staticMesh.mMeshData->mPositions->size());
            }
        }

        auto matrix            = screen.camera.worldMatrixStack->push(false);
        matrix.stack->_isDirty = true;
        if (lighting == 2) {
            matrix.mat->_m = glm::mat4(1.0f);
        } else {
            matrix.mat->_m = matrix.mat->_m.get() * beamModel;
            if (localOrigin != glm::vec3(0.f)) {
                matrix.mat->_m = matrix.mat->_m.get() * glm::translate(glm::mat4(1.f), localOrigin);
            }
        }
        struct RestoreFirstPersonScope {
            bool& flag;
            bool  previous;
            explicit RestoreFirstPersonScope(bool& f, bool clear) : flag(f), previous(f) {
                if (clear) flag = false;
            }
            ~RestoreFirstPersonScope() { flag = previous; }
            RestoreFirstPersonScope(RestoreFirstPersonScope const&)            = delete;
            RestoreFirstPersonScope& operator=(RestoreFirstPersonScope const&) = delete;
        };
        try {
            if (additive) {
                bool const clearFp = resourceKey && resourceKey->lighting == 1;
                RestoreFirstPersonScope fpGuard(screen.isDrawingFirstPersonObjects, clearFp);
                drawMeshPtr->renderMesh(
                    screen, *material, laserResources.texture, 0, vertexCount, OffscreenCaptureDescription{}, nullptr
                );
            } else {
                model::hole::SingleBlockScope flags(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
                drawMeshPtr->renderMesh(
                    screen, *material, laserResources.texture, 0, vertexCount, OffscreenCaptureDescription{}, nullptr
                );
            }
        } catch (...) {
            pop(matrix);
            throw;
        }
        pop(matrix);
        ++submitted;
    }
};

void drawLaserBeams(
    ItemInHandRenderer&     renderer,
    BaseActorRenderContext& context,
    LocalPlayer&            player,
    GunVisual const&        visual,
    anim::Snapshot const&   pose,
    LaserPreview const&     preview,
    ScopeFrame const*       scope    = nullptr,
    int                     lighting = 0
) {
    if (laserResources.failed) return;
    auto&     client = context.mClientInstance;
    LaserDraw draw{renderer, context, player, scope, lighting};
    try {
        int bone = visual.laserBone;
        if (bone >= 0 && visual.frame.parentVisible[bone]) {
            if (auto dimensions = model::laser::firstPersonDimensions(visual.laserConfig)) {
                int color = model::laser::resolveColor(preview.gun, gun::laser::resolve(pose.gunLaserColor, visual.laserConfig));
                draw.emit(visual.frame.world[bone], *dimensions, color);
            }
        }
        for (size_t slot = 0; slot < pose.attachments.size(); ++slot) {
            if (!pose.attachments[slot]) continue;
            int locator = visual.model.find(std::string(gun::AttachmentTypes[slot].serialized) + "_pos");
            if (locator < 0 || !visual.frame.parentVisible[locator]) continue;
            auto* asset = attachmentVisualFor(client, *pose.attachments[slot]);
            if (!asset || asset->laserBones.empty()) continue;
            auto dimensions = model::laser::firstPersonDimensions(asset->laserConfig);
            if (!dimensions) continue;
            int color = model::laser::resolveColor(preview.attachments[slot],
                gun::laser::resolve(pose.attachmentLaserColors[slot], asset->laserConfig));
            auto* adapter = pose.slotAdapters[slot] ? slotAdapterVisualFor(client, *pose.slotAdapters[slot]) : nullptr;
            auto placement = model::attachmentPlacement(visual.frame.world[locator], adapter ? adapter->mountOffset : std::nullopt);
            for (int beamBone : asset->laserBones) {
                if (asset->frame.parentVisible[beamBone]) draw.emit(placement * asset->frame.world[beamBone], *dimensions, color);
            }
        }
    } catch (std::exception const& e) {
        laserResources.failed = true;
        logger().warn("[laser-beam] world={} resource={} render failed: {}", pose.world, resourceSerial, e.what());
    }
    if (draw.submitted && !laserResources.loggedSubmission) {
        laserResources.loggedSubmission = true;
        logger().info("[laser-beam] submitted {} beam(s) gun={} world={} backend={} path={}",
            draw.submitted, pose.gun->toString(), pose.world, resourceKey->lighting,
            draw.additive ? model::laser::AdditiveMaterial : "held-blend");
    }
}

struct MuzzleSmoke {
    std::optional<pack::SmokeDirectionConfig> direction;
    float size;
    float speed;
    float count;
    float forwardOffsetBb;
};

std::optional<MuzzleSmoke> resolveMuzzleSmoke(pack::GunPackRegistry const& packs, pack::GunData const& gunData,
    gun::InstalledAttachments const& installed, pack::MuzzleFlash const& settings) {
    constexpr size_t muzzleSlot = 1;
    auto const effective = pack::effectiveAttachments(gunData, installed);
    std::string_view const muzzleId = effective[muzzleSlot];
    auto const* muzzle = pack::attachmentEffectData(packs, gunData, effective, muzzleSlot);

    auto multiplier = [&](std::string_view key) {
        auto value = static_cast<float>(muzzle ? gun::effectNumber(gun::effectField(*muzzle, key), 1.) : 1.);
        return std::isfinite(value) ? value : 1.f;
    };
    auto hider = multiplier("smoke_hider");
    if (hider <= 0.f) return std::nullopt;
    auto direction = muzzle ? pack::parseSmokeDirectionConfig(*muzzle) : std::nullopt;
    auto speedScale = multiplier("smoke_speed_scale");
    auto countScale = multiplier("smoke_count_scale");
    auto attachmentId = muzzle ? pack::ResourceId::parse(muzzleId) : std::nullopt;
    auto const* attachment = attachmentId ? packs.attachment(*attachmentId) : nullptr;
    auto const* display = attachment && attachment->index.display ? packs.attachmentDisplay(*attachment->index.display) : nullptr;
    auto displayOffset = display && std::isfinite(display->muzzleFlashOffset) ? display->muzzleFlashOffset : 0.f;
    auto offsetBb = gun::effectNumber(muzzle ? gun::effectField(*muzzle, "muzzle_flash_offset") : nullptr, displayOffset);
    auto forwardOffsetBb = std::abs(offsetBb) <= std::numeric_limits<float>::max() ? static_cast<float>(offsetBb) : displayOffset;
    auto scaleOrDefault = [](float value, float defaultValue, float multiplier) {
        return multiplier == 1.f ? value : (value > 0.f ? value : defaultValue) * multiplier;
    };
    return MuzzleSmoke{
        direction ? direction : settings.smokeDirection,
        scaleOrDefault(settings.smokeScale, 1.f, hider),
        settings.initialSpeedScale * (speedScale >= 0.f ? speedScale : 1.f),
        scaleOrDefault(settings.smokeParticleCount, 15.f, countScale >= 0.f ? countScale : 1.f),
        forwardOffsetBb,
    };
}

void emitFirstPersonSmoke(BaseActorRenderContext& context, LocalPlayer& player, GunVisual const& visual,
    anim::Snapshot const& pose, float fov) {
    if (!renderMuzzleSmokeAtomic.load(std::memory_order_relaxed)) return;
    auto& client = context.mClientInstance;
    auto const& settings = visual.muzzleSettings;
    if (!settings || settings->type != pack::MuzzleFlash::Type::Renew || !settings->firstPersonSmoke
        || client.getOptions().getPlayerViewPerspective() != 0) return;
    auto shots = anim::takeWorldMuzzleShots(pose.world, *pose.gun, true);
    if (shots.empty()) return;

    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* entry = packs.gun(*pose.gun);
    auto item = nbt::readGun(player.getSelectedItem());
    if (!entry || !item || item->gunId != *pose.gun) return;
    auto smoke = resolveMuzzleSmoke(packs, entry->data, item->attachments, *settings);
    if (!smoke) return;

    auto rotation = player.getRotation(); // pitch in x, yaw in z
    auto camToWorld = glm::rotate(glm::mat4(1.f), glm::radians(-(rotation.z + 180.f)), glm::vec3(0, 1, 0));
    camToWorld = glm::rotate(camToWorld, glm::radians(-rotation.x), glm::vec3(1, 0, 0));
    auto back = glm::vec3(camToWorld[2]);
    auto directions = pack::resolveWorldSmokeDirections(smoke->direction, glm::vec3(camToWorld[0]), glm::vec3(camToWorld[1]), back);

    auto head = player.getHeadPos();
    auto interpolated = player.getInterpolatedPosition(context.mFrameAlpha);
    auto current = player.getPosition();
    auto eye = glm::vec3(head.x, head.y, head.z)
        + glm::vec3(interpolated.x - current.x, interpolated.y - current.y, interpolated.z - current.z);
    auto position = eye - 0.7f * back;
    if (auto muzzle = muzzleOffsetCache.get({pose.world, pose.shellEpoch, resourceSerial, pose.dimension}, pose.frame, *pose.gun)) {
        position = eye + glm::vec3(camToWorld * glm::vec4(muzzle->tracerView, 0.f));
    }
    position -= back * (smoke->forwardOffsetBb / 16.f + 0.12f);

    auto id = settings->firstPersonSmoke->toString();
    auto worldFov = aim::worldRenderFov().value_or(fov);
    auto fovScale = pack::firstPersonWorldParticleScale(fov, worldFov);
    auto smokeSize = (smoke->size > 0.f ? smoke->size : 1.f) * fovScale;
    auto smokeSpeed = smoke->speed * fovScale;
    auto now = shellWallMillis();
    for (auto at : shots) {
        if (now - at > model::muzzle::DurationMs) continue;
        if (emitRuntimeParticle(client, id, Vec3{position.x, position.y, position.z},
            settings->scale, smokeSize, smokeSpeed, smoke->count, directions) && firstPersonSmokeSerial != resourceSerial) {
            firstPersonSmokeSerial = resourceSerial;
            logger().info("[runtime-particle] emitted fp id={} pos=({:.3f},{:.3f},{:.3f}) dirs={} spread={}",
                id, position.x, position.y, position.z, directions.count, directions.spread);
        }
    }
}

bool drawGun(ItemInHandRenderer& renderer, BaseActorRenderContext& context, HandTurnBase const& handBase) {
    auto callStart=std::chrono::steady_clock::now();
    auto session = shooter::worldToken();
    if (!session) return false; // menu meshes pass through without any world-service access
    auto pose = anim::snapshot();
    if (!model::canUseGunRenderResources(session, pose.world, pose.gun.has_value())) return false;
    auto& client = context.mClientInstance;
    if (!shooter::ownsClient(&client) || pose.client!=reinterpret_cast<uintptr_t>(&client)) return false;
    auto* player = client.getLocalPlayer();
    if (!player) return false;
    auto gunId = pose.gun;
    LaserPreview laserPreview;
    // Read UI state before taking the GPU cache lock so the two locks never nest here.
    if (!pose.puttingAway && model::refitview::controller().snapshot().open) {
        laserPreview.gun = refit::previewLaserColor(*gunId, "");
        for (size_t slot = 0; slot < pose.attachments.size(); ++slot) {
            if (pose.attachments[slot]) {
                laserPreview.attachments[slot] = refit::previewLaserColor(*gunId, gun::AttachmentTypes[slot].constant);
            }
        }
    }

    auto& screen = context.mScreenContext;
    auto textures = client.getTextureGroup();
    auto buffers = screen.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, pose.world, textures.get(), buffers.get());
    int lighting = key.lighting;
    std::lock_guard lock(cacheMutex); // also keeps returned GunVisual alive for the whole draw
    muzzleOffsetCache.clear(); // only a successfully prepared current frame may republish it
    if (!key.ready()) {
        // Live world, but a graphics/pipeline transition can temporarily withdraw services.
        // Do not create a failed cache entry or submit through absent native services.
        if (!waitingForResources) logger().info("[gun-render] world={} resource services not ready; GPU work deferred", session);
        waitingForResources = true;
        return pose.puttingAway;
    }
    waitingForResources = false;
    int requestedSampler=debug::gunSampler.load();
    auto packGeneration=TaczMod::getInstance().gunPacks().generation();
    bindGunVisuals(key, requestedSampler, packGeneration);
    ++dynamicMeshFrame;
    pruneRetiredDynamicMeshes();
    if (firstPersonResourceSerial != resourceSerial) {
        if (firstPersonResourceSerial) anim::discardShellRequests();
        releaseFirstPersonResources(resourceChange);
        firstPersonResourceSerial = resourceSerial;
    }
    int path=debug::gunRenderPath.load();
    if (counters.path!=path) { counters={}; counters.path=path; }
    auto buildsBefore=counters.builds,missesBefore=counters.cacheMisses;
    auto prepareStart=std::chrono::steady_clock::now();
    ++counters.hooks;
    if (counters.lastPose != pose.revision) ++counters.poseChanges;
    counters.lastPose = pose.revision;
    counters.animationFrame = pose.frame;
    auto* visual = visualFor(client, *gunId);
    if (!visual) {
        ++counters.invalidMeshes;
        return pose.puttingAway;
    }
    if (lastFovGun!=gunId) visual->modelFovAt.reset();
    if (lastFovGun!=gunId || lastWindowAttachments!=pose.attachments || lastWindowSlotAdapters!=pose.slotAdapters) {
        auto retireAllWindowMeshes = [](GunVisual& v) {
            for (auto& wm : v.windowMeshes) {
                if (!wm) continue;
                retireDynamicMesh(wm->outside);
                retireDynamicMesh(wm->changing);
            }
            v.windowMeshes.clear();
            if (v.windowBatch) {
                retireDynamicMesh(v.windowBatch->gpu);
                v.windowBatch.reset();
            }
        };
        for (auto& [id,v]:cache) {
            retireAllWindowMeshes(v);
            if (v.muzzleAsset) retireAllWindowMeshes(*v.muzzleAsset);
        }
        for (auto& [id,v]:attachmentCache) retireAllWindowMeshes(v);
    }
    lastWindowAttachments=pose.attachments;
    lastWindowSlotAdapters=pose.slotAdapters;
    lastFovGun=gunId;
    auto refit=refitFrame();
    if (refit.active()) logRefitFrame(refit,*gunId);
    auto turnSample=turn::sample(client,*player,context.mFrameAlpha);
    auto inertia=turnSample.frame;
    if (refit.active()) { // the gun sits still in the refit view: fade the hand-turn lag out with the opening
        float keep=1-refit.opening;
        inertia={inertia.dx*keep,inertia.dy*keep,inertia.sx*keep,inertia.sy*keep};
    }
    auto effectivePose=model::effectiveViewTurnPose(visual->model,pose.pose,inertia);
    glm::vec2 rootTurn{inertia.sx,inertia.sy};
    auto residual=model::viewTurnResidual(inertia);
    // NOT the original TACZ implementation (Bedrock adaptation): Java TACZ keeps
    // vanilla's xBob/yBob hand lag and appends inverse -0.1 rotations. We render
    // from the pre-turn-sway hand matrix instead, then re-apply Java's net residual
    // C=Rx(a)*Ry(b)*Rx(-a)*Ry(-b) in base * projection correction * H * C * placement
    // order. Java's H is before vanilla lag: ItemInHandRendererMixin.java:34-36,
    // GunItemRendererWrapper.java:144-156,185-206. Never apply the inverse rotations
    // alone to this already-unswayed matrix. View Bobbing OFF uses the current top.
    auto selectedBase=handBase.captured.value_or(screen.camera.worldMatrixStack->top()._m.get());
    if (path==1 && !model::rigidGunPoseCompatible(pose.pose)) {
        if (!visual->warnedIncompatible) logger().warn("[gun-render] empty-name pose channel cannot be statically folded; using path 0 for this pose");
        visual->warnedIncompatible=true; path=0; counters.path=path;
    }
    auto visit=[&](model::Bone const& bone,model::Bone const* parent) { return model::gunVisibility(bone,parent,pose.renderState); };
    if (visual->frame.world.empty() || visual->frameRevision!=pose.revision || visual->frameTurn!=rootTurn) {
        model::evaluateBoneFrame(visual->model,visual->rigid,effectivePose,visit,visual->frame);
        visual->frameRevision=pose.revision;
        visual->frameTurn=rootTurn;
    }
    auto aiming = aim::snapshot();
    bool sameAimGun = !pose.puttingAway && aiming.world == session && aiming.gun == gunId
        && aiming.resources==packGeneration;
    int const zoomNumber = sameAimGun ? aiming.scopeZoomNumber : pose.scopeZoomNumber;
    GunVisual* scopeAsset=nullptr;
    GunVisual* scopeAdapter=nullptr;
    GunVisual* aimAsset=nullptr;
    if (pose.attachments[0]) {
        int locator=visual->model.find("scope_pos");
        if (locator>=0 && visual->frame.parentVisible[locator]) {
            auto* asset=attachmentVisualFor(client,*pose.attachments[0],false);
            if (asset && asset->opticModel) scopeAsset=asset;
            if (pose.slotAdapters[0]) scopeAdapter=slotAdapterVisualFor(client,*pose.slotAdapters[0]);
            if (asset && model::scope::scopeViewBone(asset->model, asset->scopeViews, zoomNumber)>=0) aimAsset=asset;
        }
    }
    bool const clipGunAndMuzzle = scopeAsset && scopeAsset->isScope;
    auto scopeMountOffset=scopeAdapter ? scopeAdapter->mountOffset : std::nullopt;
    bool twoSided = debug::gunTwoSided;
    if (!clipGunAndMuzzle && path==0 && (!visual->mesh || pose.revision != visual->animationRevision || visual->meshTurn!=rootTurn || twoSided != visual->meshTwoSided)) {
        auto start = std::chrono::steady_clock::now();
        visual->vertices = model::bake(visual->model,visit,effectivePose,true);
        buildMesh(screen, *visual, twoSided);
        visual->animationRevision = pose.revision;
        visual->meshTurn=rootTurn;
        counters.lastMesh = pose.revision;
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        // Log once per visual after 120 changing poses: CPU bake + tessellation/upload submission,
        // not asynchronous GPU execution. Unchanged/static poses reuse the buffered mesh.
        if (visual->measuredFrames < 120) {
            visual->measuredMs += ms;
            visual->maxMs = std::max(visual->maxMs, ms);
            if (++visual->measuredFrames == 120) logger().info(
                "[anim] {} mesh rebuild CPU: mean {:.3f} ms, max {:.3f} ms (120 poses, {} vertices)",
                gunId->toString(), visual->measuredMs / 120, visual->maxMs, visual->vertices.size()
            );
        }
    }
    if (path==1 || clipGunAndMuzzle) ensureRigidMeshes(screen,*visual,twoSided);
    if (scopeAsset) ensureRigidMeshes(screen,*scopeAsset,twoSided);
    auto valid=clipGunAndMuzzle || (path==0 ? visual->mesh && visual->mesh->isValid()
        : std::all_of(visual->rigidMeshes[twoSided ? 1 : 0].begin(),visual->rigidMeshes[twoSided ? 1 : 0].end(),
            [](auto const& group) { return group->mesh && group->mesh->isValid(); }));
    if (!valid) {
        ++counters.invalidMeshes;
        if (!visual->loggedInvalidMesh) logger().warn("[gun-render] path={} world={} cached native mesh invalid; no stale draw submitted",path,session);
        visual->loggedInvalidMesh=true;
        return pose.puttingAway;
    }
    visual->loggedInvalidMesh=false;
    counters.lastMesh=visual->frameRevision;
    auto prepareMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-prepareStart).count();

    int         materialIndex = debug::gunMaterial;
    bool alphaCompatibility=debug::gunBlend;
    bool blended=materialIndex==7 || (alphaCompatibility && visual->enableTransparency && materialIndex==6);
    if (blended) materialIndex=7;
    auto const* mat           = gunMaterial(materialIndex, renderer, client);
    if (!mat && blended && debug::gunMaterial==6) {
        if (!visual->warnedBlendFallback) logger().warn("[gun-alpha] rtx={} native held blend unavailable; explicit cutout fallback (NOT translucent equivalence)",lighting==1);
        visual->warnedBlendFallback=true; materialIndex=6; blended=false; mat=gunMaterial(6,renderer,client);
    }
    auto&       camera        = screen.camera;

    int revision = debug::renderRevision;
    bool debugChanged = revision != loggedRevision;
    if (debugChanged && debug::meshDiagnostics && path==1) {
        auto const& meshes=visual->rigidMeshes[twoSided ? 1 : 0];
        for (size_t i=0;i<meshes.size();++i) {
            auto const& g=visual->rigid.groups[i];
            inspectCachedMesh(*meshes[i]->mesh,g.bone,visual->model.bones[static_cast<size_t>(g.bone)%visual->model.bones.size()].name,meshes[i]->origin);
        }
    }
    if (debugChanged) {
        loggedRevision = revision;
        logger().info(
            "Gun render: material {} ({}, {}), two-sided {}, first-person flag {}",
            materialIndex,
            materialName(materialIndex),
            mat ? "valid" : "MISSING",
            twoSided,
            static_cast<bool>(screen.isDrawingFirstPersonObjects)
        );
        logger().info(
            "Camera pos {} fwd {} right {} up {} fov {:.2f}",
            str(camera.mPosition),
            str(camera.mForward),
            str(camera.mRight),
            str(camera.mUp),
            static_cast<float>(camera.mFov)
        );
        logger().info("View {}", str(camera.viewMatrixStack->stack->back()._m.get()));
        logger().info("World {}", str(camera.worldMatrixStack->stack->back()._m.get()));
        logger().info("Proj {}", str(camera.projectionMatrixStack->stack->back()._m.get()));
        logger().info("Gun transform {}", str(visual->transform));
        logger().info("[gun-alpha-state] path={} rtx={} compatibility={} displayTransparency={} material={} blended={} opaqueGroups={} alphaGroups={} nativePipelineVariant=true (not a GPU validation)",
            path,lighting==1,alphaCompatibility,visual->enableTransparency,materialIndex,blended,visual->opaqueGroups.size(),visual->alphaGroups.size());
        if (auto* pointer=std::get_if<mce::TexturePtr>(&visual->texture)) {
            std::shared_ptr<BedrockTextureData const> data=pointer->mClientTexture;
            logger().info("[gun-sampling] mode={} rtx={} texture={}x{} metadataMips={} UV normalization={}x{} (sampler filter/wrap opaque in SDK; metadata is not a GPU capture)",
                boundSampler,lighting==1,data ? data->mTextureDescription->mWidth : 0,data ? data->mTextureDescription->mHeight : 0,
                data ? data->mTextureDescription->mMipCount : 0,visual->model.textureWidth,visual->model.textureHeight);
        }
        auto const* info = mat ? mat->mRenderMaterialInfoPtr.get() : nullptr;
        auto const* material = info ? info->mPtr.get() : nullptr;
        if (material) logger().info("[gun-depth] material={} test={} func={} writeMask={} bias={} slopeBias={} cameraNear={} cameraFar={} (legacy descriptor; GPU pipeline may override)",
            material->mFullMaterialName.get(),material->depthStencilStateDescription->depthTestEnabled,
            static_cast<int>(material->depthStencilStateDescription->depthFunc),
            static_cast<int>(material->depthStencilStateDescription->depthWriteMask),
            material->mDepthBias,material->mSlopeScaledDepthBias,camera.mZNear,camera.mZFar);
        if (material) logger().info("[gun-blend-descriptor] enable={} src={} dst={} alphaSrc={} alphaDst={} depthWriteMask={} (read-only; RenderDragon pipeline may override)",
            material->blendStateDescription->enableBlend,static_cast<int>(material->blendStateDescription->blendSource),
            static_cast<int>(material->blendStateDescription->blendDestination),static_cast<int>(material->blendStateDescription->alphaSource),
            static_cast<int>(material->blendStateDescription->alphaDestination),static_cast<int>(material->depthStencilStateDescription->depthWriteMask));
    }
    if (!mat) return true; // keep vanilla hidden so a missing material is obvious in game

    // Normal uses vanilla held entity materials so fallback Lit reads actor light.
    // PBR backends retain moving-block materials, without isDrawingMovingBlock.
    // Sample vanilla actor-local light in every backend, never force (15,15).
    model::setupHeldLighting(renderer,screen,context,*player);

    // During the first-person pass the world matrix on top of the stack is the inverse view
    // rotation (logged in 0.2.2: it equals the camera basis), so multiplying onto it places the
    // gun in view space. push() copies the top. Bind the ref directly: a temporary
    // MatrixStackRef would pop in its destructor, and the manual pop below would then underflow.
    auto progress = sameAimGun ? aiming.progress : 0.f;
    auto viewProgress = sameAimGun ? aiming.viewProgress : 0.f;
    glm::mat4 aimView = visual->ironView;
    if (aimAsset && pose.attachments[0]) {
        int desired1Based = 1;
        if (aimAsset->scopeViews && !aimAsset->scopeViews->empty()) {
            int const safeZoom = zoomNumber >= 0 ? zoomNumber : 0;
            desired1Based = std::max(1, (*aimAsset->scopeViews)[static_cast<size_t>(safeZoom) % aimAsset->scopeViews->size()]);
        }
        int const targetViewIndex = desired1Based - 1;
        auto const nowView = std::chrono::steady_clock::now();
        if (!sameAimGun || visual->lastScopeViewAttachment != *pose.attachments[0]
            || !visual->scopeViewAt || nowView - *visual->scopeViewAt > std::chrono::seconds(1)) {
            visual->scopeViewSwitcher.reset();
            visual->lastScopeViewAttachment = *pose.attachments[0];
        }
        int const evalView = visual->scopeViewSwitcher.activeViewIndex(targetViewIndex);
        glm::mat4 const targetAimView = model::scope::aimInverseForView(
            visual->model, aimAsset->model, scopeMountOffset, evalView + 1);
        double const dt = visual->scopeViewAt
            ? std::chrono::duration<double>(nowView - *visual->scopeViewAt).count()
            : 0.0;
        aimView = visual->scopeViewSwitcher.update(targetViewIndex, targetAimView, dt);
        visual->scopeViewAt = nowView;
    } else {
        visual->scopeViewSwitcher.reset();
        visual->scopeViewAt.reset();
    }
    auto placement = model::firstPersonAimTransform(visual->idleView, aimView, viewProgress,visual->ads.path);
    if (refit.active()) {
        auto viewOf=[&](int type) -> glm::mat4 const& {
            return type>=0 && type<model::refitview::SlotCount ? visual->refitViews[static_cast<size_t>(type)] : visual->refitWhole;
        };
        placement=model::refitPlacement(placement,{visual->idleView,aimView,viewOf(refit.state.from),viewOf(refit.state.to),
            viewProgress,visual->ads.path,refit.opening,model::refitview::easeOutCubic(refit.state.transition)});
    }
    if (aimAsset) {
        float heightProgress=visual->ads.path ? visual->ads.path->y.evaluate(viewProgress) : viewProgress;
        placement[3].y-=aimAsset->idleScopeHeightAdjust/16.f*(1-heightProgress);
    }
    placement = model::applyConstraint(placement,model::constraintTransform(visual->model,effectivePose),
        model::refitConstraintWeight(viewProgress,refit.opening));
    glm::quat cameraRotation{1,0,0,0};
    if (auto it = pose.pose.find("camera"); !refit.active() && cameraBonesEnabled(client) && it != pose.pose.end() && it->second.rotation)
        cameraRotation = model::scaledCameraRotation(model::cameraBoneRotation(*it->second.rotation),progress,sameAimGun ? aiming.ironZoom : 1.f);
    auto nativeProjection = camera.projectionMatrixStack->top()._m.get();
    auto nativeFov = model::projectionFov(nativeProjection);
    auto curve=visual->ads.fov ? visual->ads.fov->model : std::nullopt;
    auto zoomFov=sameAimGun ? aiming.zoomModelFov : visual->zoomModelFov;
    auto desired=model::modelAimFov(visual->idleModelFov,zoomFov,progress,curve);
    float fov = visual->idleModelFov;
    if (nativeFov > 0) {
        auto now = std::chrono::steady_clock::now();
        if (!visual->modelFovAt || now - *visual->modelFovAt > std::chrono::seconds(1)
            || sameAimGun!=visual->lastAimGun || (sameAimGun && aiming.resetSerial!=visual->aimResetSerial))
            visual->modelFov.reset(visual->idleModelFov);
        double dt = visual->modelFovAt ? std::chrono::duration<double>(now - *visual->modelFovAt).count() : 0;
        auto smoothed = visual->modelFov.update(desired, dt);
        fov = std::clamp(pack::adsFovSmooth(curve) ? smoothed : desired,1.f,179.f);
        visual->modelFovAt = now;
    } else {
        visual->modelFovAt.reset(); // invalid native projection is left untouched by correction
    }
    visual->lastAimGun=sameAimGun;
    visual->aimResetSerial=sameAimGun ? aiming.resetSerial : 0;
    // RenderDragon may already have captured the projection for this pass. A temporary
    // Camera stack edit need not reach renderMesh. P_native * correction == P_model;
    // place the correction in the consumed per-draw transform (also honored by RTX).
    auto projectionCorrection=model::modelProjectionTransform(nativeProjection,fov,debug::gunDepthMode);
    auto modelView=glm::mat4_cast(cameraRotation)*residual*placement;
    auto transform = projectionCorrection*modelView;
    if (!debug::freezePose || !visual->frozen) {
        visual->transform = transform;
        visual->modelView = modelView;
        visual->capturedDepthMode = debug::gunDepthMode;
    }
    visual->frozen = debug::freezePose;
    if (nativeFov>0 && !pose.puttingAway && pose.dimension==static_cast<int>(player->getDimensionId())
        && anim::effectScopeCurrent(pose.world,pose.shellEpoch) && visual->muzzleBone>=0) {
        if (auto worldFov=aim::worldRenderFov()) muzzleOffsetCache.publish(
            {pose.world,pose.shellEpoch,resourceSerial,pose.dimension},pose.frame,*gunId,
            visual->modelView*visual->frame.world[visual->muzzleBone],fov,*worldFov);
    }
    if (debug::meshDiagnostics && path==0 && !clipGunAndMuzzle) {
        auto& d=visual->diagnostics;
        auto clip=nativeProjection*camera.viewMatrixStack->top()._m.get()*selectedBase*visual->transform;
        auto now=std::chrono::steady_clock::now();
        if (d.revision!=revision) { d.previous.clear(); d.hasClip=false; d.frames=d.changes=d.topologyChanges=0; d.maxDelta=d.maxClipDelta=0; d.revision=revision; d.at=now; }
        d.previousHash=d.hash; d.hash=model::positionHash(visual->vertices);
        if (!d.previous.empty()) {
            auto delta=model::positionDelta(d.previous,visual->vertices);
            if (delta<0) ++d.topologyChanges; else d.maxDelta=std::max(d.maxDelta,delta);
            d.changes+=d.hash!=d.previousHash;
        }
        if (d.hasClip) d.maxClipDelta=std::max(d.maxClipDelta,model::matrixDelta(clip,d.previousClip));
        d.previous=visual->vertices; d.previousClip=clip; d.hasClip=true; ++d.frames;
        if (now-d.at>=std::chrono::seconds(1)) {
            // Inspect the current documented byte vector, without forcing HAL
            // generation or interpreting the SDK's empty VertexLayout.
            auto const& raw=visual->mesh->mRawData.get();
            d.rawBytes=raw.size(); d.rawHash=14695981039346656037ull;
            for (auto byte:raw) { d.rawHash^=byte; d.rawHash*=1099511628211ull; }
            auto repeat=model::bake(visual->model,visit,effectivePose,true);
            float magnitude=0;
            for (auto const& v:visual->vertices) for (int axis=0;axis<3;++axis) magnitude=std::max(magnitude,std::abs(v.pos[axis]));
            logger().info("[mesh-jitter] path=0 world={} freeze={} frames={} changes={} topologyChanges={} hash={:016x} previousHash={:016x} maxAbsPos={:.9g} consecutiveMaxDelta={:.9g} repeatMaxDelta={:.9g} tessellatorMaxDelta={:.9g} clipMatrixMaxDelta={:.9g} rawBytes={} rawHash={:016x} viewTranslation={} worldTranslation={} nativePacking=unknown frame=model-blocks cpuPosition=float32",
                session,debug::freezePose.load(),d.frames,d.changes,d.topologyChanges,d.hash,d.previousHash,magnitude,d.maxDelta,
                model::positionDelta(visual->vertices,repeat),d.uploadDelta,d.maxClipDelta,d.rawBytes,d.rawHash,
                str(glm::vec3(camera.viewMatrixStack->top()._m.get()[3])),str(glm::vec3(selectedBase[3])));
            d.at=now; d.frames=d.changes=d.topologyChanges=0; d.maxDelta=d.maxClipDelta=0;
        }
    }
    if (debug::meshDiagnostics && path==1 && !clipGunAndMuzzle) {
        auto& d=visual->diagnostics;
        auto now=std::chrono::steady_clock::now();
        if (d.revision!=revision) { d.previousBones.clear(); d.maxDelta=0; d.revision=revision; d.at=now; }
        if (d.previousBones.size()==visual->frame.world.size()) for (size_t i=0;i<d.previousBones.size();++i)
            d.maxDelta=std::max(d.maxDelta,model::matrixDelta(d.previousBones[i],visual->frame.world[i]));
        d.previousBones=visual->frame.world;
        if (now-d.at>=std::chrono::seconds(1)) {
            logger().info("[mesh-jitter] path=1 world={} freeze={} immutableLocalHash={:016x} boneMatrixMaxDelta={:.9g} poseRev={} groups={} noAnimatedVertexUpload=true nativePacking=unknown",
                session,debug::freezePose.load(),visual->localHash,d.maxDelta,pose.revision,visual->rigid.groups.size());
            d.at=now; d.maxDelta=0;
        }
    }
    if (progress < .9f) visual->loggedAimProjection = false;
    if ((progress >= .999f && !visual->loggedAimProjection) || debugChanged) {
        auto mv = camera.viewMatrixStack->top()._m.get()*selectedBase*visual->transform;
        auto ndc = model::sightProjection(visual->model,effectivePose,mv,nativeProjection);
        glm::mat4 sight(1);
        for (int i : visual->model.path(visual->model.find("iron_view"))) {
            auto it = effectivePose.find(visual->model.bones[i].name);
            sight *= model::partTransform(visual->model.bones[i],it == effectivePose.end() ? nullptr : &it->second);
        }
        auto clip = nativeProjection*mv*sight*glm::vec4(0,0,0,1);
        logger().info("[ads-projection] world={} nativeFov={:.3f} targetFov={:.3f} modelFov={:.3f} viewProgress={:.4f} ironOriginClip=({:.6f},{:.6f},{:.6f},{:.6f}) sightAxisNDC=({:.6f},{:.6f}) depthMode={} capturedDepthMode={} freeze={} nativeP22={:.9g} nativeP32={:.9g} projectionViaModel=true",
            session,nativeFov,desired,fov,viewProgress,clip.x,clip.y,clip.z,clip.w,ndc.x,ndc.y,debug::gunDepthMode.load(),visual->capturedDepthMode,debug::freezePose.load(),nativeProjection[2][2],nativeProjection[3][2]);
        visual->loggedAimProjection = true;
    }
    auto world            = camera.worldMatrixStack->push(false);
    world.stack->_isDirty = true;
    world.mat->_m         = selectedBase * visual->transform; // base * projection correction * H * C * placement

    TextureVariant const& texture = (materialIndex == 4 || materialIndex == 5) ? TextureVariant{}
        : alphaCompatibility && !blended ? visual->cutoutTexture : visual->texture;
    auto drawStart=std::chrono::steady_clock::now();
    size_t gunCalls=0,armCalls=0;
    std::optional<ScopeFrame> scope;
    try {
        if (scopeAsset) scope=scopeFrame(screen,*visual,*scopeAsset,selectedBase,refit.active() ? 0.f : progress,scopeMountOffset); // no sight window while the gun is shown in the refit view
        gThermalLocalPlayer.store(player, std::memory_order_relaxed);
        gHeldGunHasThermalScope.store(
            scopeAsset && model::scope::isThermalVisionMode(scopeAsset->lensConfig.visionMode),
            std::memory_order_relaxed
        );
        scopeprobe::onRenderFrameState(lighting, isArkeShadersActive(), scope.has_value() && progress >= 0.5f);
        scopelens::onRenderFrameState(lighting, isArkeShadersActive());
        bool const deferScopeToD3D12 = scope.has_value()
            && enableExperimentalScopeLensAtomic.load(std::memory_order_relaxed)
            && lighting != 1
            && scopelens::isD3D12Ready()
            && context.mClientInstance.getScreenName().starts_with("hud_screen")
            && !modal::isOpen()
            && !settings::isOpen();
        std::vector<scopelens::DrawSlot> deferredScopeSlots;
        if (scope) {
            gunCalls+=drawScope(renderer,context,*scopeAsset,*scope,twoSided,materialIndex,alphaCompatibility,
                deferScopeToD3D12 ? &deferredScopeSlots : nullptr);
        }
        if (lighting != 1 && scope && (!scope->gunSubtractMask.empty() || (clipGunAndMuzzle && path == 0))) {
            model::scope::Batch batch;
            std::vector<WindowDraw> draws;
            auto drawGroup=[&](size_t i) {
                if (scope->merged) appendWindowGroup(*visual,i,scope->clipFromGun,scope->gunSubtractMask,*scope,batch,draws);
                else gunCalls+=drawWindowGroupMode(screen,*visual,i,scope->clipFromGun,scope->gunSubtractMask,twoSided,false,*mat,texture,*scope);
            };
            if (blended) {
                for (auto i:visual->opaqueGroups) drawGroup(i);
                for (auto i:visual->alphaGroups) drawGroup(i);
            } else for (size_t i=0;i<visual->rigid.groups.size();++i) drawGroup(i);
            if (scope->merged) gunCalls+=drawWindowBatch(screen,*visual,std::move(batch),draws,twoSided,*mat,texture,*scope);
        } else if (path==0) {
            visual->mesh->renderMesh(screen, *mat, texture, 0, visual->vertexCount, OffscreenCaptureDescription{}, nullptr);
            ++gunCalls; ++counters.draws;
        } else {
            auto const& meshes = visual->rigidMeshes[twoSided ? 1 : 0];
            GunVisual::RtxGunAdsCutCache const* gunCut = nullptr;
            if (lighting == 1 && scope && scope->rtxAnyMagnifiedOpen && scopeAsset && pose.attachments[0]) {
                ensureRtxGunAdsCutCache(screen, *visual, *scopeAsset, *pose.attachments[0], scopeMountOffset, twoSided);
                gunCut = &visual->rtxGunAdsCut[twoSided ? 1 : 0];
            }
            auto drawGroup=[&](size_t i) {
                auto const& group=visual->rigid.groups[i];
                if (gunCut && i < gunCut->modified.size() && gunCut->modified[i]) {
                    if (i < gunCut->cutMeshes.size()
                        && drawDynamicRigidGroup(screen, visual->frame, group.bone, gunCut->cutMeshes[i], *mat, texture)) {
                        ++gunCalls; ++counters.draws;
                    }
                    return;
                }
                if (drawRigidGroup(screen,visual->frame,group.bone,*meshes[i],*mat,texture,visual,twoSided,blended)) {
                    ++gunCalls; ++counters.draws;
                }
            };
            if (blended) {
                // Stable original DFS order within each phase. Every group still
                // uses the same native blend material, as Java's display flag does.
                for (auto i:visual->opaqueGroups) drawGroup(i);
                for (auto i:visual->alphaGroups) drawGroup(i);
            } else for (size_t i=0;i<visual->rigid.groups.size();++i) drawGroup(i);
        }
        // Empty installations take the original draw path without asset work or draws.
        if (std::any_of(pose.attachments.begin(),pose.attachments.end(),[](auto const& id) { return id.has_value(); }))
            gunCalls+=drawAttachments(renderer,context,*visual,pose,path,twoSided,materialIndex,alphaCompatibility,
                scope.has_value(),scope ? &*scope : nullptr,lighting);
        if (auto const* gunEntry = TaczMod::getInstance().gunPacks().gun(*gunId)) {
            auto const heldGunState = nbt::readGun(player->getSelectedItem());
            drawTextShowsAndPrediction(renderer, context, *player, *visual, glm::mat4(1), pose, gunEntry->data,
                heldGunState ? &*heldGunState : nullptr, progress, materialIndex, nullptr);
            if (pose.attachments[0]) {
                if (auto* attVisual = attachmentVisualFor(client, *pose.attachments[0], false)) {
                    int const scopeLoc = visual->model.find("scope_pos");
                    if (scopeLoc >= 0 && visual->frame.parentVisible[scopeLoc]) {
                        glm::mat4 const attMount = model::attachmentPlacement(visual->frame.world[scopeLoc], scopeMountOffset);
                        bool const deferAttText = deferScopeToD3D12 && scope && scope->aimProgress > 0.01f;
                        drawTextShowsAndPrediction(renderer, context, *player, *attVisual, attMount, pose, gunEntry->data,
                            heldGunState ? &*heldGunState : nullptr, progress, materialIndex, scope ? &*scope : nullptr,
                            deferAttText ? &deferredScopeSlots : nullptr);
                    }
                }
            }
        }
        if (!deferredScopeSlots.empty()) {
            if (scopelens::submitFrame(std::move(deferredScopeSlots))) ++gunCalls;
        }
        // TACZ delegates skin draws until AFTER the gun's draw, on the same captured pose
        // stack. Arms keep their own texture/material and append only their bone matrices.
        if (pose.dimension==static_cast<int>(player->getDimensionId())) {
            drawShells(renderer,context,*visual,pose,selectedBase,projectionCorrection,materialIndex);
            drawMuzzle(renderer,context,*visual,pose,selectedBase,projectionCorrection,(scope && !scope->gunSubtractMask.empty()) ? &*scope : nullptr);
        }
        auto skinBefore = skinEvaluationMetrics();
        // Java GunItemRendererWrapper: setRenderHand(false) while the raw opening progress is not 0.
        if (refit.state.opening<=0) armCalls=drawPlayerArms(screen, client, *player, renderer, context, visual->model, visual->armPaths,
            visual->frame, session, resourceSerial, lighting);
        auto skinAfter = skinEvaluationMetrics();
        counters.skin.totalMs += skinAfter.totalMs - skinBefore.totalMs;
        counters.skin.callSiteMs += skinAfter.callSiteMs - skinBefore.callSiteMs;
        counters.skin.metadataMs += skinAfter.metadataMs - skinBefore.metadataMs;
        counters.skin.protectedReadMs += skinAfter.protectedReadMs - skinBefore.protectedReadMs;
        counters.skin.diagnosticMs += skinAfter.diagnosticMs - skinBefore.diagnosticMs;
        counters.skin.formatMs += skinAfter.formatMs - skinBefore.formatMs;
        counters.skin.lockMs += skinAfter.lockMs - skinBefore.lockMs;
        counters.skin.calls += skinAfter.calls - skinBefore.calls;
        counters.skin.fullEvaluations += skinAfter.fullEvaluations - skinBefore.fullEvaluations;
        counters.skin.cacheHits += skinAfter.cacheHits - skinBefore.cacheHits;
        counters.skin.nativeChecks += skinAfter.nativeChecks - skinBefore.nativeChecks;
        counters.skin.formats += skinAfter.formats - skinBefore.formats;
        counters.skin.readCalls += skinAfter.readCalls - skinBefore.readCalls;
        counters.skin.queryCalls += skinAfter.queryCalls - skinBefore.queryCalls;
        counters.skin.lockAttempts += skinAfter.lockAttempts - skinBefore.lockAttempts;
        counters.skin.lockBusy += skinAfter.lockBusy - skinBefore.lockBusy;
        counters.skin.pixelCopies += skinAfter.pixelCopies - skinBefore.pixelCopies;
        counters.skin.pixelBytes += skinAfter.pixelBytes - skinBefore.pixelBytes;
        drawLaserBeams(renderer, context, *player, *visual, pose, laserPreview, scope ? &*scope : nullptr, lighting);
    } catch (...) {
        pop(world);
        throw;
    }
    pop(world);
    if (!pose.puttingAway && pose.dimension == static_cast<int>(player->getDimensionId()))
        emitFirstPersonSmoke(context, *player, *visual, pose, fov);
    auto now=std::chrono::steady_clock::now();
    auto drawMs=std::chrono::duration<double,std::milli>(now-drawStart).count();
    auto totalMs=std::chrono::duration<double,std::milli>(now-callStart).count();
    ++counters.frames; counters.armDraws+=armCalls;
    if (scope) {
        ++counters.scopeFrames; counters.scopeUploads+=scope->uploads;
        counters.scopeMaxUploads=std::max(counters.scopeMaxUploads,scope->uploads);
        for (size_t i=0;i<scope->ms.size();++i) {
            counters.scopeMs[i]+=scope->ms[i];
            counters.scopeMaxMs[i]=std::max(counters.scopeMaxMs[i],scope->ms[i]);
        }
    }
    counters.totalMs+=totalMs; counters.maxMs=std::max(counters.maxMs,totalMs);
    counters.prepareMs+=prepareMs; counters.drawMs+=drawMs;
    bool steady=counters.cacheMisses==missesBefore && (path==0 || counters.builds==buildsBefore);
    if (steady && !debug::meshDiagnostics && counters.warmFrames<120) {
        counters.warmMs+=totalMs; counters.warmMax=std::max(counters.warmMax,totalMs);
        counters.warmPrepare+=prepareMs; counters.warmDraw+=drawMs;
        if (++counters.warmFrames==120) logger().info(
            "[gun-perf] path={} rtx={} N=120 steady CPU mean={:.3f} max={:.3f} prepareMean={:.3f} gunAndArmDrawMean={:.3f} ms lastGunCalls={} lastArmCalls={} GPU-not-timed",
            path,lighting==1,counters.warmMs/120,counters.warmMax,counters.warmPrepare/120,counters.warmDraw/120,gunCalls,armCalls);
    }
    auto elapsed=std::chrono::duration<double>(now-counters.start).count();
    if (elapsed>=1) {
        if (scope) {
            size_t ocularCount = 0;
            for (auto const& w : scope->ocularPolys) ocularCount += w.size();
            logger().info("[scope-window] world={} client={} gun={} attachment={} packGeneration={} frame={} backend={} path={} perf={} p={} O={} W={} groups={} triangles={} affectedTriangles={} outputTriangles={} uploads={} reusedBuffers={} timedFrames={} uploadsMean={:.2f} uploadsMax={} boundsMean={:.4f} boundsMax={:.4f} clipMean={:.4f} clipMax={:.4f} uploadMean={:.4f} uploadMax={:.4f} submitMean={:.4f} submitMax={:.4f} bufferedEndMean={:.4f} bufferedEndMax={:.4f} batchMean={:.4f} batchMax={:.4f} ms geometry=current-frame timings=interval-per-frame GPU-not-timed",
                pose.world,pose.client,gunId->toString(),pose.attachments[0] ? pose.attachments[0]->toString() : "none",
                packGeneration,pose.frame,lighting,path,scope->merged ? 1 : 0,progress,ocularCount,scope->gunSubtractMask.size(),
                scope->groups,scope->stats.triangles,scope->stats.intersecting,scope->stats.output,scope->uploads,scope->reused,
                counters.scopeFrames,double(counters.scopeUploads)/counters.scopeFrames,counters.scopeMaxUploads,
                counters.scopeMs[0]/counters.scopeFrames,counters.scopeMaxMs[0],counters.scopeMs[1]/counters.scopeFrames,counters.scopeMaxMs[1],
                counters.scopeMs[2]/counters.scopeFrames,counters.scopeMaxMs[2],counters.scopeMs[3]/counters.scopeFrames,counters.scopeMaxMs[3],
                counters.scopeMs[4]/counters.scopeFrames,counters.scopeMaxMs[4],counters.scopeMs[5]/counters.scopeFrames,counters.scopeMaxMs[5]);
        }
        logger().info("[gun-render] path={} rtx={} deferred={} seconds={:.2f} frames={} hooks={} builds={} gunDrawCalls={} armDrawCalls={} gunCallsPerFrame={:.2f} lastGunCalls={} cacheHits={} cacheMisses={} CPUmean={:.3f} CPUmax={:.3f} prepareMean={:.3f} gunAndArmDrawMean={:.3f} ms poseChanges={} animFrame={} poseRev={} matrixRev={} invalidMeshes={} groups={} firstPerson={} meshDiagnostics={} skinEvalMean={:.6f} skinEvalCalls={} skinLookupMean={:.6f} skinMetadataMean={:.6f} skinProtectedReadMean={:.6f} skinDiagnosticMean={:.6f} skinFormatMean={:.6f} skinLockMean={:.6f} skinFullEvals={} skinCacheHits={} skinNativeChecks={} skinFormats={} skinReadCalls={} skinVQCalls={} skinLockAttempts={} skinLockBusy={} skinPixelCopies={} skinPixelBytes={} skinTiming=nested-ms-per-frame trace=call-site-only GPU-not-timed",
            path,lighting==1,lighting==2,elapsed,counters.frames,counters.hooks,counters.builds,counters.draws,counters.armDraws,
            double(counters.draws)/counters.frames,gunCalls,counters.cacheHits,counters.cacheMisses,counters.totalMs/counters.frames,counters.maxMs,
            counters.prepareMs/counters.frames,counters.drawMs/counters.frames,counters.poseChanges,counters.animationFrame,counters.lastPose,
            counters.lastMesh,counters.invalidMeshes,visual->rigid.groups.size(),static_cast<bool>(screen.isDrawingFirstPersonObjects),debug::meshDiagnostics.load(),
            counters.skin.callSiteMs/counters.frames,counters.skin.calls,counters.skin.totalMs/counters.frames,
            counters.skin.metadataMs/counters.frames,counters.skin.protectedReadMs/counters.frames,
            counters.skin.diagnosticMs/counters.frames,counters.skin.formatMs/counters.frames,counters.skin.lockMs/counters.frames,
            counters.skin.fullEvaluations,counters.skin.cacheHits,counters.skin.nativeChecks,counters.skin.formats,
            counters.skin.readCalls,counters.skin.queryCalls,counters.skin.lockAttempts,counters.skin.lockBusy,
            counters.skin.pixelCopies,counters.skin.pixelBytes);
        counters.start=now;
        counters.hooks=counters.builds=counters.draws=counters.poseChanges=counters.invalidMeshes=0;
        counters.cacheHits=counters.cacheMisses=counters.frames=counters.armDraws=0;
        counters.totalMs=counters.maxMs=counters.prepareMs=counters.drawMs=0;
        counters.skin = {};
        counters.scopeFrames=counters.scopeUploads=counters.scopeMaxUploads=0;
        counters.scopeMs={}; counters.scopeMaxMs={};
    }
    return true;
}

// Caller holds cacheMutex. A failed draw may recover while the same resources are bound.
bool thirdPersonFallback(std::string_view reason) {
    if (thirdPersonFallbackSerial != resourceSerial) {
        thirdPersonFallbackSerial = resourceSerial;
        logger().warn("[3p-gun] vanilla fallback: {}", reason);
    }
    return false;
}

bool droppedItemFallback(std::string_view reason) {
    if (droppedItemFailureSerial != resourceSerial) {
        droppedItemFailureSerial = resourceSerial;
        logger().warn("[drop-render] vanilla fallback: {}", reason);
    }
    return false;
}

bool itemFrameFallback(std::string_view reason) {
    if (itemFrameFailureSerial != resourceSerial) {
        itemFrameFailureSerial = resourceSerial;
        logger().warn("[frame-render] vanilla fallback: {}", reason);
    }
    return false;
}

bool paperDollSlungFallback(std::string_view reason) {
    if (paperDollSlungFailureSerial != resourceSerial) {
        paperDollSlungFailureSerial = resourceSerial;
        logger().warn("[3p-paperdoll-slung] render skipped: {}", reason);
    }
    return false;
}

// Caller holds cacheMutex and retains the texture and buffer services during the draw.
bool ensureRenderResourceScope(model::RenderResourceKey const& key, pack::GunPackRegistry const& packs) {
    if (key.world != shooter::worldToken() || !key.ready()) return false;
    bindGunVisuals(key, debug::gunSampler.load(), packs.generation());
    return true;
}

bool prepareThirdPersonMeshes(ScreenContext& screen, GunVisual& asset, bool twoSided) {
    ensureRigidMeshes(screen, asset, twoSided, false);
    auto const& meshes = asset.rigidMeshes[twoSided ? 1 : 0];
    return std::all_of(meshes.begin(), meshes.end(), [](auto const& group) { return group->mesh && group->mesh->isValid(); });
}

std::string describeThirdPersonHand(glm::mat4 const& raw, glm::mat4 const& normalized,
    BaseActorRenderContext const& context, Actor const& entity) {
    auto scale = model::matrixBasisScale(raw);
    auto actor = entity.getInterpolatedPosition(context.mFrameAlpha);
    auto camera = context.mImpl->mCameraPosition.get();
    // The world stack is camera-relative. Express the raw hand position relative to the actor.
    auto pos = glm::vec3(raw[3]) - glm::vec3(actor.x - camera.x, actor.y - camera.y, actor.z - camera.z);
    return fmt::format("basisScale=({:.3f},{:.3f},{:.3f}) "
        "basisX=({:.2f},{:.2f},{:.2f}) basisY=({:.2f},{:.2f},{:.2f}) basisZ=({:.2f},{:.2f},{:.2f}) pos=({:.2f},{:.2f},{:.2f})",
        scale.x, scale.y, scale.z, normalized[0].x, normalized[0].y, normalized[0].z,
        normalized[1].x, normalized[1].y, normalized[1].z, normalized[2].x, normalized[2].y, normalized[2].z,
        pos.x, pos.y, pos.z);
}

struct MountedAssets {
    int bone = -1;
    GunVisual* attachment = nullptr;
    GunVisual* adapter = nullptr;
};
using MountedAttachments = std::array<MountedAssets, gun::RenderAttachmentSlots>;

void drawThirdPersonLaserBeams(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    GunVisual const& visual, model::BoneFrame const& tpFrame, MountedAttachments const& mounted,
    gun::NbtReader const& read, std::string const& gunId, LaserPreview const& preview) {
    if (thirdPersonLaserFailureSerial == resourceSerial) return;
    LaserDraw draw{renderer, context, entity, nullptr, resourceKey ? resourceKey->lighting : 0};
    try {
        int bone = visual.laserBone;
        // Functional bones hide their own cubes. Their parents control whether the effect is visible.
        if (bone >= 0 && tpFrame.parentVisible[bone]) {
            if (auto dimensions = model::laser::thirdPersonDimensions(visual.laserConfig)) {
                int color = model::laser::resolveColor(preview.gun,
                    gun::laser::resolve(gun::laser::readGunColor(read), visual.laserConfig));
                draw.emit(tpFrame.world[bone], *dimensions, color);
            }
        }
        for (size_t slot = 0; slot < mounted.size(); ++slot) {
            auto const& assets = mounted[slot];
            if (!assets.attachment || assets.attachment->laserBones.empty()) continue;
            auto const& attachment = *assets.attachment;
            auto dimensions = model::laser::thirdPersonDimensions(attachment.laserConfig);
            if (!dimensions) continue;
            int color = model::laser::resolveColor(preview.attachments[slot],
                gun::laser::resolve(gun::laser::readAttachmentColor(read, gun::AttachmentTypes[slot].constant),
                    attachment.laserConfig));
            auto placement = model::attachmentPlacement(tpFrame.world[assets.bone],
                assets.adapter ? assets.adapter->mountOffset : std::nullopt);
            for (int beamBone : attachment.laserBones) {
                if (attachment.frame.parentVisible[beamBone]) {
                    draw.emit(placement * attachment.frame.world[beamBone], *dimensions, color);
                }
            }
        }
    } catch (std::exception const& e) {
        thirdPersonLaserFailureSerial = resourceSerial;
        logger().warn("[3p-laser] resource={} render failed: {}", resourceSerial, e.what());
    }
    if (draw.submitted && thirdPersonLaserSerial != resourceSerial) {
        thirdPersonLaserSerial = resourceSerial;
        logger().info("[3p-laser] submitted {} beam(s) gun={} local={} path={}",
            draw.submitted, gunId, &entity == context.mClientInstance.getLocalPlayer(),
            draw.additive ? "additive" : "blend-fallback");
    }
}

struct DroppedPlacement {
    glm::mat4 worldMatrix;
    float bob;
};

struct ItemFramePlacement {
    glm::mat4 worldMatrix;
    BlockSource& renderSource;
    BlockPos const& worldPos;
    Vec3 const& renderPos;
    LightTexture& lightTexture;
    std::weak_ptr<LightPropagation::LightVolumeManager> lightVolumeManager;
    float frameAlpha;
    bool ignoreLighting;
    int facing;
    float rotation;
    bool fullbright;

    void setupLighting(ScreenContext& screen) const {
        if (fullbright) {
            BrightnessPair brightness;
            brightness.sky->mValue = 15;
            brightness.block->mValue = 15;
            ActorShaderManager::setupShaderParameters(screen, renderSource, brightness, glm::vec4(1.f),
                1.f, true, lightTexture, Vec2{1, 1}, Vec4{0, 0, 0, 0});
            return;
        }
        ActorShaderManager::setupShaderParameters(
            screen,
            renderSource,
            worldPos,
            frameAlpha,
            ignoreLighting,
            lightTexture,
            lightVolumeManager,
            Vec2{1, 1},
            Vec4{0, 0, 0, 0},
            shaderpacking::BlockLightingFlags{}
        );
    }
};

void logItemFrameDraw(char const* kind, std::string const& id, ItemFramePlacement const& frame) {
    if (itemFrameDrawSerial != resourceSerial) {
        itemFrameDrawSerial = resourceSerial;
        logger().info("[frame-render] first draw kind={} id={} facing={} rot={:.1f} renderPos=({:.2f},{:.2f},{:.2f})",
            kind, id, frame.facing, frame.rotation, frame.renderPos.x, frame.renderPos.y, frame.renderPos.z);
    }
}

void logDroppedDraw(char const* kind, std::string const& id, float bob) {
    if (droppedItemDrawSerial != resourceSerial) {
        droppedItemDrawSerial = resourceSerial;
        logger().info("[drop-render] first draw kind={} id={} bob={:.2f}", kind, id, bob);
    }
}

struct PaperDollSlungPlacement {
    glm::mat4            modelRoot;
    model::SlungBodyPose bodyPose{};
    float                prevDiff = -1.f;
};

model::SlungBodyPose readSlungBodyPose(Actor const& actor, float alpha) {
    float const t = std::isfinite(alpha) ? std::clamp(alpha, 0.f, 1.f) : 0.f;
    bool const sneaking = actor.isSneaking() && !actor.isSleeping();
    bool const crawling = actor.isCrawling();
    bool const swimming = actor.isSwimming();
    auto const& ec = actor.getEntityContext();
    float swimAmount = (crawling || swimming) ? 1.f : 0.f;
    if (auto c = ec.tryGetComponent<SwimAmountComponent>()) {
        swimAmount = std::lerp(float(c->mSwimAmountPrev), float(c->mSwimAmount), t);
    }
    float pitchDeg = actor.getRotation().x;
    if (auto rot = ec.tryGetComponent<ActorRotationComponent>()) {
        pitchDeg = std::lerp(rot->mRotPrev->x, rot->mRot->x, t);
    }
    return {sneaking, crawling, swimming, swimAmount, pitchDeg};
}

bool drawWorldGun(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor* entity,
    ItemStackBase const& item, bool posAndRotSetByJSON, ItemContextFlags itemFlags, bool useMatrixAsIs,
    bool renderingMainHand, nbt::GunItemState const& gunState, uint64_t world,
    DroppedPlacement const* dropped = nullptr, ItemFramePlacement const* frame = nullptr,
    std::optional<int> hotbarSlot = std::nullopt, PaperDollSlungPlacement const* paperDollSlung = nullptr,
    float alpha = 1.0f) {
    auto& client = context.mClientInstance;
    if (!shooter::ownsClient(&client)) return false;
    bool uiPass = !frame && !dropped
        && (model::isThirdPersonPaperDollPass(static_cast<uint8_t>(itemFlags)) || context.mScreenContext.isDrawingUI);
    bool slung = !frame && !dropped && !renderingMainHand;
    bool localThirdPersonMainHand = !uiPass && !frame && !dropped && renderingMainHand && entity
        && entity == client.getLocalPlayer() && client.getOptions().getPlayerViewPerspective() != 0;
    std::optional<anim::Snapshot> tpAnimPose;
    if (localThirdPersonMainHand) tpAnimPose = anim::snapshot();
    LaserPreview laserPreview;
    // Read UI state before taking the GPU cache lock so the two locks never nest here.
    if (renderingMainHand && entity && entity == client.getLocalPlayer() && model::refitview::controller().snapshot().open) {
        laserPreview.gun = refit::previewLaserColor(gunState.gunId, "");
        for (size_t slot = 0; slot < gunState.attachments.size(); ++slot) {
            if (!gunState.attachments[slot].empty()) {
                laserPreview.attachments[slot] = refit::previewLaserColor(gunState.gunId, gun::AttachmentTypes[slot].constant);
            }
        }
    }

    auto& screen = context.mScreenContext;
    auto textures = client.getTextureGroup();
    auto buffers = screen.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto fallback = frame ? itemFrameFallback
        : dropped ? droppedItemFallback
        : paperDollSlung ? paperDollSlungFallback
        : thirdPersonFallback;
    if (!ensureRenderResourceScope(key, packs)) return fallback("world render resources unavailable");
    auto* visual = visualFor(client, gunState.gunId, false, slung ? gunState.displayId : std::nullopt, hotbarSlot);
    if (hotbarSlot && !visual) return false;
    auto const* gunEntry = packs.gun(gunState.gunId);
    if (!visual || !gunEntry) return fallback("gun visual unavailable");

    // readGun resolves installed slots; gunEntry->data fills display_attachment fallbacks for empty slots.
    auto attachments = pack::resolveRenderAttachments(packs, gunEntry->data, gunState.attachments);
    model::GunRenderState renderState;
    renderState.bulletInBarrel = gunEntry->data.bolt != pack::Bolt::OpenBolt && gunState.barrel;
    renderState.ammoCount = gunState.ammo;
    model::applyAttachmentRenderState(renderState, packs, attachments);
    model::BoneFrame tpFrame;
    model::evaluateBoneFrame(visual->model, visual->rigid, animation::Pose{},
        [&](model::Bone const& bone, model::Bone const* parent) { return model::gunVisibility(bone, parent, renderState); }, tpFrame);

    bool twoSided = debug::gunTwoSided;
    size_t variant = twoSided ? 1 : 0;
    if (visual->rigid.groups.empty() || !prepareThirdPersonMeshes(screen, *visual, twoSided)) {
        return fallback("gun rigid meshes unavailable");
    }
    auto uiMaterial = [&](bool blended) -> mce::MaterialPtr const* {
        auto const& mat = blended ? renderer.mMatBlendBlock.get() : renderer.mMatAlphaBlock.get();
        return mat.mRenderMaterialInfoPtr ? &mat : nullptr;
    };
    float const clampedAlpha = std::clamp(alpha, 0.f, 1.f);
    bool const isRtx       = resourceKey && resourceKey->lighting == 1;
    bool const translucent = clampedAlpha < 0.999f;
    auto const* cutout = uiPass ? uiMaterial(false) : gunMaterial(6, renderer, client);
    if (!cutout) return fallback("held cutout material unavailable");
    auto const* moving = (translucent && !uiPass) ? movingBlockRenderer(client) : nullptr;
    mce::MaterialPtr const* previewMat =
        (moving && isMaterialResolved(moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)]))
            ? &moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get()
            : nullptr;
    auto const* blendMat = (translucent && previewMat)
        ? previewMat
        : ((!isRtx && (translucent || (debug::gunBlend && visual->enableTransparency)))
            ? (uiPass ? uiMaterial(true) : gunMaterial(7, renderer, client))
            : nullptr);
    auto const* blend = (!isRtx && debug::gunBlend && visual->enableTransparency)
        ? (uiPass ? uiMaterial(true) : gunMaterial(7, renderer, client))
        : nullptr;
    auto const* translucentMat = translucent ? (blendMat ? blendMat : cutout) : nullptr;
    bool const previewTranslucent = (translucent && previewMat != nullptr && translucentMat == previewMat);

    MountedAttachments mounted{};
    auto const& tag = item.mUserData;
    gun::NbtReader read = [&](auto const& path, auto const& name, int mode) { return nbt::readNbt(tag.get(), path, name, mode); };
    auto gunId = gunState.gunId.toString();
    for (size_t slot = 0; slot < attachments.size(); ++slot) {
        if (!attachments[slot]) continue;
        auto const& type = gun::AttachmentTypes[slot];
        int bone = visual->model.find(std::string(type.serialized) + "_pos");
        if (bone < 0 || !tpFrame.parentVisible[bone]) continue;
        auto& assets = mounted[slot];
        assets.bone = bone;
        bool attachmentNoModel = false;
        assets.attachment = attachmentVisualFor(client, *attachments[slot], false, &attachmentNoModel);
        if (!assets.attachment) {
            if (!attachmentNoModel) return fallback("attachment rigid meshes unavailable");
        } else if (!prepareThirdPersonMeshes(screen, *assets.attachment, twoSided)) {
            return fallback("attachment rigid meshes unavailable");
        }
        auto effective = gun::adapter::effective(gunId, type.constant, attachments[slot]->toString(), read,
            packs.ruleTags(), packs.adapterRules());
        auto adapterId = effective ? pack::ResourceId::parse(*effective) : std::nullopt;
        if (adapterId && packs.slotAdapter(*adapterId)) {
            assets.adapter = slotAdapterVisualFor(client, *adapterId, false);
            if (!assets.adapter || !prepareThirdPersonMeshes(screen, *assets.adapter, twoSided)) {
                return fallback("slot adapter rigid meshes unavailable");
            }
        }
    }

    auto rawTop = screen.camera.worldMatrixStack->top()._m.get();
    glm::mat4 placement;
    if (frame) {
        frame->setupLighting(screen);
        placement = frame->worldMatrix * model::fixedPlacement(visual->model, visual->fixedScale);
    } else {
        model::setupHeldLighting(renderer, screen, context, *entity);
        if (dropped) {
            placement = dropped->worldMatrix * model::groundPlacement(visual->model, visual->groundScale);
        } else if (paperDollSlung) {
            if (hotbarSlot && !visual->hotbarShow.contains(*hotbarSlot)) return false;
            auto const& show = hotbarSlot ? visual->hotbarShow.at(*hotbarSlot) : visual->offhandShow;
            placement = paperDollSlung->modelRoot
                * model::layerGunShowInModelSpace(paperDollSlung->bodyPose, show.pos, show.rotate, show.scale)
                * model::fixedPlacement(visual->model, visual->fixedScale);
        } else if (slung) {
            float alpha = context.mFrameAlpha;
            auto position = entity->getInterpolatedPosition(alpha);
            auto camera = context.mImpl->mCameraPosition.get();
            // Shift the current feet Y by the same interpolation delta as the actor position.
            float feetY = entity->getAABB().min.y + (position.y - entity->getPosition().y);
            glm::vec3 feet{position.x - camera.x, feetY - camera.y, position.z - camera.z};
            auto const& show = hotbarSlot ? visual->hotbarShow.at(*hotbarSlot) : visual->offhandShow;
            placement = model::offhandGunShowTransform(feet, entity->getInterpolatedBodyRot(alpha),
                readSlungBodyPose(*entity, alpha), show.pos, show.rotate, show.scale)
                * model::fixedPlacement(visual->model, visual->fixedScale);
        } else {
            placement = model::thirdPersonJavaHandMatrix(rawTop)
                * model::thirdPersonPlacement(visual->model, visual->thirdPersonScale);
        }
    }
    struct RestoreShaderColor {
        ShaderColor& shader;
        mce::Color   previous;
        bool         active = false;
        ~RestoreShaderColor() {
            if (active) {
                shader.color = previous;
                shader.dirty = true;
            }
        }
    } const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color, translucent};
    if (translucent) {
        auto const& prev = restoreColor.previous;
        screen.currentShaderColor.color =
            previewTranslucent ? mce::Color{1.f, 1.f, 1.f, 1.f} : mce::Color{prev.r, prev.g, prev.b, prev.a * clampedAlpha};
        screen.currentShaderColor.dirty = true;
    }
    auto worldMatrix = screen.camera.worldMatrixStack->push(false);
    worldMatrix.stack->_isDirty = true;
    size_t gunDraws = 0, attachmentDraws = 0, adapterDraws = 0;
    try {
        worldMatrix.mat->_m = placement;
        auto const& meshes = visual->rigidMeshes[variant];
        auto drawGroup = [&](size_t i) {
            auto const& mat = translucentMat ? *translucentMat : (blend ? *blend : *cutout);
            auto const& tex = (translucentMat || blend) ? visual->texture : visual->cutoutTexture;
            gunDraws += drawRigidGroup(
                screen, tpFrame, visual->rigid.groups[i].bone, *meshes[i], mat, tex,
                uiPass ? nullptr : visual, twoSided, blend || translucentMat, previewTranslucent
            );
        };
        if (blend || translucentMat) {
            for (size_t i : visual->opaqueGroups) drawGroup(i);
            for (size_t i : visual->alphaGroups) drawGroup(i);
        } else {
            for (size_t i = 0; i < meshes.size(); ++i) drawGroup(i);
        }
        auto drawMounted = [&](GunVisual& asset, glm::mat4 const& placement) {
            auto matrix = screen.camera.worldMatrixStack->push(false);
            matrix.stack->_isDirty = true;
            matrix.mat->_m = matrix.mat->_m.get() * placement;
            bool drawn = false;
            try {
                auto& groups = asset.rigidMeshes[variant];
                auto const& mat = translucentMat ? *translucentMat : *cutout;
                auto const& tex = translucentMat ? asset.texture : asset.cutoutTexture;
                for (size_t i = 0; i < groups.size(); ++i) {
                    if (drawRigidGroup(
                            screen, asset.frame, asset.rigid.groups[i].bone, *groups[i], mat, tex,
                            uiPass ? nullptr : &asset, twoSided, translucentMat != nullptr, previewTranslucent
                        )) drawn = true;
                }
            } catch (...) { pop(matrix); throw; }
            pop(matrix);
            return drawn;
        };
        for (auto const& assets : mounted) {
            if (assets.bone < 0) continue;
            auto const& locator = tpFrame.world[assets.bone];
            if (assets.adapter) adapterDraws += drawMounted(*assets.adapter, model::attachmentPlacement(locator));
            if (assets.attachment && !assets.attachment->vertices.empty()) {
                attachmentDraws += drawMounted(*assets.attachment,
                    model::attachmentPlacement(locator, assets.adapter ? assets.adapter->mountOffset : std::nullopt));
            }
        }
        if (!uiPass && !frame && !dropped && renderingMainHand && (gunDraws || attachmentDraws || adapterDraws)) {
            drawThirdPersonLaserBeams(renderer, context, *entity, *visual, tpFrame, mounted, read, gunId, laserPreview);
        }
    } catch (...) { pop(worldMatrix); throw; }
    pop(worldMatrix);
    if (!gunDraws && !attachmentDraws && !adapterDraws) return fallback("no visible rigid groups");
    if (localThirdPersonMainHand) {
        if (tpAnimPose && tpAnimPose->world == world && tpAnimPose->gun == gunState.gunId && !tpAnimPose->puttingAway) {
            drawThirdPersonShells(context, *visual, *tpAnimPose, tpFrame, placement, *cutout);
        }
        auto shots = anim::takeWorldMuzzleShots(world, gunState.gunId);
        auto const& settings = visual->muzzleSettings;
        int bone = visual->muzzleBone;
        if (!shots.empty() && settings
            && settings->type == pack::MuzzleFlash::Type::Renew && bone >= 0 && tpFrame.parentVisible[bone]) {
            auto camera = context.mImpl->mCameraPosition.get();
            auto muzzle = placement * tpFrame.world[bone];
            auto origin = muzzle[3];
            Vec3 pos{camera.x + origin.x, camera.y + origin.y, camera.z + origin.z};
            auto smoke = resolveMuzzleSmoke(packs, gunEntry->data, gunState.attachments, *settings);
            std::optional<pack::WorldSmokeDirections> directions;
            if (renderMuzzleSmokeAtomic.load(std::memory_order_relaxed) && settings->thirdPersonSmoke && smoke) {
                auto basis = model::normalizeMatrixBasisScale(muzzle);
                directions = pack::resolveWorldSmokeDirections(smoke->direction,
                    glm::vec3(basis[0]), glm::vec3(basis[1]), glm::vec3(basis[2]));
            }
            float flashScale = settings->scale * pack::attachmentFlashScale(packs, gunEntry->data, gunState.attachments);
            auto now = shellWallMillis();
            for (auto at : shots) {
                if (now - at > model::muzzle::DurationMs) continue;
                if (directions) {
                    emitRuntimeParticle(client, settings->thirdPersonSmoke->toString(), pos, settings->scale,
                        smoke->size, smoke->speed, smoke->count, directions);
                }
                if (settings->thirdPersonFlash && flashScale > 0.f)
                    emitRuntimeParticle(client, settings->thirdPersonFlash->toString(), pos, flashScale,
                        settings->smokeScale, settings->initialSpeedScale, settings->smokeParticleCount);
            }
        }
    }
    if (frame) {
        logItemFrameDraw("gun", gunId, *frame);
    } else if (dropped) {
        logDroppedDraw("gun", gunId, dropped->bob);
    } else if (paperDollSlung) {
        if (paperDollSlungDrawSerial != resourceSerial) {
            paperDollSlungDrawSerial = resourceSerial;
            auto basisScale = model::matrixBasisScale(paperDollSlung->modelRoot);
            logger().info("[3p-paperdoll-slung] first draw kind={} slot={} gun={} sneaking={} basisScale=({:.3f},{:.3f},{:.3f}) prevDiff={:.4f}",
                hotbarSlot ? "hotbar" : "offhand", hotbarSlot.value_or(-1), gunId, entity->isSneaking(),
                basisScale.x, basisScale.y, basisScale.z, paperDollSlung->prevDiff);
        }
    } else if (hotbarSlot) {
        if (thirdPersonHotbarDrawSerial != resourceSerial) {
            thirdPersonHotbarDrawSerial = resourceSerial;
            logger().info("[3p-hotbar] first draw slot={} gun={} local={}",
                *hotbarSlot, gunId, entity == client.getLocalPlayer());
        }
    } else if (slung) {
        if (thirdPersonOffhandDrawSerial != resourceSerial) {
            thirdPersonOffhandDrawSerial = resourceSerial;
            auto const& [pos, rotate, scale] = visual->offhandShow;
            logger().info("[3p-offhand] first draw gun={} local={} pos=({},{},{}) rot=({},{},{}) scale=({},{},{})",
                gunId, entity == client.getLocalPlayer(), pos[0], pos[1], pos[2], rotate[0], rotate[1], rotate[2],
                scale[0], scale[1], scale[2]);
        }
    } else if (uiPass) {
        if (thirdPersonPaperDollDrawSerial != resourceSerial) {
            thirdPersonPaperDollDrawSerial = resourceSerial;
            auto scale = model::matrixBasisScale(rawTop);
            logger().info("[3p-paperdoll] first draw gun={} mainHand={} flags=0x{:x} basisScale=({:.3f},{:.3f},{:.3f})",
                gunId, renderingMainHand, static_cast<uint8_t>(itemFlags), scale.x, scale.y, scale.z);
        }
    } else if (thirdPersonDrawSerial != resourceSerial) {
        thirdPersonDrawSerial = resourceSerial;
        logger().info("[3p-gun] first draw gun={} local={} mainHand={} flags=0x{:x} json={} matrixAsIs={} attachments={} adapters={} {}",
            gunId, entity == client.getLocalPlayer(), renderingMainHand, static_cast<uint8_t>(itemFlags), posAndRotSetByJSON,
            useMatrixAsIs, attachmentDraws, adapterDraws,
            describeThirdPersonHand(rawTop, model::normalizeMatrixBasisScale(rawTop), context, *entity));
    }
    return true;
}

void drawThirdPersonHotbar(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Player& player,
    bool renderingMainHand, uint64_t world) {
    if (disableThirdPersonOffhandAndHotbarAtomic.load(std::memory_order_relaxed)) return;
    // The offhand pass supplies the draw when the selected main-hand stack is empty.
    bool mainHandEmpty = player.getSelectedItem().isNull();
    if (renderingMainHand == mainHandEmpty) return;
    auto const& inventory = player.getInventory();
    int selected = player.getSelectedItemSlot();
    int slots = std::min(9, inventory.getContainerSize());
    for (int slot = 0; slot < slots; ++slot) {
        if (slot == selected) continue;
        auto const& item = inventory.getItem(slot);
        if (item.isNull()) continue;
        if (auto gunState = nbt::readGun(item)) {
            drawWorldGun(renderer, context, &player, item, false, ItemContextFlags::None, false,
                false, *gunState, world, nullptr, nullptr, slot);
        }
    }
}

// Caller holds cacheMutex. The rest frame is shared with mounted attachments or owned by the ammo cache.
bool drawWorldItem(ItemInHandRenderer& renderer, BaseActorRenderContext& context, GunVisual& visual,
    glm::mat4 const& worldMatrix, auto const& setupLighting, bool uiPass = false, float alpha = 1.0f) {
    auto& client = context.mClientInstance;
    auto& screen = context.mScreenContext;
    float const clampedAlpha = std::clamp(alpha, 0.f, 1.f);
    bool const translucent = clampedAlpha < 0.999f;
    auto const* cutout = uiPass
        ? (renderer.mMatAlphaBlock.get().mRenderMaterialInfoPtr ? &renderer.mMatAlphaBlock.get() : nullptr)
        : gunMaterial(6, renderer, client);
    auto const* mat = cutout;
    bool previewTranslucent = false;
    if (translucent) {
        auto const* moving = !uiPass ? movingBlockRenderer(client) : nullptr;
        mce::MaterialPtr const* previewMat =
            (moving && isMaterialResolved(moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)]))
                ? &moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get()
                : nullptr;
        auto const* blendMat = previewMat
            ? previewMat
            : (uiPass
                ? (renderer.mMatBlendBlock.get().mRenderMaterialInfoPtr ? &renderer.mMatBlendBlock.get() : nullptr)
                : gunMaterial(7, renderer, client));
        if (blendMat) {
            mat = blendMat;
            previewTranslucent = (previewMat != nullptr && blendMat == previewMat);
        }
    }
    bool twoSided = debug::gunTwoSided;
    if (!mat || !prepareThirdPersonMeshes(screen, visual, twoSided)) return false;

    setupLighting(screen);
    struct RestoreShaderColor {
        ShaderColor& shader;
        mce::Color   previous;
        bool         active = false;
        ~RestoreShaderColor() {
            if (active) {
                shader.color = previous;
                shader.dirty = true;
            }
        }
    } const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color, translucent};
    if (translucent) {
        auto const& prev = restoreColor.previous;
        screen.currentShaderColor.color =
            previewTranslucent ? mce::Color{1.f, 1.f, 1.f, 1.f} : mce::Color{prev.r, prev.g, prev.b, prev.a * clampedAlpha};
        screen.currentShaderColor.dirty = true;
    }
    auto const& tex = translucent ? visual.texture : visual.cutoutTexture;
    auto matrix = screen.camera.worldMatrixStack->push(false);
    matrix.stack->_isDirty = true;
    bool drawn = false;
    try {
        matrix.mat->_m = worldMatrix;
        auto const& meshes = visual.rigidMeshes[twoSided ? 1 : 0];
        for (size_t i = 0; i < meshes.size(); ++i) {
            if (drawRigidGroup(
                    screen, visual.frame, visual.rigid.groups[i].bone, *meshes[i], *mat, tex,
                    uiPass ? nullptr : &visual, twoSided, translucent, previewTranslucent
                )) {
                drawn = true;
            }
        }
    } catch (...) { pop(matrix); throw; }
    pop(matrix);
    return drawn;
}

enum class FirstPersonHand { Main, Offhand, NativeOffhand };

bool drawFirstPersonPackItem(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    pack::ItemIdentity const& identity, FirstPersonHand hand, uint64_t world) {
    auto& client = context.mClientInstance;
    if (!world || !shooter::ownsClient(&client)) return false;

    auto& screen = context.mScreenContext;
    auto textures = client.getTextureGroup();
    auto buffers = screen.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());
    std::lock_guard lock(cacheMutex);
    auto const& packs = TaczMod::getInstance().gunPacks();
    if (!ensureRenderResourceScope(key, packs)) return false;

    bool offhand = hand != FirstPersonHand::Main;
    bool attachment = identity.kind == pack::ItemKind::Attachment;
    if (offhand && firstPersonOffhandSerial != resourceSerial) {
        firstPersonOffhandSerial = resourceSerial;
        auto kind = identity.kind == pack::ItemKind::Gun ? "gun" : attachment ? "attachment" : "ammo";
        logger().info("[fp-offhand] handled kind={} id={} native={}",
            kind, identity.id.toString(), hand == FirstPersonHand::NativeOffhand);
    }
    if (identity.kind == pack::ItemKind::Gun) return false;

    auto* visual = attachment
        ? standaloneAttachmentVisualFor(client, packs, identity.id)
        : ammoVisualFor(client, packs, identity.id);
    if (!visual || visual->rigid.groups.empty()) return false;
    auto placement = attachment
        ? (visual->is2dIcon ? model::firstPersonAttachmentIconPlacement() : model::firstPersonAttachmentPlacement())
        : (visual->is2dIcon ? model::firstPersonAmmoIconPlacement() : model::firstPersonAmmoPlacement());
    if (offhand) {
        auto mirror = glm::scale(glm::mat4(1.f), {-1.f, 1.f, 1.f});
        placement = mirror * placement * mirror;
    }
    auto base = hand == FirstPersonHand::NativeOffhand
        ? nativeFirstPersonBase.value_or(screen.camera.worldMatrixStack->top()._m.get())
        : screen.camera.worldMatrixStack->top()._m.get();
    if (!drawWorldItem(renderer, context, *visual, base * placement,
        [&](ScreenContext& s) { model::setupHeldLighting(renderer, s, context, entity); })) return false;

    auto& drawSerial = attachment ? firstPersonAttachmentDrawSerial : firstPersonAmmoDrawSerial;
    if (!offhand && drawSerial != resourceSerial) {
        drawSerial = resourceSerial;
        logger().info("[fp-item] first draw kind={} id={}", attachment ? "attachment" : "ammo", identity.id.toString());
    }
    return true;
}

void logFirstPersonOffhandFailure(std::string_view reason) {
    std::lock_guard lock(cacheMutex);
    if (firstPersonOffhandFailureSerial == resourceSerial) return;
    firstPersonOffhandFailureSerial = resourceSerial;
    logger().error("[fp-offhand] render failed: {}", reason);
}

bool handleFirstPersonOffhand(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    ItemStack const& item, FirstPersonHand hand, uint64_t world) {
    try {
        if (workbenchrender::isWorkbenchItem(item) || blockrender::isTaczDecorationItem(item)
            || blockrender::isCustomBlockGuiItem(item)) {
            bool const isDeco = blockrender::isTaczDecorationItem(item) || blockrender::isCustomBlockGuiItem(item);
            auto renderHeld   = [&](workbenchrender::ItemPose pose) {
                return isDeco ? blockrender::renderItem(context, item, pose, true)
                              : workbenchrender::renderItem(context, item, pose, true);
            };
            auto& screen = context.mScreenContext;
            auto& stack  = screen.camera.worldMatrixStack.get();
            if (hand == FirstPersonHand::NativeOffhand && nativeFirstPersonBase && !stack.stack->empty()) {
                auto matrix = stack.push(false);
                matrix.stack->_isDirty = true;
                matrix.mat->_m = *nativeFirstPersonBase;
                bool drawn = false;
                try {
                    drawn = renderHeld(workbenchrender::ItemPose::FirstPersonLeft);
                } catch (...) { pop(matrix); throw; }
                pop(matrix);
                return drawn;
            }
            return renderHeld(workbenchrender::ItemPose::FirstPersonLeft);
        }
        if (nbt::isAmmoBoxItem(item)) return false;
        auto identity = nbt::readItemIdentity(item);
        if (!identity) return false;
        if (hand == FirstPersonHand::NativeOffhand && identity->kind == pack::ItemKind::Gun) return true;
        return drawFirstPersonPackItem(renderer, context, entity, *identity, hand, world);
    } catch (std::exception const& e) {
        logFirstPersonOffhandFailure(e.what());
    } catch (...) {
        logFirstPersonOffhandFailure("unknown render exception");
    }
    return false;
}

bool drawThirdPersonItem(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    ItemContextFlags flags, bool mainHand, pack::ResourceId const& id, GunVisual& visual, glm::mat4 const& placement,
    char const* kind, std::optional<uint64_t>& drawSerial) {
    auto rawTop = context.mScreenContext.camera.worldMatrixStack->top()._m.get();
    auto hand = model::thirdPersonJavaHandMatrix(rawTop);
    bool uiPass = model::isThirdPersonPaperDollPass(static_cast<uint8_t>(flags)) || context.mScreenContext.isDrawingUI;
    if (!drawWorldItem(renderer, context, visual, hand * placement, [&](ScreenContext& screen) {
        model::setupHeldLighting(renderer, screen, context, entity);
    }, uiPass)) return false;
    if (!uiPass && drawSerial != resourceSerial) {
        drawSerial = resourceSerial;
        logger().info("[3p-item] first draw kind={} id={} local={} mainHand={} flags=0x{:x} {}",
            kind, id.toString(), &entity == context.mClientInstance.getLocalPlayer(), mainHand, static_cast<uint8_t>(flags),
            describeThirdPersonHand(rawTop, model::normalizeMatrixBasisScale(rawTop), context, entity));
    }
    return true;
}

bool drawThirdPersonAttachment(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    ItemContextFlags flags, bool mainHand, pack::ResourceId const& id, pack::GunPackRegistry const& packs) {
    auto* visual = standaloneAttachmentVisualFor(context.mClientInstance, packs, id);
    if (!visual || visual->rigid.groups.empty()) return false;
    auto const align = model::defaultThirdPersonHandAlignment();
    auto const placement = visual->is2dIcon
        ? model::thirdPersonAttachmentIconPlacement(align)
        : model::thirdPersonAttachmentPlacement(align);
    return drawThirdPersonItem(renderer, context, entity, flags, mainHand, id,
        *visual, placement, "attachment", thirdPersonAttachmentDrawSerial);
}

bool drawThirdPersonAmmo(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    ItemContextFlags flags, bool mainHand, pack::ResourceId const& id, pack::GunPackRegistry const& packs) {
    auto* visual = ammoVisualFor(context.mClientInstance, packs, id);
    if (!visual) return false;
    auto const align = model::defaultThirdPersonHandAlignment();
    auto const placement = visual->is2dIcon
        ? model::thirdPersonAmmoIconPlacement(visual->thirdPersonScale, align)
        : model::thirdPersonPlacement(visual->model, visual->thirdPersonScale, align);
    return drawThirdPersonItem(renderer, context, entity, flags, mainHand, id,
        *visual, placement, "ammo", thirdPersonAmmoDrawSerial);
}

bool drawThirdPersonStandaloneItem(ItemInHandRenderer& renderer, BaseActorRenderContext& context, Actor& entity,
    ItemContextFlags flags, bool mainHand, pack::ItemIdentity const& identity, uint64_t world) {
    auto& client = context.mClientInstance;
    if (identity.kind == pack::ItemKind::Gun || !shooter::ownsClient(&client)) return false;
    auto textures = client.getTextureGroup();
    auto buffers = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const& packs = TaczMod::getInstance().gunPacks();
    if (!ensureRenderResourceScope(key, packs)) return false;
    if (identity.kind == pack::ItemKind::Attachment) {
        return drawThirdPersonAttachment(renderer, context, entity, flags, mainHand, identity.id, packs);
    }
    return drawThirdPersonAmmo(renderer, context, entity, flags, mainHand, identity.id, packs);
}

bool drawDroppedStandaloneItem(BaseActorRenderContext& context, ItemActor& actor, pack::ItemIdentity const& identity,
    uint64_t world, DroppedPlacement const& dropped) {
    if (identity.kind == pack::ItemKind::Gun) return false;
    auto& client = context.mClientInstance;
    auto textures = client.getTextureGroup();
    auto buffers = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());
    std::lock_guard lock(cacheMutex);
    auto const& packs = TaczMod::getInstance().gunPacks();
    if (!ensureRenderResourceScope(key, packs)) return droppedItemFallback("world render resources unavailable");

    bool attachment = identity.kind == pack::ItemKind::Attachment;
    auto* visual = attachment
        ? standaloneAttachmentVisualFor(client, packs, identity.id)
        : ammoVisualFor(client, packs, identity.id);
    if (!visual || visual->rigid.groups.empty()) return false;
    auto placement = attachment
        ? (visual->is2dIcon ? model::groundAttachmentIconPlacement() : model::groundAttachmentPlacement())
        : (visual->is2dIcon
            ? model::groundAmmoIconPlacement(visual->groundScale)
            : model::groundPlacement(visual->model, visual->groundScale));
    auto& renderer = context.mItemInHandRenderer;
    if (!drawWorldItem(renderer, context, *visual, dropped.worldMatrix * placement, [&](ScreenContext& screen) {
        model::setupHeldLighting(renderer, screen, context, actor);
    })) return false;
    logDroppedDraw(attachment ? "attachment" : "ammo", identity.id.toString(), dropped.bob);
    return true;
}

bool drawItemFrameStandaloneItem(BaseActorRenderContext& context, pack::ItemIdentity const& identity,
    uint64_t world, ItemFramePlacement const& frame) {
    if (identity.kind == pack::ItemKind::Gun) return false;
    auto& client = context.mClientInstance;
    auto textures = client.getTextureGroup();
    auto buffers = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());
    std::lock_guard lock(cacheMutex);
    auto const& packs = TaczMod::getInstance().gunPacks();
    if (!ensureRenderResourceScope(key, packs)) return itemFrameFallback("world render resources unavailable");

    bool attachment = identity.kind == pack::ItemKind::Attachment;
    auto* visual = attachment
        ? standaloneAttachmentVisualFor(client, packs, identity.id)
        : ammoVisualFor(client, packs, identity.id);
    if (!visual || visual->rigid.groups.empty()) return false;
    auto placement = visual->is2dIcon
        ? model::fixedSlotIconPlacement()
        : (attachment ? model::fixedAttachmentPlacement() : model::fixedPlacement(visual->model, visual->fixedScale));
    if (!drawWorldItem(context.mItemInHandRenderer, context, *visual, frame.worldMatrix * placement,
        [&](ScreenContext& screen) { frame.setupLighting(screen); })) return false;
    logItemFrameDraw(attachment ? "attachment" : "ammo", identity.id.toString(), frame);
    return true;
}

void probeNativeFirstPersonItem(BaseActorRenderContext& context, ItemStack const& item, uint8_t flags,
    bool renderingMainHand, uint64_t world) {
    auto& client = context.mClientInstance;
    if (!world || !shooter::ownsClient(&client)) return;
    auto textures = client.getTextureGroup();
    auto buffers = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());
    std::lock_guard lock(cacheMutex);
    if (!ensureRenderResourceScope(key, TaczMod::getInstance().gunPacks()) || firstPersonOffhandProbeSerial == resourceSerial) return;
    firstPersonOffhandProbeSerial = resourceSerial;
    logger().info("[fp-offhand-probe] renderItem mainHand={} flags=0x{:x} item={}",
        renderingMainHand, flags, item.isNull() ? "minecraft:air" : item.getTypeName());
}

void probeNativeFirstPersonObject(BaseActorRenderContext& context, pack::ItemIdentity const& identity,
    bool mainNull, float localX, bool isOffhand, ItemContextFlags flags, uint64_t world) {
    auto& client = context.mClientInstance;
    auto textures = client.getTextureGroup();
    auto buffers = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());
    std::lock_guard lock(cacheMutex);
    if (!ensureRenderResourceScope(key, TaczMod::getInstance().gunPacks()) || firstPersonObjectProbeSerial == resourceSerial) return;
    firstPersonObjectProbeSerial = resourceSerial;
    auto kind = identity.kind == pack::ItemKind::Gun ? "gun" : identity.kind == pack::ItemKind::Attachment ? "attachment" : "ammo";
    logger().info("[fp-offhand-obj] mainNull={} localX={:.2f} isOffhand={} flags=0x{:x} kind={} id={}",
        mainNull, localX, isOffhand, static_cast<uint8_t>(flags), kind, identity.id.toString());
}

void probeThirdPersonNonHand(BaseActorRenderContext& context, ItemStack const& item, uint8_t flags,
    bool posAndRotSetByJSON, bool useMatrixAsIs, uint64_t world) {
    auto identity = nbt::readItemIdentity(item);
    auto& client = context.mClientInstance;
    if (!identity || !shooter::ownsClient(&client)) return;
    auto textures = client.getTextureGroup();
    auto buffers = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key = gunResourceKey(client, world, textures.get(), buffers.get());
    std::lock_guard lock(cacheMutex);
    if (!ensureRenderResourceScope(key, TaczMod::getInstance().gunPacks()) || thirdPersonNonHandSerial == resourceSerial) return;
    thirdPersonNonHandSerial = resourceSerial;
    auto kind = identity->kind == pack::ItemKind::Gun ? "gun" : identity->kind == pack::ItemKind::Ammo ? "ammo" : "attachment";
    logger().info("[3p-nonhand] flags=0x{:x} kind={} id={} json={} matrixAsIs={}",
        flags, kind, identity->id.toString(), posAndRotSetByJSON, useMatrixAsIs);
}

LL_TYPE_INSTANCE_HOOK(
    DroppedItemHook,
    ll::memory::HookPriority::Normal,
    ItemRenderer,
    &ItemRenderer::$render,
    void,
    BaseActorRenderContext& renderContext,
    ActorRenderData&        entityRenderData
) {
    Actor* actor = entityRenderData.mActor;
    if (entityRenderData.mIsInUI || !actor) return origin(renderContext, entityRenderData);
    auto world = shooter::worldToken();
    auto& context = renderContext;
    if (!world || !context.mImpl || !shooter::ownsClient(&context.mClientInstance)) return origin(renderContext, entityRenderData);

    ItemStack const* item = entityRenderData.mItemStack;
    if (actor->getEntityTypeId() != ActorType::ItemEntity) return origin(renderContext, entityRenderData);
    auto& itemActor = static_cast<ItemActor&>(*actor);
    if (itemActor.mIsInItemFrame) return origin(renderContext, entityRenderData);
    if (!item) item = &static_cast<ItemActor const&>(itemActor).mItem.get();

    try {
        auto gunState          = nbt::readGun(*item);
        bool const isWorkbench = !gunState && workbenchrender::isWorkbenchItem(*item);
        bool const isDeco      = !gunState && !isWorkbench
                              && (blockrender::isTaczDecorationItem(*item) || blockrender::isCustomBlockGuiItem(*item));
        auto identity = (gunState || isWorkbench || isDeco || nbt::isAmmoBoxItem(*item))
                          ? std::nullopt
                          : nbt::readItemIdentity(*item);
        auto& stack = context.mScreenContext.camera.worldMatrixStack.get();
        if ((gunState || identity || isWorkbench || isDeco) && !stack.stack->empty()) {
            // Bedrock supplies the camera-relative render position, including pickup motion.
            auto const& position = entityRenderData.position.get();
            auto bobSpin = model::droppedItemBobSpin(static_cast<float>(itemActor.mAge) + context.mFrameAlpha,
                itemActor.mBobOffs);
            auto base = glm::translate(stack.top()._m.get(), {position.x, position.y, position.z});
            // The pickup animation also shrinks the item actor as it approaches the collector.
            auto scale = std::lerp(itemActor.mScalePrev, itemActor.mScale, context.mFrameAlpha);
            base = glm::scale(base, glm::vec3(scale));
            base = glm::translate(base, {0, bobSpin.y, 0});
            DroppedPlacement dropped{glm::rotate(base, bobSpin.yawRad, {0, 1, 0}), bobSpin.y};
            if (gunState) {
                if (drawWorldGun(context.mItemInHandRenderer, context, actor, *item, false, ItemContextFlags::None,
                    false, false, *gunState, world, &dropped)) return;
            } else if (isWorkbench || isDeco) {
                model::setupHeldLighting(context.mItemInHandRenderer, context.mScreenContext, context, itemActor);
                auto matrix = stack.push(false);
                matrix.stack->_isDirty = true;
                matrix.mat->_m = dropped.worldMatrix;
                bool drawn = false;
                try {
                    drawn = isDeco
                              ? blockrender::renderItem(context, *item, workbenchrender::ItemPose::Ground, false)
                              : workbenchrender::renderItem(context, *item, workbenchrender::ItemPose::Ground, false);
                } catch (...) { pop(matrix); throw; }
                pop(matrix);
                if (drawn) return;
            } else if (drawDroppedStandaloneItem(context, itemActor, *identity, world, dropped)) return;
        }
    } catch (std::exception const& e) {
        std::lock_guard lock(cacheMutex);
        droppedItemFallback(e.what());
    } catch (...) {
        std::lock_guard lock(cacheMutex);
        droppedItemFallback("unknown render exception");
    }
    origin(renderContext, entityRenderData);
}

LL_TYPE_INSTANCE_HOOK(
    ItemFrameGunHook,
    ll::memory::HookPriority::Normal,
    BlockActorRenderDispatcher,
    static_cast<BlockActorRenderSignature>(&BlockActorRenderDispatcher::render),
    void,
    BaseActorRenderContext&               entityRenderContext,
    BlockSource&                          renderSource,
    IVanillaRenderBlockActorComponent&    renderComponent,
    Block const&                          block,
    Vec3 const&                           renderPos,
    BlockPos const&                       worldPos,
    bool                                  renderAlphaLayer,
    mce::MaterialPtr const&               forcedMat,
    mce::ClientTexture const*             forceTex,
    int                                   breakingAmount,
    std::optional<dragon::RenderMetadata> renderMetadata
) {
    if (renderMetadata) pbr::captureRenderMetadata(*renderMetadata);
    auto nativeDraw = [&] {
        origin(entityRenderContext, renderSource, renderComponent, block, renderPos, worldPos,
            renderAlphaLayer, forcedMat, forceTex, breakingAmount, std::move(renderMetadata));
    };
    auto world = shooter::worldToken();
    auto const& name = block.getBlockType().mNameInfo->mFullName->getString();
    auto& context = entityRenderContext;
    bool const isCustomBlock = model::blocks::isTaczDecorationBlockName(name)
                            || model::blocks::isPegboardBlockName(name)
                            || model::blocks::isDisplayCaseBlockName(name)
                            || model::blocks::isAmmoStorageBlockName(name);
    if (gun::workbench::isWorkbenchBlockName(name) || isCustomBlock) {
        bool const isCrackPass = (forceTex != nullptr);
        if (!world || (renderAlphaLayer && !isCrackPass) || !context.mImpl
            || !shooter::ownsClient(&context.mClientInstance)) {
            return;
        }
        workbenchrender::CrackOverlayParam const crack{
            (isCrackPass && forcedMat.mRenderMaterialInfoPtr) ? &forcedMat : nullptr,
            forceTex,
            isCrackPass ? breakingAmount : -1
        };
        try {
            if (auto const* blockActor = renderSource.getBlockEntity(worldPos)) {
                dragon::RenderMetadata const* metaPtr = renderMetadata ? &*renderMetadata : nullptr;
                if (isCustomBlock) {
                    blockrender::renderWorldBlockActor(
                        context, const_cast<BlockActor&>(*blockActor), renderSource, renderPos, crack, metaPtr
                    );
                } else {
                    workbenchrender::renderWorldBlockActor(
                        context, const_cast<BlockActor&>(*blockActor), renderSource, crack, metaPtr
                    );
                }
            }
        } catch (std::exception const& e) {
            std::lock_guard lock(cacheMutex);
            itemFrameFallback(e.what());
        } catch (...) {
            std::lock_guard lock(cacheMutex);
            itemFrameFallback("unknown render exception");
        }
        return;
    }
    if (!world || renderAlphaLayer) return nativeDraw();
    if (!gun::isItemFrameBlockName(name)) return nativeDraw();

    if (!context.mImpl || !shooter::ownsClient(&context.mClientInstance)) return nativeDraw();

    try {
        auto const* blockActor = renderSource.getBlockEntity(worldPos);
        if (blockActor && (blockActor->isTypeOrDerived(BlockActorType::ItemFrame)
            || blockActor->isTypeOrDerived(BlockActorType::GlowItemFrame))) {
            auto const& frameActor = static_cast<ItemFrameBlockActor const&>(*blockActor);
            ItemInstance const& framedItem = frameActor.mItem.get();
            auto gunState          = nbt::readGun(framedItem);
            bool const isWorkbench = !gunState && workbenchrender::isWorkbenchItem(framedItem);
            bool const isDeco      = !gunState && !isWorkbench
                                  && (blockrender::isTaczDecorationItem(framedItem)
                                      || blockrender::isCustomBlockGuiItem(framedItem));
            auto identity = (gunState || isWorkbench || isDeco || nbt::isAmmoBoxItem(framedItem))
                              ? std::nullopt
                              : nbt::readItemIdentity(framedItem);
            auto& stack = context.mScreenContext.camera.worldMatrixStack.get();
            auto* light = context.mClientInstance.getLightTexture();
            if ((gunState || identity || isWorkbench || isDeco) && light && !stack.stack->empty()) {
                auto facing = block.getState<int>(VanillaStates::FacingDirection()).value_or(2);
                float rotation = frameActor.mRotation;
                bool fullbright = frameActor.mIgnoreLighting || name == "minecraft:glow_frame" || name == "glow_frame";
                auto base = glm::translate(stack.top()._m.get(), {renderPos.x, renderPos.y, renderPos.z});
                ItemFramePlacement frame{base * model::itemFrameSurfaceTransform(facing, rotation), renderSource,
                    worldPos, renderPos, *light, context.mLightVolumeManager, context.mFrameAlpha,
                    context.mIgnoresLighting && !context.mForceLightingOn, facing, rotation, fullbright};
                // The chunk mesh already contains the frame. A successful draw replaces its item pass.
                if (gunState) {
                    if (drawWorldGun(context.mItemInHandRenderer, context, nullptr, framedItem, false,
                        ItemContextFlags::None, false, false, *gunState, world, nullptr, &frame)) return;
                } else if (isWorkbench || isDeco) {
                    frame.setupLighting(context.mScreenContext);
                    auto matrix = stack.push(false);
                    matrix.stack->_isDirty = true;
                    matrix.mat->_m = frame.worldMatrix;
                    bool drawn = false;
                    try {
                        drawn = isDeco
                                  ? blockrender::renderItem(context, framedItem, workbenchrender::ItemPose::Fixed, false)
                                  : workbenchrender::renderItem(context, framedItem, workbenchrender::ItemPose::Fixed, false);
                    } catch (...) { pop(matrix); throw; }
                    pop(matrix);
                    if (drawn) return;
                } else if (drawItemFrameStandaloneItem(context, *identity, world, frame)) return;
            }
        }
    } catch (std::exception const& e) {
        std::lock_guard lock(cacheMutex);
        itemFrameFallback(e.what());
    } catch (...) {
        std::lock_guard lock(cacheMutex);
        itemFrameFallback("unknown render exception");
    }
    nativeDraw();
}

LL_TYPE_INSTANCE_HOOK(
    ThirdPersonGunHook,
    ll::memory::HookPriority::Normal,
    ItemInHandRenderer,
    &ItemInHandRenderer::renderItem,
    void,
    BaseActorRenderContext& renderContext,
    Actor&                  entity,
    ItemStack const&        item,
    bool                    posAndRotSetByJSON,
    ItemContextFlags        itemFlags,
    bool                    useMatrixAsIs,
    bool                    renderingMainHand
) {
    auto nativeDraw = [&] {
        origin(renderContext, entity, item, posAndRotSetByJSON, itemFlags, useMatrixAsIs, renderingMainHand);
    };
    auto flags = static_cast<uint8_t>(itemFlags);
    auto world = shooter::worldToken();
    if (inNativeFirstPersonRender) {
        probeNativeFirstPersonItem(renderContext, item, flags, renderingMainHand, world);
        if (renderingMainHand && world && renderContext.mImpl
            && shooter::ownsClient(&renderContext.mClientInstance)) {
            if (!item.isNull()) {
                bool const isGun = nbt::readGun(item).has_value();
                bool const isWb  = !isGun && workbenchrender::isWorkbenchItem(item);
                bool const isDec = !isGun && !isWb
                                && (blockrender::isTaczDecorationItem(item)
                                    || blockrender::isCustomBlockGuiItem(item));
                auto identity = (isGun || isWb || isDec || nbt::isAmmoBoxItem(item))
                                  ? std::nullopt
                                  : nbt::readItemIdentity(item);
                if (isGun || isWb || isDec || identity) {
                    if (isGun || (identity && identity->kind == pack::ItemKind::Gun)) {
                        return;
                    }
                    auto& stack = renderContext.mScreenContext.camera.worldMatrixStack.get();
                    if (!stack.stack->empty()) {
                        auto const& mainState = this->mHandAnimationState->at(HandSlot::Mainhand);
                        float const curH   = mainState.mHeight;
                        float const oldH   = mainState.mPreviousHeight;
                        float const alpha  = std::clamp(renderContext.mFrameAlpha, 0.f, 1.f);
                        float const height = std::clamp(oldH + (curH - oldH) * alpha, 0.f, 1.f);
                        float const equipDropY = (1.0f - height) * -1.2f;

                        float swing = 0.0f;
                        if (auto const* mob = Mob::tryGetFromEntity(const_cast<EntityContext&>(entity.getEntityContext()), false)) {
                            int const st = mob->mSwingTime;
                            swing = st > 0
                                      ? std::clamp((static_cast<float>(st) - 1.0f + alpha) / 6.0f, 0.0f, 1.0f)
                                      : std::clamp(static_cast<float>(mob->mAttackAnim), 0.0f, 1.0f);
                        }

                        glm::mat4 cleanHand = nativeFirstPersonBase.value_or(stack.top()._m.get());
                        if (swing > 1e-4f) {
                            constexpr float kPi       = 3.14159265358979323846f;
                            float const     sqrtSwing = std::sqrt(swing);
                            float const     tx        = -0.4f * std::sin(sqrtSwing * kPi);
                            float const     ty        = 0.2f * std::sin(sqrtSwing * 2.0f * kPi);
                            float const     tz        = -0.2f * std::sin(swing * kPi);
                            cleanHand                 = glm::translate(cleanHand, {tx, ty + equipDropY, tz});

                            glm::vec3 const anchor = model::workbench::firstPersonHandAnchor(true);
                            cleanHand              = glm::translate(cleanHand, anchor);
                            cleanHand = glm::rotate(
                                cleanHand, glm::radians(-std::sin(swing * swing * kPi) * 20.0f), {0.f, 1.f, 0.f}
                            );
                            cleanHand = glm::rotate(
                                cleanHand, glm::radians(-std::sin(sqrtSwing * kPi) * 20.0f), {0.f, 0.f, 1.f}
                            );
                            cleanHand = glm::rotate(
                                cleanHand, glm::radians(-std::sin(sqrtSwing * kPi) * 80.0f), {1.f, 0.f, 0.f}
                            );
                            cleanHand = glm::translate(cleanHand, -anchor);
                        } else if (std::abs(equipDropY) > 1e-5f) {
                            cleanHand = glm::translate(cleanHand, {0.f, equipDropY, 0.f});
                        }

                        auto matrix = stack.push(false);
                        matrix.stack->_isDirty = true;
                        matrix.mat->_m = cleanHand;
                        try {
                            if (isWb) {
                                workbenchrender::renderItem(
                                    renderContext, item, workbenchrender::ItemPose::FirstPersonRight, true);
                            } else if (isDec) {
                                blockrender::renderItem(
                                    renderContext, item, workbenchrender::ItemPose::FirstPersonRight, true);
                            } else if (identity) {
                                drawFirstPersonPackItem(
                                    *this, renderContext, entity, *identity, FirstPersonHand::Main, world);
                            }
                        } catch (std::exception const& e) {
                            pop(matrix);
                            logger().error("[fp-item] render failed: {}", e.what());
                            return;
                        } catch (...) {
                            pop(matrix);
                            logger().error("[fp-item] render failed");
                            return;
                        }
                        pop(matrix);
                    }
                    return;
                }
            }
        }
    }
    if ((flags & static_cast<uint8_t>(ItemContextFlags::FirstPersonPass)) && !renderingMainHand) {
        if (handleFirstPersonOffhand(*this, renderContext, entity, item, FirstPersonHand::NativeOffhand, world)) return;
    }
    bool worldPass = model::isThirdPersonWorldPass(flags);
    bool paperDollPass = model::isThirdPersonPaperDollPass(flags) && entity.isPlayer();
    if (inNativeFirstPersonRender || (!worldPass && !paperDollPass)) return nativeDraw();
    if (!world) return nativeDraw();
    bool inHand = (flags & static_cast<uint8_t>(ItemContextFlags::InHand)) != 0 || paperDollPass;
    if (worldPass && inHand && renderContext.mImpl && shooter::ownsClient(&renderContext.mClientInstance) && entity.isPlayer()) {
        try {
            drawThirdPersonHotbar(*this, renderContext, static_cast<Player&>(entity), renderingMainHand, world);
        } catch (std::exception const& e) {
            std::lock_guard lock(cacheMutex);
            thirdPersonFallback(e.what());
        } catch (...) {
            std::lock_guard lock(cacheMutex);
            thirdPersonFallback("unknown hotbar render exception");
        }
    }
    bool slungGun = false;
    try {
        if (!inHand) {
            probeThirdPersonNonHand(renderContext, item, flags, posAndRotSetByJSON, useMatrixAsIs, world);
        } else if (auto gunState = nbt::readGun(item)) {
            if ((paperDollPass || disableThirdPersonOffhandAndHotbarAtomic.load(std::memory_order_relaxed)) && !renderingMainHand) return;
            slungGun = !renderingMainHand;
            if (drawWorldGun(*this, renderContext, &entity, item, posAndRotSetByJSON, itemFlags, useMatrixAsIs,
                renderingMainHand, *gunState, world)) return;
        } else if (workbenchrender::isWorkbenchItem(item) || blockrender::isTaczDecorationItem(item)
                   || blockrender::isCustomBlockGuiItem(item)) {
            if (!renderingMainHand && entity.isPlayer()
                && nbt::readGun(static_cast<Player const&>(entity).getSelectedItem()).has_value()) return;
            model::setupHeldLighting(*this, renderContext.mScreenContext, renderContext, entity);
            auto const pose = renderingMainHand
                                ? workbenchrender::ItemPose::ThirdPersonRight
                                : workbenchrender::ItemPose::ThirdPersonLeft;
            if (blockrender::isTaczDecorationItem(item) || blockrender::isCustomBlockGuiItem(item)) {
                if (blockrender::renderItem(renderContext, item, pose, false)) return;
            } else if (workbenchrender::renderItem(renderContext, item, pose, false)) return;
        } else if (!nbt::isAmmoBoxItem(item)) {
            if (auto identity = nbt::readItemIdentity(item)) {
                if (!renderingMainHand && entity.isPlayer()
                    && nbt::readGun(static_cast<Player const&>(entity).getSelectedItem()).has_value()) return;
                if (drawThirdPersonStandaloneItem(*this, renderContext, entity, itemFlags, renderingMainHand, *identity, world)) return;
            }
        }
    } catch (std::exception const& e) {
        std::lock_guard lock(cacheMutex);
        thirdPersonFallback(e.what());
    } catch (...) {
        std::lock_guard lock(cacheMutex);
        thirdPersonFallback("unknown render exception");
    }
    if (!slungGun) nativeDraw();
}

float compareWithPreviousRenderTransform(Player const& player, glm::mat4 const& modelRoot) {
    auto const& previous = player.mPreviousRenderTransform.get();
    if (!previous.has_value()) return -1.f;
    glm::mat4 const expected = (*previous) * glm::scale(glm::mat4(1.f), glm::vec3(16.f));
    float maxDiff = 0.f;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float const actual = modelRoot[col][row];
            float const target = expected[col][row];
            if (!std::isfinite(actual) || !std::isfinite(target)) return -1.f;
            maxDiff = std::max(maxDiff, std::abs(actual - target));
        }
    }
    return maxDiff;
}

void drawPaperDollSlungGuns(BaseActorRenderContext& renderContext, ActorRenderData const& actorRenderData,
    Player& player, uint64_t world) {
    if (disableThirdPersonOffhandAndHotbarAtomic.load(std::memory_order_relaxed)) return;
    auto& screen = renderContext.mScreenContext;
    auto& stack = screen.camera.worldMatrixStack.get();
    if (stack.stack->empty()) return;

    auto const entryMatrix = stack.top()._m.get();
    auto const& pos = actorRenderData.position.get();
    float const alpha = renderContext.mFrameAlpha;
    float const bodyYaw = player.getInterpolatedBodyRot(alpha);
    auto const dmgGlide = ActorRenderData::getDamageOrGlidingXYRotation(player, alpha, false);
    auto const modelRoot = model::paperDollPlayerModelRoot(entryMatrix, {pos.x, pos.y, pos.z}, bodyYaw, dmgGlide);
    HashedString const kIsPaperdoll{"is_paperdoll"};
    auto const& isPaperdollArg = actorRenderData.mVariables.getMolangVariable(
        kIsPaperdoll.getHash(), kIsPaperdoll.c_str());
    bool const isInventoryPaperdoll = isPaperdollArg.mType == MolangScriptArgType::Float
        && float(isPaperdollArg.mPOD.mFloat) > 0.5f;
    model::SlungBodyPose const bodyPose = isInventoryPaperdoll
        ? model::SlungBodyPose{}
        : readSlungBodyPose(player, alpha);
    PaperDollSlungPlacement const slungPlacement{
        modelRoot, bodyPose, compareWithPreviousRenderTransform(player, modelRoot)};

    auto& renderer = renderContext.mItemInHandRenderer;
    auto const& offhand = player.getOffhandSlot();
    if (!offhand.isNull()) {
        if (auto gunState = nbt::readGun(offhand)) {
            drawWorldGun(renderer, renderContext, &player, offhand, false, ItemContextFlags::UIPass, false,
                false, *gunState, world, nullptr, nullptr, std::nullopt, &slungPlacement);
        }
    }

    auto const& inventory = player.getInventory();
    int const selected = player.getSelectedItemSlot();
    int const slots = std::min(9, inventory.getContainerSize());
    for (int slot = 0; slot < slots; ++slot) {
        if (slot == selected) continue;
        auto const& item = inventory.getItem(slot);
        if (item.isNull()) continue;
        if (auto gunState = nbt::readGun(item)) {
            drawWorldGun(renderer, renderContext, &player, item, false, ItemContextFlags::UIPass, false,
                false, *gunState, world, nullptr, nullptr, slot, &slungPlacement);
        }
    }
}

void applyTargetMinecartHitbox(Actor& actor) {
    auto& ctx = actor.getEntityContext();
    if (auto off = ctx.tryGetComponent<OffsetsComponent>()) {
        off->mHeightOffset = 0.35f;
    }
    if (auto box = ctx.tryGetComponent<AABBShapeComponent>()) {
        auto const& bb  = box->mAABB.get();
        float const h   = bb.max.y - bb.min.y;
        auto const& dim = box->mBBDim.get();
        if (std::abs(dim.x - 0.75f) > 1e-3f || std::abs(dim.y - 2.4f) > 1e-3f || std::abs(h - 2.4f) > 1e-2f) {
            box->mBBDim     = Vec2{0.75f, 2.4f};
            Vec3 const& pos = actor.getPosition();
            box->mAABB      = AABB{
                Vec3{pos.x - 0.375f, pos.y - 0.35f, pos.z - 0.375f},
                Vec3{pos.x + 0.375f, pos.y - 0.35f + 2.4f, pos.z + 0.375f}
            };
        }
    }
}

void updateTargetMinecartClientState(
    BlockSource const* region,
    Actor&             actor,
    ActorRenderData*   optionalRenderData,
    float              frameAlpha
) {
    applyTargetMinecartHitbox(actor);

    auto& minecart = static_cast<Minecart&>(actor);
    float yaw      = actor.getInterpolatedBodyRot(frameAlpha);
    if (!std::isfinite(yaw)) yaw = actor.getRotation().y;
    if (!std::isfinite(yaw)) yaw = 0.0f;

    float railSlope = 0.0f;
    float offLocalX = 0.0f;
    float offLocalY = 0.0f;
    float offLocalZ = 0.0f;

    Vec3 const interpPos = actor.getInterpolatedPosition(frameAlpha);
    Vec3       snapped{};
    if (region && RailMovementUtility::getPos(*region, snapped, interpPos)) {
        Vec3 pPlus{};
        if (!RailMovementUtility::getPosOffs(*region, pPlus, interpPos, 0.3f)) {
            pPlus = snapped;
        }
        Vec3 pMinus{};
        if (!RailMovementUtility::getPosOffs(*region, pMinus, interpPos, -0.3f)) {
            pMinus = snapped;
        }
        Vec3 const  tang{pMinus.x - pPlus.x, pMinus.y - pPlus.y, pMinus.z - pPlus.z};
        float const len = std::sqrt(tang.x * tang.x + tang.y * tang.y + tang.z * tang.z);
        if (len > 0.0001f) {
            float const nx = tang.x / len;
            float const ny = tang.y / len;
            float const nz = tang.z / len;
            yaw            = std::atan2(nz, nx) * 57.2957795f;
            railSlope      = std::atan(ny) * 73.0f;
        }
        // Vanilla MinecartAdditionalRendering::preRender (0x145a2256e..0x145a2279e):
        // Flat resting railPos.y is by + 0.5 while Minecart interpPos.y is by + 0.4125 (delta +0.0875).
        float const wx  = snapped.x - interpPos.x;
        float const wy  = (pPlus.y + pMinus.y) * 0.5f - interpPos.y - 0.0875f;
        float const wz  = snapped.z - interpPos.z;
        float const rad = glm::radians(180.0f - yaw);
        float const cs  = std::cos(rad);
        float const sn  = std::sin(rad);
        offLocalX       = wz * sn - wx * cs;
        offLocalY       = wy;
        offLocalZ       = wx * sn + wz * cs;
    }

    minecart.mRailRenderRot = yaw;
    if (optionalRenderData) {
        optionalRenderData->rotation.get().y = yaw;
    }

    auto setMolang = [&](char const* name, float val) {
        HashedString const    hs{name};
        MolangScriptArg const arg{val};
        actor.mMolangVariables->setMolangVariable(hs.getHash(), hs.c_str(), arg);
        if (optionalRenderData) {
            optionalRenderData->mVariables.setMolangVariable(hs.getHash(), hs.c_str(), arg);
        }
    };
    setMolang("variable.rail_rotation", railSlope);
    setMolang("variable.rail_offset_x", offLocalX);
    setMolang("variable.rail_offset_y", offLocalY);
    setMolang("variable.rail_offset_z", offLocalZ);
}

LL_TYPE_INSTANCE_HOOK(
    PaperDollSlungGunHook,
    ll::memory::HookPriority::Normal,
    DataDrivenRenderer,
    &DataDrivenRenderer::$render,
    void,
    BaseActorRenderContext& renderContext,
    ActorRenderData&        actorRenderData
) {
    int const depth = paperDollSlungDepth;
    struct DepthGuard {
        int& value;
        explicit DepthGuard(int& v) : value(v) { ++value; }
        ~DepthGuard() { --value; }
    } depthGuard{paperDollSlungDepth};

    Actor*     actor = actorRenderData.mActor;
    auto const world = shooter::worldToken();
    if (!this->mIsAttachable && depth == 0 && actorRenderData.mItemStack == nullptr
        && actor && actor->getTypeName() == "tacz:target_minecart"
        && shooter::ownsClient(&renderContext.mClientInstance)) {
        if (!renderContext.mScreenContext.isDrawingUI) {
            int const maxDist = config::clientConfig().targetRenderDistance;
            if (maxDist <= 0) return;
            if (auto* lp = renderContext.mClientInstance.getLocalPlayer()) {
                Vec3 const& lpPos = lp->getPosition();
                Vec3 const& tp    = actor->getPosition();
                double const dx   = static_cast<double>(tp.x) - static_cast<double>(lpPos.x);
                double const dy   = static_cast<double>(tp.y) - static_cast<double>(lpPos.y);
                double const dz   = static_cast<double>(tp.z) - static_cast<double>(lpPos.z);
                if (dx * dx + dy * dy + dz * dz > static_cast<double>(maxDist) * static_cast<double>(maxDist)) {
                    return;
                }
            }
        }
        try {
            updateTargetMinecartClientState(
                &actor->getDimensionBlockSource(), *actor, &actorRenderData, renderContext.mFrameAlpha
            );
        } catch (...) {}
    }

    bool const thermalTrack = !this->mIsAttachable
                           && !renderContext.mScreenContext.isDrawingUI
                           && !actorRenderData.mIsInUI
                           && tlThermalActorDepth == 0
                           && actor
                           && isThermalCaptureWanted()
                           && isActorThermalCandidate(*actor);
    if (thermalTrack) {
        thermalCapture.dataDrivenHits.fetch_add(1, std::memory_order_relaxed);
    }
    struct ThermalGuard {
        bool        active = false;
        std::string prevType;
        explicit ThermalGuard(bool en, Actor const* a) : active(en) {
            if (active) {
                ++tlThermalActorDepth;
                prevType           = std::move(tlThermalActorType);
                tlThermalActorType = a ? a->getTypeName() : std::string();
            }
        }
        ~ThermalGuard() {
            if (active) {
                --tlThermalActorDepth;
                tlThermalActorType = std::move(prevType);
            }
        }
    } thermalGuard{thermalTrack, actor};

    origin(renderContext, actorRenderData);

    if (this->mIsAttachable || depth != 0 || actorRenderData.mItemStack != nullptr
        || !actor || !actor->isPlayer() || !renderContext.mScreenContext.isDrawingUI
        || !actor->mIsRenderingInUI || world == 0
        || !shooter::ownsClient(&renderContext.mClientInstance)) {
        return;
    }

    try {
        drawPaperDollSlungGuns(renderContext, actorRenderData, static_cast<Player&>(*actor), world);
    } catch (std::exception const& e) {
        std::lock_guard lock(cacheMutex);
        paperDollSlungFallback(e.what());
    } catch (...) {
        std::lock_guard lock(cacheMutex);
        paperDollSlungFallback("unknown render exception");
    }
}

LL_TYPE_INSTANCE_HOOK(
    TargetMinecartRenderV2Hook,
    ll::memory::HookPriority::Normal,
    DataDrivenRendererV2,
    &DataDrivenRendererV2::generateFrame,
    uint,
    GameplayRelatedRenderData const& renderData
) {
    BaseActorRenderContext* ctx = renderData.mContext;
    if (ctx && shooter::worldToken() != 0 && shooter::ownsClient(&ctx->mClientInstance)) {
        int const maxDist = config::clientConfig().targetRenderDistance;
        double const maxDistSq = static_cast<double>(std::max(0, maxDist)) * static_cast<double>(std::max(0, maxDist));
        LocalPlayer* lp = !ctx->mScreenContext.isDrawingUI ? ctx->mClientInstance.getLocalPlayer() : nullptr;
        auto& reqs = const_cast<std::vector<RequestedDataDrivenRender>&>(this->mRequestedActors.get());
        if (lp) {
            static_assert(sizeof(RequestedDataDrivenRender) == 24);
            Vec3 const& lpPos    = lp->getPosition();
            size_t      writeIdx = 0;
            for (size_t readIdx = 0; readIdx < reqs.size(); ++readIdx) {
                Actor* actor = reqs[readIdx].mActor;
                bool   erase = false;
                if (actor && actor->getTypeName() == "tacz:target_minecart") {
                    if (maxDist <= 0) {
                        erase = true;
                    } else {
                        Vec3 const&  tp = actor->getPosition();
                        double const dx = static_cast<double>(tp.x) - static_cast<double>(lpPos.x);
                        double const dy = static_cast<double>(tp.y) - static_cast<double>(lpPos.y);
                        double const dz = static_cast<double>(tp.z) - static_cast<double>(lpPos.z);
                        erase           = (dx * dx + dy * dy + dz * dz) > maxDistSq;
                    }
                }
                if (!erase) {
                    if (writeIdx != readIdx) {
                        // RequestedDataDrivenRender::mHandle (+0x00..+0x07) is an empty-stub TypedStorage<8,8>
                        // in LeviLamina; C++ element assignment skips mHandle and swaps actor models across entities.
                        std::memcpy(
                            static_cast<void*>(&reqs[writeIdx]),
                            static_cast<void const*>(&reqs[readIdx]),
                            sizeof(RequestedDataDrivenRender)
                        );
                    }
                    ++writeIdx;
                }
            }
            while (reqs.size() > writeIdx) {
                reqs.pop_back();
            }
        }
        for (auto const& req : reqs) {
            Actor* actor = req.mActor;
            if (!actor || actor->getTypeName() != "tacz:target_minecart") continue;
            try {
                updateTargetMinecartClientState(
                    &actor->getDimensionBlockSource(), *actor, nullptr, ctx->mFrameAlpha
                );
            } catch (...) {}
        }
    }
    return origin(renderData);
}

LL_TYPE_INSTANCE_HOOK(
    FirstPersonObjectHook,
    ll::memory::HookPriority::Normal,
    ItemInHandRenderer,
    &ItemInHandRenderer::renderObject,
    void,
    BaseActorRenderContext&       renderContext,
    ItemRenderCall const&         renderObject,
    dragon::RenderMetadata const& renderMetadata,
    ItemContextFlags              itemFlags
) {
    pbr::captureRenderMetadata(renderMetadata);
    auto isTaczCustomItem = [](ItemStack const& stack) -> bool {
        if (stack.isNull()) return false;
        if (nbt::readGun(stack).has_value()) return true;
        if (workbenchrender::isWorkbenchItem(stack)) return true;
        if (blockrender::isTaczDecorationItem(stack) || blockrender::isCustomBlockGuiItem(stack)) return true;
        if (nbt::isAmmoBoxItem(stack)) return true;
        return nbt::readItemIdentity(stack).has_value();
    };
    auto interceptFirstPerson = [&] {
        auto world = shooter::worldToken();
        if (!world || !renderContext.mImpl || !shooter::ownsClient(&renderContext.mClientInstance)) return false;
        auto* player = renderContext.mClientInstance.getLocalPlayer();
        if (!player) return false;

        bool mainNull = player->getSelectedItem().isNull();
        auto& stack = renderContext.mScreenContext.camera.worldMatrixStack.get();
        bool hasLocal = nativeFirstPersonBaseInv && !stack.stack->empty();
        float localX = 0.f;
        if (hasLocal) {
            glm::mat4 local = *nativeFirstPersonBaseInv * stack.top()._m.get();
            localX = local[3].x;
        }
        bool isOffhand = mainNull || (hasLocal && localX < 0.f);
        if (!isOffhand) {
            auto const& mainState = this->mHandAnimationState->at(HandSlot::Mainhand);
            auto const& stateItem = mainState.mItem.get();
            ItemStack const& mainCandidate = stateItem.isNull() ? player->getSelectedItem() : stateItem;
            return isTaczCustomItem(mainCandidate);
        }

        auto const& offhand = player->getOffhandSlot();
        bool const isWorkbench = workbenchrender::isWorkbenchItem(offhand);
        bool const isDeco      = !isWorkbench
                              && (blockrender::isTaczDecorationItem(offhand) || blockrender::isCustomBlockGuiItem(offhand));
        auto identity = (isWorkbench || isDeco || nbt::isAmmoBoxItem(offhand))
                          ? std::nullopt
                          : nbt::readItemIdentity(offhand);
        if (!identity && !isWorkbench && !isDeco) return false;
        if (identity) probeNativeFirstPersonObject(renderContext, *identity, mainNull, localX, isOffhand, itemFlags, world);
        if (isWorkbench || isDeco) {
            return handleFirstPersonOffhand(*this, renderContext, *player, offhand, FirstPersonHand::NativeOffhand, world);
        }
        if (identity->kind == pack::ItemKind::Gun) return true;
        if (identity->kind == pack::ItemKind::Attachment || identity->kind == pack::ItemKind::Ammo) {
            return handleFirstPersonOffhand(*this, renderContext, *player, offhand, FirstPersonHand::NativeOffhand, world);
        }
        return false;
    };
    if (inNativeFirstPersonRender) {
        try {
            if (interceptFirstPerson()) return;
        } catch (std::exception const& e) {
            logFirstPersonOffhandFailure(e.what());
        } catch (...) {
            logFirstPersonOffhandFailure("unknown render exception");
        }
    }
    origin(renderContext, renderObject, renderMetadata, itemFlags);
}

// Deliberately no global Mesh::_renderMesh hook: LL's by-value TextureList is an opaque
// empty static_vector placeholder, not an ABI-safe native container. Call-site counters
// above observe only our fully typed renderMesh(..., TextureVariant const&, ...) call.
LL_TYPE_INSTANCE_HOOK(
    FirstPersonGunHook,
    ll::memory::HookPriority::Normal,
    ItemInHandRenderer,
    &ItemInHandRenderer::renderFirstPerson,
    void,
    BaseActorRenderContext& context,
    Matrix const&           previousProjection,
    ItemContextFlags        flags
) {
    static std::unordered_map<uintptr_t, bool> gunBypassedByClient;

    auto world = shooter::worldToken();
    bool mainHandGun = false;
    try {
        auto handBase = consumeHandTurn(context.mClientInstance, context.mScreenContext); // validate PRE-push, once
        mainHandGun = drawGun(*this, context, handBase);
    } catch (std::exception const& e) {
        logger().error("First-person gun render failed: {}", e.what());
    } catch (...) {
        logger().error("First-person gun render failed");
    }

    bool const   ownsClient    = world && shooter::ownsClient(&context.mClientInstance);
    LocalPlayer* localPlayer   = ownsClient ? context.mClientInstance.getLocalPlayer() : nullptr;
    bool const   selectedIsGun = localPlayer && nbt::readGun(localPlayer->getSelectedItem()).has_value();
    auto const   pose          = anim::snapshot();
    bool const   hasGunResources = model::canUseGunRenderResources(world, pose.world, pose.gun.has_value());
    bool const   bypassOrigin  = mainHandGun || selectedIsGun || hasGunResources;

    uintptr_t const clientKey = reinterpret_cast<uintptr_t>(&context.mClientInstance);
    if (bypassOrigin) {
        gunBypassedByClient[clientKey] = true;
        if (ownsClient) scopeprobe::drawFirstPersonStencilTest(context, resourceKey ? resourceKey->lighting : 0);
        return;
    }

    bool& wasGunBypassedLastFrame = gunBypassedByClient[clientKey];
    if (wasGunBypassedLastFrame && localPlayer) {
        // Verified HandAnimationState layout from Minecraft.Windows.exe 0x531625c / 0x5317368:
        // +0x00 ItemStack (152B), +0x98 int mSlot, +0x9c float mHeight, +0xa0 float mOldHeight.
        static_assert(sizeof(ItemStack) == 152);
        static_assert(sizeof(ItemInHandRenderer::HandAnimationState) == 168);
        static_assert(offsetof(ItemInHandRenderer::HandAnimationState, mItem) == 0);
        static_assert(offsetof(ItemInHandRenderer::HandAnimationState, mSlot) == 152);
        static_assert(offsetof(ItemInHandRenderer::HandAnimationState, mHeight) == 156);
        static_assert(offsetof(ItemInHandRenderer::HandAnimationState, mPreviousHeight) == 160);

        auto& mainState = this->mHandAnimationState->at(HandSlot::Mainhand);
        mainState.mItem.get()     = localPlayer->getSelectedItem();
        mainState.mSlot           = localPlayer->getSelectedItemSlot();
        mainState.mHeight         = 0.0f;
        mainState.mPreviousHeight = 0.0f;
    }
    wasGunBypassedLastFrame = false;

    struct NativeFirstPersonScope {
        bool previous = std::exchange(inNativeFirstPersonRender, true);
        std::optional<glm::mat4> previousBase = std::exchange(nativeFirstPersonBase, std::nullopt);
        std::optional<glm::mat4> previousBaseInv = std::exchange(nativeFirstPersonBaseInv, std::nullopt);
        ~NativeFirstPersonScope() {
            nativeFirstPersonBase = previousBase;
            nativeFirstPersonBaseInv = previousBaseInv;
            inNativeFirstPersonRender = previous;
        }
    } nativeFirstPersonScope;
    auto& stack = context.mScreenContext.camera.worldMatrixStack.get();
    if (!stack.stack->empty()) {
        nativeFirstPersonBase = stack.top()._m.get();
        nativeFirstPersonBaseInv = glm::inverse(*nativeFirstPersonBase);
    }
    origin(context, previousProjection, flags);
    if (ownsClient) {
        auto* fb       = renderDragonFrameBuilder();
        int   lighting = fb && fb->isRayTracingEnabled() ? 1 : (fb && fb->isDeferredEnabled() ? 2 : 0);
        scopeprobe::drawFirstPersonStencilTest(context, lighting);
    }
    return;
}

// Native hand-pass bobView bobs the world matrix our gun draws on; Java TACZ cancels only this hand-pass bob.
LL_TYPE_INSTANCE_HOOK(
    HandViewBobHook,
    ll::memory::HookPriority::Normal,
    LevelRendererPlayer,
    &LevelRendererPlayer::bobView,
    void,
    Matrix& mv,
    float   alpha
) {
    auto session = shooter::worldToken();
    if (session) {
        auto hud = anim::hudState();
        if (model::canUseGunRenderResources(session, hud.world, hud.gun.has_value())) {
            // NOT the original TACZ implementation (Bedrock adaptation): Java TACZ keeps
            // vanilla's xBob/yBob hand lag and appends inverse -0.1 rotations. We render
            // from the pre-turn-sway hand matrix instead, then re-apply Java's net residual
            // C=Rx(a)*Ry(b)*Rx(-a)*Ry(-b) in base * projection correction * H * C * placement
            // order. Java's H precedes lag: ItemInHandRendererMixin.java:34-36,
            // GunItemRendererWrapper.java:144-156,185-206. Never apply the inverse rotations
            // alone to this already-unswayed matrix. The native parent is never overwritten.
            if (shooter::ownsClient(&mClientInstance) && hud.client==reinterpret_cast<uintptr_t>(&mClientInstance))
                captureHandTurn(mClientInstance,mv);
            return; // retain 0.4.1's hand-bob suppression, including put-away
        }
    }
    origin(mv, alpha);
}

bool hooked = false;
bool firstPersonObjectHookOk = false;
bool bobHooked = false;
bool thirdPersonHooked = false;
bool paperDollSlungHooked = false;
bool targetMinecartV2Hooked    = false;
bool thermalV2TryAddHooked     = false;
bool thermalActorRenderHooked  = false;
bool thermalActorRender6Hooked = false;
bool thermalSkinnedDrawHooked  = false;
bool droppedItemHooked = false;
bool itemFrameHooked = false;

LL_TYPE_INSTANCE_HOOK(
    ThermalV2TryAddActorHook,
    ll::memory::HookPriority::Normal,
    DataDrivenRendererV2,
    &DataDrivenRendererV2::tryAddActor,
    bool,
    Actor&                                actor,
    std::shared_ptr<ActorRenderer> const& renderer,
    ShadowContext                         shadowContext
) {
    if (isThermalCaptureWanted()) {
        thermalCapture.tryAddSeen.fetch_add(1, std::memory_order_relaxed);
        thermalCapture.shadowCtxMask.fetch_or(
            1u << (static_cast<uint32_t>(shadowContext) & 31u),
            std::memory_order_relaxed
        );
        if (isThermalMainPass(shadowContext)) {
            if (isActorThermalCandidate(actor)) {
                // Force active thermal candidates to render via ActorRenderDispatcher -> SkinnedMesh::draw for live pose capture.
                thermalCapture.tryAddRouted.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            if (!thermalCapture.loggedFirstAtomic.load(std::memory_order_relaxed)) {
                std::lock_guard lock(thermalCapture.mutex);
                if (!thermalCapture.loggedFirst && thermalCapture.rejectedSamples.size() < 220) {
                    std::string const tname = actor.getTypeName();
                    if (!tname.empty() && thermalCapture.rejectedSamples.find(tname + "(") == std::string::npos) {
                        if (!thermalCapture.rejectedSamples.empty()) thermalCapture.rejectedSamples += ",";
                        thermalCapture.rejectedSamples += fmt::format(
                            "{}({}{}{}{}{})",
                            tname,
                            actor.isAlive() ? 1 : 0,
                            actor.isInvisible() ? 1 : 0,
                            actor.isSpectator() ? 1 : 0,
                            actor.hasCategory(ActorCategory::Mob) ? 1 : 0,
                            actor.hasType(ActorType::Mob) ? 1 : 0
                        );
                    }
                }
            }
        }
    }
    return origin(actor, renderer, shadowContext);
}

LL_TYPE_INSTANCE_HOOK(
    ThermalActorRenderHook,
    ll::memory::HookPriority::Low,
    ActorRenderDispatcher,
    static_cast<ActorRender3Fn>(&ActorRenderDispatcher::render),
    void,
    BaseActorRenderContext& entityRenderContext,
    Actor&                  entity,
    bool                    ignoreLighting
) {
    bool const thermalTrack = !entityRenderContext.mScreenContext.isDrawingUI
                           && tlThermalActorDepth == 0
                           && isThermalCaptureWanted()
                           && isActorThermalCandidate(entity);
    if (thermalTrack) {
        thermalCapture.actorRenderHits.fetch_add(1, std::memory_order_relaxed);
    }
    struct Guard {
        bool        active = false;
        std::string prevType;
        explicit Guard(bool en, Actor const& a) : active(en) {
            if (active) {
                ++tlThermalActorDepth;
                prevType           = std::move(tlThermalActorType);
                tlThermalActorType = a.getTypeName();
            }
        }
        ~Guard() {
            if (active) {
                --tlThermalActorDepth;
                tlThermalActorType = std::move(prevType);
            }
        }
    } const guard{thermalTrack, entity};

    origin(entityRenderContext, entity, ignoreLighting);
}

LL_TYPE_INSTANCE_HOOK(
    ThermalActorRender6Hook,
    ll::memory::HookPriority::Low,
    ActorRenderDispatcher,
    static_cast<ActorRender6Fn>(&ActorRenderDispatcher::render),
    void,
    BaseActorRenderContext& entityRenderContext,
    Actor&                  entity,
    Vec3 const&             cameraTargetPos,
    Vec3 const&             pos,
    Vec2 const&             rot,
    bool                    ignoreLighting
) {
    bool const thermalTrack = !entityRenderContext.mScreenContext.isDrawingUI
                           && tlThermalActorDepth == 0
                           && isThermalCaptureWanted()
                           && isActorThermalCandidate(entity);
    if (thermalTrack) {
        thermalCapture.actorRenderHits.fetch_add(1, std::memory_order_relaxed);
    }
    struct Guard {
        bool        active = false;
        std::string prevType;
        explicit Guard(bool en, Actor const& a) : active(en) {
            if (active) {
                ++tlThermalActorDepth;
                prevType           = std::move(tlThermalActorType);
                tlThermalActorType = a.getTypeName();
            }
        }
        ~Guard() {
            if (active) {
                --tlThermalActorDepth;
                tlThermalActorType = std::move(prevType);
            }
        }
    } const guard{thermalTrack, entity};

    origin(entityRenderContext, entity, cameraTargetPos, pos, rot, ignoreLighting);
}

void appendPositionsAsFlatTris(
    std::span<glm::vec3 const> pos,
    std::span<glm::vec2 const> uvs,
    std::span<uint16_t const>  boneIds,
    uint16_t                   fallbackBone,
    std::span<uint32_t const>  indices,
    bool                       isQuad,
    std::vector<glm::vec3>&    outPos,
    std::vector<uint16_t>&     outBones,
    std::vector<glm::vec2>&    outUVs
) {
    if (pos.empty()) return;
    auto pushV = [&](uint32_t idx) {
        outPos.push_back(pos[idx]);
        outBones.push_back(idx < boneIds.size() ? boneIds[idx] : fallbackBone);
        outUVs.push_back(idx < uvs.size() ? uvs[idx] : glm::vec2{0.0f, 0.0f});
    };
    auto pushTri = [&](uint32_t ia, uint32_t ib, uint32_t ic) {
        if (ia >= pos.size() || ib >= pos.size() || ic >= pos.size()) return;
        pushV(ia);
        pushV(ib);
        pushV(ic);
    };
    if (!indices.empty()) {
        size_t const step = isQuad ? 4u : 3u;
        for (size_t i = 0; i + step <= indices.size(); i += step) {
            uint32_t const i0 = indices[i];
            uint32_t const i1 = indices[i + 1];
            uint32_t const i2 = indices[i + 2];
            pushTri(i0, i1, i2);
            if (isQuad) {
                uint32_t const i3 = indices[i + 3];
                if (i3 != i2 && i3 < pos.size() && i2 < pos.size()) {
                    glm::vec3 const d32 = pos[i3] - pos[i2];
                    if (glm::dot(d32, d32) > 1e-12f) {
                        pushTri(i0, i2, i3);
                    }
                }
            }
        }
    } else {
        uint32_t const total = static_cast<uint32_t>(pos.size());
        uint32_t const step  = isQuad ? 4u : 3u;
        for (uint32_t i = 0; i + step <= total; i += step) {
            pushTri(i, i + 1, i + 2);
            if (isQuad) {
                glm::vec3 const d32 = pos[i + 3] - pos[i + 2];
                if (glm::dot(d32, d32) > 1e-12f) {
                    pushTri(i, i + 2, i + 3);
                }
            }
        }
    }
}

std::shared_ptr<ThermalSkinnedMeshCacheEntry const> buildThermalSkinnedCacheEntry(
    SkinnedMesh const& skinned,
    ScreenContext&     screenContext,
    size_t             boneCount
) {
    auto        entry = std::make_shared<ThermalSkinnedMeshCacheEntry>();
    auto const& parts = skinned.mSkinnedParts.get();
    entry->partCount     = parts.size();
    entry->firstPart     = parts.empty() ? nullptr : parts[0];
    entry->vertexCount   = skinned.mVertexCount;
    entry->totalVertices = skinned.mTotalVertices;

    auto extractMeshData = [&](mce::Mesh const& mesh, bool defaultIsQuad) {
        if (!mesh.isValid()) return;
        auto const& md  = mesh.mMeshData.get();
        auto const& pos = md.mPositions.get();
        if (pos.empty()) return;
        mce::PrimitiveMode const pm     = md.mMode;
        bool const               isQuad = (pm == mce::PrimitiveMode::QuadList)
                                       || (pm == mce::PrimitiveMode::None && defaultIsQuad);
        appendPositionsAsFlatTris(
            pos,
            md.mTextureUVs[0].get(),
            md.mBoneId0s.get(),
            0,
            md.mIndices.get(),
            isQuad,
            entry->triPositions,
            entry->triBoneIds,
            entry->triUVs
        );
    };
    extractMeshData(skinned.mSkinnedMeshQuads.get(), true);
    extractMeshData(skinned.mSkinnedMeshTris.get(), false);
    if (!entry->triPositions.empty()) {
        entry->sourceKind = 1;
        return entry;
    }

    if (!parts.empty()) {
        entry->sourceKind = 2;
        for (size_t pi = 0; pi < parts.size(); ++pi) {
            ModelPart* part = parts[pi];
            if (!part || part->mNeverRender) continue;
            int const      rawPartIdx = part->mPartIndex;
            uint16_t const boneIdx =
                (rawPartIdx >= 0 && (boneCount == 0 || static_cast<size_t>(rawPartIdx) < boneCount))
                    ? static_cast<uint16_t>(rawPartIdx)
                    : static_cast<uint16_t>(pi);
            if (!part->mCubes.get().empty()) {
                Tessellator batch(screenContext.tessellator.mBufferResourceService);
                batch.begin(
                    {},
                    mce::PrimitiveMode::QuadList,
                    static_cast<int>(part->mCubes.get().size() * 24u),
                    false
                );
                batch.color(1.f, 1.f, 1.f, 1.f);
                part->compileCubes(batch);
                {
                    auto const& md  = batch.mMeshData.get();
                    auto const& pos = md.mPositions.get();
                    if (!pos.empty()) {
                        mce::PrimitiveMode const pm     = md.mMode;
                        bool const               isQuad = (pm == mce::PrimitiveMode::QuadList)
                                                       || (pm == mce::PrimitiveMode::None);
                        appendPositionsAsFlatTris(
                            pos,
                            md.mTextureUVs[0].get(),
                            {},
                            boneIdx,
                            md.mIndices.get(),
                            isQuad,
                            entry->triPositions,
                            entry->triBoneIds,
                            entry->triUVs
                        );
                    }
                }
                auto unusedMesh = batch.end(
                    Tessellator::UploadMode::Never,
                    "tacz thermal",
                    SupplementaryFieldAutoGenerationMode{}
                );
                (void)unusedMesh;
            }
            auto const& poly    = part->mPolyMesh.get();
            auto const& polyPos = poly.mPositions.get();
            auto const& polyUVs = poly.mUVs.get();
            if (!polyPos.empty()) {
                auto pushPolyV = [&](uint posIdx, uint uvIdx) {
                    Vec3 const& v = polyPos[posIdx];
                    entry->triPositions.emplace_back(v.x, v.y, v.z);
                    entry->triBoneIds.push_back(boneIdx);
                    if (uvIdx < polyUVs.size()) {
                        Vec2 const& u = polyUVs[uvIdx];
                        entry->triUVs.emplace_back(u.x, u.y);
                    } else {
                        entry->triUVs.emplace_back(0.0f, 0.0f);
                    }
                };
                for (auto const& tri : poly.mTris.get()) {
                    uint const i0 = tri[0].mPositionIndex;
                    uint const i1 = tri[1].mPositionIndex;
                    uint const i2 = tri[2].mPositionIndex;
                    if (i0 < polyPos.size() && i1 < polyPos.size() && i2 < polyPos.size()) {
                        pushPolyV(i0, tri[0].mUVIndex);
                        pushPolyV(i1, tri[1].mUVIndex);
                        pushPolyV(i2, tri[2].mUVIndex);
                    }
                }
                for (auto const& q : poly.mQuads.get()) {
                    uint const i0 = q[0].mPositionIndex;
                    uint const i1 = q[1].mPositionIndex;
                    uint const i2 = q[2].mPositionIndex;
                    uint const i3 = q[3].mPositionIndex;
                    if (i0 < polyPos.size() && i1 < polyPos.size() && i2 < polyPos.size() && i3 < polyPos.size()) {
                        pushPolyV(i0, q[0].mUVIndex);
                        pushPolyV(i1, q[1].mUVIndex);
                        pushPolyV(i2, q[2].mUVIndex);
                        pushPolyV(i0, q[0].mUVIndex);
                        pushPolyV(i2, q[2].mUVIndex);
                        pushPolyV(i3, q[3].mUVIndex);
                    }
                }
            }
        }
    }
    return entry;
}

ThermalMatFlags resolveThermalMatFlags(MaterialVariants const& materialVariants) {
    auto const& matInfo = materialVariants.mSkinningMaterialPtr.get().mRenderMaterialInfoPtr;
    auto const* rm      = matInfo ? matInfo->mPtr.get() : nullptr;
    if (!rm) return {};
    {
        std::lock_guard lock(thermalCapture.mutex);
        if (auto it = thermalCapture.matAlphaCache.find(rm); it != thermalCapture.matAlphaCache.end()) {
            return it->second;
        }
    }
    ThermalMatFlags flags;
    auto const& defines = rm->mDefines.get();
    flags.hasAlphaTest  = defines.contains("ALPHA_TEST");
    flags.isMaskedMulti = defines.contains("MASKED_MULTITEXTURE");
    flags.isEmissive    = defines.contains("USE_EMISSIVE");
    {
        std::lock_guard lock(thermalCapture.mutex);
        if (thermalCapture.matAlphaCache.size() >= 2048u) {
            thermalCapture.matAlphaCache.clear();
        }
        thermalCapture.matAlphaCache.emplace(rm, flags);
    }
    return flags;
}

bool isRgba4BppFormat(mce::TextureFormat fmt) {
    return fmt == mce::TextureFormat::R8g8b8a8Unorm || fmt == mce::TextureFormat::R8g8b8a8UnormSrgb
        || fmt == mce::TextureFormat::B8g8r8a8Unorm || fmt == mce::TextureFormat::B8g8r8a8UnormSrgb;
}

ThermalAlphaMaskEntry resolveThermalAlphaMask(
    ClientPBRTextureData const& textureData,
    ThermalMatFlags const&      flags
) {
    ThermalAlphaMaskEntry opaqueResult;
    opaqueResult.ready     = true;
    opaqueResult.allOpaque = true;
    if (!flags.hasAlphaTest) return opaqueResult;

    pbr::ClientPbrTextureDataPod pod;
    std::memcpy(&pod, &textureData, sizeof(pod));
    void const* blk0 = (pod.color && pod.color->mResourcePointerBlock) ? pod.color->mResourcePointerBlock.get() : nullptr;
    if (!blk0) return opaqueResult;
    void const* blk1 = (flags.isMaskedMulti && pod.matTexture1 && pod.matTexture1->mResourcePointerBlock)
        ? pod.matTexture1->mResourcePointerBlock.get()
        : nullptr;
    ThermalMaskKey const key{blk0, blk1, flags.isEmissive};

    {
        std::lock_guard lock(thermalCapture.mutex);
        if (auto it = thermalCapture.alphaMaskCache.find(key); it != thermalCapture.alphaMaskCache.end()) {
            if (it->second.ready || it->second.retries >= 60u) {
                return it->second;
            }
        }
    }

    auto client   = ll::service::getClientInstance();
    auto texGroup = client ? client->getTextureGroup() : nullptr;
    if (!texGroup) return opaqueResult;

    std::unique_ptr<ResourceLocation> loc0;
    std::unique_ptr<ResourceLocation> loc1;
    {
        std::lock_guard lock(thermalCapture.mutex);
        auto const&     loaded      = texGroup->mLoadedTextures.get();
        size_t const    loadedCount = loaded.size();
        auto findLoc = [&](void const* blk) -> std::unique_ptr<ResourceLocation> {
            if (!blk) return nullptr;
            if (auto it = thermalCapture.texBlockToLoc.find(blk); it != thermalCapture.texBlockToLoc.end() && it->second) {
                return std::make_unique<ResourceLocation>(*it->second);
            }
            return nullptr;
        };
        bool needRebuild = (texGroup.get() != thermalCapture.lastTexGroupPtr)
                        || (loadedCount != thermalCapture.lastLoadedTexCount)
                        || !thermalCapture.texBlockToLoc.contains(blk0)
                        || (blk1 != nullptr && !thermalCapture.texBlockToLoc.contains(blk1));
        if (needRebuild) {
            thermalCapture.texBlockToLoc.clear();
            thermalCapture.texBlockToLoc.reserve(loadedCount);
            for (auto const& kv : loaded) {
                auto const& td = kv.second.mBedrockTextureData;
                if (td && td->mClientTexture.get().mResourcePointerBlock) {
                    thermalCapture.texBlockToLoc.emplace(
                        td->mClientTexture.get().mResourcePointerBlock.get(),
                        std::make_unique<ResourceLocation>(kv.first)
                    );
                }
            }
            thermalCapture.lastTexGroupPtr    = texGroup.get();
            thermalCapture.lastLoadedTexCount = loadedCount;
        }
        loc0 = findLoc(blk0);
        if (blk1) loc1 = findLoc(blk1);
    }

    if (!loc0) {
        std::lock_guard lock(thermalCapture.mutex);
        auto&           e = thermalCapture.alphaMaskCache[key];
        ++e.retries;
        return opaqueResult;
    }

    cg::ImageBuffer* img0 = texGroup->getCachedImageOrLoadAsync(*loc0);
    cg::ImageBuffer* img1 = (blk1 && loc1) ? texGroup->getCachedImageOrLoadAsync(*loc1) : nullptr;
    bool const img0Ok     = img0 && img0->mImageDescription.get().mWidth > 0 && img0->mImageDescription.get().mHeight > 0
                         && !img0->mStorage.get().empty();
    bool const img1Ok     = img1 && img1->mImageDescription.get().mWidth > 0 && img1->mImageDescription.get().mHeight > 0
                         && !img1->mStorage.get().empty();
    if (!img0Ok || (blk1 && loc1 && !img1Ok)) {
        std::lock_guard lock(thermalCapture.mutex);
        auto&           e = thermalCapture.alphaMaskCache[key];
        ++e.retries;
        return opaqueResult;
    }

    auto const& desc0 = img0->mImageDescription.get();
    auto const& blob0 = img0->mStorage.get();
    uint32_t const w0 = desc0.mWidth;
    uint32_t const h0 = desc0.mHeight;
    if (!isRgba4BppFormat(desc0.mTextureFormat)
        || blob0.size() < static_cast<size_t>(w0) * static_cast<size_t>(h0) * 4u) {
        std::lock_guard lock(thermalCapture.mutex);
        thermalCapture.alphaMaskCache[key] = opaqueResult;
        return opaqueResult;
    }

    bool           useImg1 = false;
    uint32_t       w1 = 0, h1 = 0;
    uint8_t const* px1Base = nullptr;
    if (flags.isMaskedMulti && img1Ok) {
        auto const& desc1 = img1->mImageDescription.get();
        auto const& blob1 = img1->mStorage.get();
        if (isRgba4BppFormat(desc1.mTextureFormat)
            && blob1.size() >= static_cast<size_t>(desc1.mWidth) * static_cast<size_t>(desc1.mHeight) * 4u) {
            useImg1 = true;
            w1      = desc1.mWidth;
            h1      = desc1.mHeight;
            px1Base = blob1.data();
        }
    }

    uint32_t const       w       = useImg1 ? std::max(w0, w1) : w0;
    uint32_t const       h       = useImg1 ? std::max(h0, h1) : h0;
    uint8_t const* const px0Base = blob0.data();
    std::vector<uint8_t> mask(static_cast<size_t>(w) * static_cast<size_t>(h), 255u);
    bool                 anyTransparent = false;
    for (uint32_t y = 0; y < h; ++y) {
        uint32_t const y0 = (h == h0) ? y : ((y * h0) / h);
        uint32_t const y1 = (useImg1 && h != h1) ? ((y * h1) / h) : y;
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t const       x0   = (w == w0) ? x : ((x * w0) / w);
            uint8_t const* const p0   = px0Base + (static_cast<size_t>(y0) * w0 + x0) * 4u;
            uint8_t              outA = p0[3];
            if (useImg1) {
                uint32_t const       x1 = (w == w1) ? x : ((x * w1) / w);
                uint8_t const* const p1 = px1Base + (static_cast<size_t>(y1) * w1 + x1) * 4u;
                if (p1[3] >= 128u) {
                    outA = 255u;
                } else if ((p1[0] | p1[1] | p1[2]) == 0u) {
                    outA = 0u;
                }
            }
            uint8_t const val = (flags.isEmissive ? (outA > 0u) : (outA >= 128u)) ? 255u : 0u;
            mask[static_cast<size_t>(y) * w + x] = val;
            if (val == 0u) anyTransparent = true;
        }
    }

    ThermalAlphaMaskEntry built;
    built.ready     = true;
    built.allOpaque = !anyTransparent;
    if (anyTransparent) {
        built.texKey    = ++lensD3dTextureSerial;
        built.texWidth  = w;
        built.texHeight = h;
        built.r8        = std::make_shared<std::vector<uint8_t> const>(std::move(mask));
    }

    std::lock_guard lock(thermalCapture.mutex);
    if (thermalCapture.alphaMaskCache.size() >= 1024u) {
        thermalCapture.alphaMaskCache.clear();
    }
    thermalCapture.alphaMaskCache[key] = built;
    return built;
}

LL_TYPE_INSTANCE_HOOK(
    ThermalSkinnedMeshDrawHook,
    ll::memory::HookPriority::Low,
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
    if (!this->mShouldDrawThisFrame) {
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
        return;
    }
    if (tlThermalActorDepth > 0 && !screenContext.isDrawingUI && isThermalCaptureWanted()) {
        thermalCapture.shadowCtxMask.fetch_or(
            1u << (static_cast<uint32_t>(shadowContext) & 31u),
            std::memory_order_relaxed
        );
        if (isThermalMainPass(shadowContext)) {
            try {
                auto const&     cam               = screenContext.camera;
                glm::mat4 const projMat           = cam.getProjectionMatrix();
                bool const      isPerspectiveProj = std::isfinite(projMat[1][1]) && std::isfinite(projMat[2][2])
                                                 && std::isfinite(projMat[3][2]) && std::abs(projMat[3][3]) < 1e-4f
                                                 && std::abs(std::abs(projMat[2][3]) - 1.0f) < 0.01f
                                                 && std::abs(projMat[3][2]) > 1e-5f;
                if (isPerspectiveProj) {
                thermalCapture.skinnedHits.fetch_add(1, std::memory_order_relaxed);
                glm::mat4 const worldMat      = cam.worldMatrixStack->top()._m.get();
                glm::mat4 const clipFromActor = projMat * cam.viewMatrixStack->top()._m.get() * worldMat;
                bool const      useBones      = this->mUseBones;
                auto const&     boneMats      = this->mBoneMatrices.get();
                auto const&     parts         = this->mSkinnedParts.get();
                size_t const    curPartCount  = parts.size();
                ModelPart const* curFirstPart = parts.empty() ? nullptr : parts[0];
                int const       curVertCount  = this->mVertexCount;
                int const       curTotalVerts = this->mTotalVertices;

                std::shared_ptr<ThermalSkinnedMeshCacheEntry const> cached;
                {
                    std::lock_guard lock(thermalCapture.mutex);
                    auto it = thermalCapture.meshCache.find(this);
                    if (it != thermalCapture.meshCache.end() && it->second
                        && it->second->partCount == curPartCount
                        && it->second->firstPart == curFirstPart
                        && it->second->vertexCount == curVertCount
                        && it->second->totalVertices == curTotalVerts) {
                        cached = it->second;
                    }
                }
                if (!cached) {
                    thermalCapture.cacheMisses.fetch_add(1, std::memory_order_relaxed);
                    cached = buildThermalSkinnedCacheEntry(*this, screenContext, boneMats.size());
                    std::lock_guard lock(thermalCapture.mutex);
                    if (thermalCapture.meshCache.size() >= 2048u) {
                        thermalCapture.meshCache.clear();
                    }
                    thermalCapture.meshCache[this] = cached;
                }

                if (cached->triPositions.empty()) {
                    thermalCapture.emptyPartMeshes.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::vector<model::scope::ScopeLensClipVertex> localVerts;
                    model::scope::packThermalSkinnedTriangles(
                        cached->triPositions,
                        cached->triBoneIds,
                        {},
                        false,
                        useBones,
                        boneMats,
                        clipFromActor,
                        localVerts,
                        kMaxThermalVerticesPerFrame,
                        cached->triUVs
                    );
                    if (!localVerts.empty()) {
                        ThermalMatFlags const       matFlags  = resolveThermalMatFlags(materialVariants);
                        ThermalAlphaMaskEntry const alphaMask = resolveThermalAlphaMask(textureData, matFlags);
                        uint64_t const              batchKey  = (!alphaMask.allOpaque && alphaMask.texKey != 0 && alphaMask.r8)
                            ? alphaMask.texKey
                            : 0ull;

                        uint32_t diagMaxBone = 0;
                        for (uint16_t b : cached->triBoneIds) {
                            diagMaxBone = std::max(diagMaxBone, static_cast<uint32_t>(b));
                        }
                        std::lock_guard lock(thermalCapture.mutex);
                        thermalCapture.entityProjY     = projMat[1][1];
                        thermalCapture.fallbackProjP22 = 0.5f * projMat[2][2] - 0.5f;
                        thermalCapture.fallbackProjP32 = 0.5f * projMat[3][2];
                        size_t const avail = (kMaxThermalVerticesPerFrame > thermalCapture.totalVerts)
                            ? (kMaxThermalVerticesPerFrame - thermalCapture.totalVerts)
                            : 0u;
                        size_t const take = std::min(avail, localVerts.size());
                        if (take > 0) {
                            auto& batch = thermalCapture.batches[batchKey];
                            if (batchKey != 0 && !batch.r8) {
                                batch.texKey    = batchKey;
                                batch.texWidth  = alphaMask.texWidth;
                                batch.texHeight = alphaMask.texHeight;
                                batch.r8        = alphaMask.r8;
                            }
                            batch.verts.insert(
                                batch.verts.end(),
                                localVerts.begin(),
                                localVerts.begin() + static_cast<ptrdiff_t>(take)
                            );
                            thermalCapture.totalVerts += take;
                        }
                        ++thermalCapture.actorCount;
                        if (!tlThermalActorType.empty() && thermalCapture.sampleActors.size() < 96) {
                            if (!thermalCapture.sampleActors.empty()) thermalCapture.sampleActors += ",";
                            thermalCapture.sampleActors += tlThermalActorType;
                        }
                        for (auto const& lv : localVerts) {
                            if (lv.clipPos[3] > 1e-4f) {
                                glm::vec3 const ndc(
                                    lv.clipPos[0] / lv.clipPos[3],
                                    lv.clipPos[1] / lv.clipPos[3],
                                    lv.clipPos[2] / lv.clipPos[3]
                                );
                                thermalCapture.ndcMin = glm::min(thermalCapture.ndcMin, ndc);
                                thermalCapture.ndcMax = glm::max(thermalCapture.ndcMax, ndc);
                            }
                        }
                        if (!thermalCapture.hasSampleDiag) {
                            thermalCapture.hasSampleDiag   = true;
                            thermalCapture.firstSourceKind = cached->sourceKind;
                            thermalCapture.firstPartCount  = cached->partCount;
                            thermalCapture.firstPrimMode   = 2;
                            thermalCapture.firstPosCount   = cached->triPositions.size();
                            thermalCapture.firstBoneCount  = boneMats.size();
                            thermalCapture.firstMaxBoneId  = diagMaxBone;
                            thermalCapture.firstWorldCol3  = glm::vec3(worldMat[3]);
                            thermalCapture.firstPos0       = cached->triPositions[0];
                            if (cached->triPositions.size() > 1) {
                                thermalCapture.firstPos1 = cached->triPositions[1];
                            }
                            thermalCapture.firstWorldDiag  = glm::vec3(worldMat[0][0], worldMat[1][1], worldMat[2][2]);
                            thermalCapture.firstSampleClip = glm::vec4(
                                localVerts[0].clipPos[0],
                                localVerts[0].clipPos[1],
                                localVerts[0].clipPos[2],
                                localVerts[0].clipPos[3]
                            );
                            if (!boneMats.empty()) {
                                thermalCapture.firstBone0Col3 = glm::vec3(boneMats[0][3]);
                                thermalCapture.firstBone0Row3 =
                                    glm::vec3(boneMats[0][0][3], boneMats[0][1][3], boneMats[0][2][3]);
                                thermalCapture.firstBone0Diag =
                                    glm::vec3(boneMats[0][0][0], boneMats[0][1][1], boneMats[0][2][2]);
                            }
                        }
                    }
                }
                }
            } catch (...) {}
        }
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

} // namespace

bool drawFixedWorldGun(
    BaseActorRenderContext&  context,
    BlockSource&             region,
    BlockPos const&          worldPos,
    Vec3 const&              renderPos,
    ItemStackBase const&     gunStack,
    nbt::GunItemState const& gunState,
    glm::mat4 const&         worldMatrix,
    bool                     fullbright,
    float                    alpha
) {
    auto const world = shooter::worldToken();
    auto*      light = context.mClientInstance.getLightTexture();
    if (!world || !light || !context.mImpl || !shooter::ownsClient(&context.mClientInstance)) return false;
    ItemFramePlacement frame{worldMatrix, region, worldPos, renderPos, *light,
        context.mLightVolumeManager, context.mFrameAlpha, context.mIgnoresLighting && !context.mForceLightingOn,
        2, 0.f, fullbright};
    return drawWorldGun(
        context.mItemInHandRenderer,
        context,
        nullptr,
        gunStack,
        false,
        ItemContextFlags::None,
        false,
        false,
        gunState,
        world,
        nullptr,
        &frame,
        std::nullopt,
        nullptr,
        alpha
    );
}

bool drawFixedWorldPackItem(
    BaseActorRenderContext& context,
    BlockSource&            region,
    BlockPos const&         worldPos,
    Vec3 const&             renderPos,
    ItemStackBase const&    item,
    glm::mat4 const&        worldMatrix,
    bool                    fullbright,
    float                   alpha
) {
    if (item.isNull()) return false;
    if (auto gunState = nbt::readGun(item)) {
        return drawFixedWorldGun(context, region, worldPos, renderPos, item, *gunState, worldMatrix, fullbright, alpha);
    }
    if (blockrender::isCustomBlockGuiItem(item) || nbt::isAmmoBoxItem(item)) return false;
    auto identity = nbt::readItemIdentity(item);
    if (!identity || identity->kind == pack::ItemKind::Gun) return false;
    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    auto*      light  = client.getLightTexture();
    if (!world || !light || !context.mImpl || !shooter::ownsClient(&client)) return false;

    auto textures = client.getTextureGroup();
    auto buffers  = context.mScreenContext.tessellator.mBufferResourceService.lock();
    auto key      = gunResourceKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const&     packs = TaczMod::getInstance().gunPacks();
    if (!ensureRenderResourceScope(key, packs)) return false;

    bool const attachment = identity->kind == pack::ItemKind::Attachment;
    auto*      visual     = attachment ? standaloneAttachmentVisualFor(client, packs, identity->id)
                                       : ammoVisualFor(client, packs, identity->id);
    if (!visual || visual->rigid.groups.empty()) return false;
    auto const placement = visual->is2dIcon
        ? model::fixedSlotIconPlacement()
        : (attachment ? model::fixedAttachmentPlacement() : model::fixedPlacement(visual->model, visual->fixedScale));
    ItemFramePlacement frame{worldMatrix, region, worldPos, renderPos, *light,
        context.mLightVolumeManager, context.mFrameAlpha, context.mIgnoresLighting && !context.mForceLightingOn,
        2, 0.f, fullbright};
    return drawWorldItem(
        context.mItemInHandRenderer,
        context,
        *visual,
        worldMatrix * placement,
        [&](ScreenContext& screen) { frame.setupLighting(screen); },
        false,
        alpha
    );
}

void enable() {
    configureOcularInflate();
    if (!renderConfigListenerId) renderConfigListenerId = config::addClientListener(applyRenderConfig);
    enableCameraBones();
    enableSkinTextureSource(); // idempotent, including mod re-enable
    if (!thirdPersonHooked) thirdPersonHooked = ThirdPersonGunHook::hook() == 0;
    logger().info("[3p-gun] ItemInHandRenderer::renderItem hook={}", thirdPersonHooked);
    if (!paperDollSlungHooked) paperDollSlungHooked = PaperDollSlungGunHook::hook() == 0;
    logger().info("[3p-paperdoll-slung] DataDrivenRenderer::$render hook={}", paperDollSlungHooked);
    if (!targetMinecartV2Hooked) targetMinecartV2Hooked = TargetMinecartRenderV2Hook::hook() == 0;
    logger().info("[target-minecart-v2] DataDrivenRendererV2::generateFrame hook={}", targetMinecartV2Hooked);
    if (!thermalV2TryAddHooked) thermalV2TryAddHooked = ThermalV2TryAddActorHook::hook() == 0;
    if (!thermalActorRenderHooked) thermalActorRenderHooked = ThermalActorRenderHook::hook() == 0;
    if (!thermalActorRender6Hooked) thermalActorRender6Hooked = ThermalActorRender6Hook::hook() == 0;
    if (!thermalSkinnedDrawHooked) thermalSkinnedDrawHooked = ThermalSkinnedMeshDrawHook::hook() == 0;
    scopelens::registerFrameEndCallback(&clearThermalCapture);
    logger().info(
        "[thermal] hooks tryAdd={} actorRender={} actorRender6={} skinnedDraw={}",
        thermalV2TryAddHooked,
        thermalActorRenderHooked,
        thermalActorRender6Hooked,
        thermalSkinnedDrawHooked
    );
    enableThirdPersonPose();
    if (!droppedItemHooked) droppedItemHooked = DroppedItemHook::hook() == 0;
    logger().info("[drop-render] ItemRenderer::$render hook={}", droppedItemHooked);
    if (!itemFrameHooked) itemFrameHooked = ItemFrameGunHook::hook() == 0;
    logger().info("[frame-render] BlockActorRenderDispatcher::render hook={}", itemFrameHooked);
    if (!firstPersonObjectHookOk) firstPersonObjectHookOk = FirstPersonObjectHook::hook() == 0;
    logger().info("[fp-offhand] ItemInHandRenderer::renderObject hook={}", firstPersonObjectHookOk);
    hooked = FirstPersonGunHook::hook() == 0;
    if (!hooked) logger().warn("Cannot hook first-person rendering; guns will look like their vanilla item");
    bobHooked = HandViewBobHook::hook() == 0;
    if (!bobHooked) logger().warn("Cannot hook hand view bobbing; guns will inherit vanilla view bobbing");
}

void disable() {
    if (renderConfigListenerId) {
        config::removeClientListener(renderConfigListenerId);
        renderConfigListenerId = 0;
    }
    workbenchrender::releaseWorld();
    blockrender::releaseWorld();
    scopelens::releaseWorld();
    scopeprobe::releaseWorld();
    disableCameraBones();
    disableThirdPersonPose();
    scopelens::registerFrameEndCallback(nullptr);
    if (thermalSkinnedDrawHooked) ThermalSkinnedMeshDrawHook::unhook();
    thermalSkinnedDrawHooked = false;
    if (thermalActorRender6Hooked) ThermalActorRender6Hook::unhook();
    thermalActorRender6Hooked = false;
    if (thermalActorRenderHooked) ThermalActorRenderHook::unhook();
    thermalActorRenderHooked = false;
    if (thermalV2TryAddHooked) ThermalV2TryAddActorHook::unhook();
    thermalV2TryAddHooked = false;
    if (targetMinecartV2Hooked) TargetMinecartRenderV2Hook::unhook();
    targetMinecartV2Hooked = false;
    if (paperDollSlungHooked) PaperDollSlungGunHook::unhook();
    paperDollSlungHooked = false;
    if (thirdPersonHooked) ThirdPersonGunHook::unhook();
    thirdPersonHooked = false;
    if (droppedItemHooked) DroppedItemHook::unhook();
    droppedItemHooked = false;
    if (itemFrameHooked) ItemFrameGunHook::unhook();
    itemFrameHooked = false;
    disableSkinTextureSource();
    if (hooked) FirstPersonGunHook::unhook();
    hooked = false;
    if (firstPersonObjectHookOk) FirstPersonObjectHook::unhook();
    firstPersonObjectHookOk = false;
    if (bobHooked) HandViewBobHook::unhook();
    bobHooked = false;
    std::lock_guard lock(cacheMutex);
    releaseRuntimeParticles();
    if (muzzleLayerDiagnostic.reset()) logger().info("[muzzle-layer] both (mod disable)");
    scopePerformance.set(0);
    releaseResources("mod disable");
}

void releaseWorld(IClientInstance const* client) {
    workbenchrender::releaseWorld();
    blockrender::releaseWorld();
    scopelens::releaseWorld();
    scopeprobe::releaseWorld();
    std::lock_guard lock(cacheMutex);
    releaseRuntimeParticles(client);
    // endWorld validates the owning client before calling, even if no gun was drawn.
    if (muzzleLayerDiagnostic.reset()) logger().info("[muzzle-layer] both (world exit)");
    clearSkinTextureSource();
    scopePerformance.set(0);
    if (resourceKey && resourceKey->client == reinterpret_cast<uintptr_t>(client)) releaseResources("world exit");
}

void tickTargetMinecarts(ClientLevel& level) {
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client) || client->getLevel() != &level) return;
    for (Actor* actor : level.getRuntimeActorList()) {
        if (!actor || actor->mRemoved || actor->getTypeName() != "tacz:target_minecart") continue;
        try {
            applyTargetMinecartHitbox(*actor);
        } catch (...) {}
    }
}

void onPackReload() {
    configureOcularInflate();
    std::lock_guard lock(cacheMutex);
    releaseRuntimeParticles();
    boundPackGeneration = 0;
    releaseResources("pack reload");
}

std::optional<model::muzzle::Offset> muzzleOffset() {
    auto pose=anim::snapshot();
    if (!pose.gun || pose.puttingAway || !anim::effectScopeCurrent(pose.world,pose.shellEpoch)) return {};
    std::lock_guard lock(cacheMutex);
    if (!resourceKey || boundPackGeneration!=TaczMod::getInstance().gunPacks().generation()) return {};
    return muzzleOffsetCache.getForTracer({pose.world,pose.shellEpoch,resourceSerial,pose.dimension},pose.frame,*pose.gun);
}

void diagnoseFrame() {
    static auto start = std::chrono::steady_clock::now();
    static uint64_t frames = 0;
    auto session = shooter::worldToken();
    if (!session) {
        start = std::chrono::steady_clock::now();
        frames = 0;
        return;
    }
    ++frames;
    auto now = std::chrono::steady_clock::now();
    auto seconds = std::chrono::duration<double>(now - start).count();
    if (seconds < 1) return;
    auto* builder = renderDragonFrameBuilder();
    if (builder) {
        int const diagLighting = builder->isRayTracingEnabled() ? 1 : (builder->isDeferredEnabled() ? 2 : 0);
        scopeprobe::onLightingMode(diagLighting);
    }
    auto pose = anim::snapshot();
    if (model::canUseGunRenderResources(session, pose.world, pose.gun.has_value())) {
        logger().info("[anim-frame] world={} frames={} seconds={:.2f} animFrame={} poseRev={} pipelinePresent={} rtx={} deferred={}",
            pose.world, frames, seconds, pose.frame, pose.revision,
            builder != nullptr, builder && builder->isRayTracingEnabled(), builder && builder->isDeferredEnabled());
    }
    start = now;
    frames = 0;
}

} // namespace tacz::client::render
