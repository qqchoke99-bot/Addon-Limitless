#include "client/render/TaczBlockRenderer.h"
#include "config/RuntimeConfig.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>

#include <fmt/format.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <gsl/span>
#include <nlohmann/json.hpp>
#include <stb_image.h>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/game/BlockDestructInfo.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/client/renderer/game/LevelRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/client/renderer/helpers/shaderpacking/BlockLightingFlags.h"
#include "mc/client/renderer/ptexture/LightTexture.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/common/Globals.h"
#include "mc/comprehensive/ParticleType.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/AlphaUsage.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/TextureSetLayerType.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/IsMissingTexture.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/TextureContainer.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemStackBase.h"
#include "mc/world/item/ItemTag.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/actor/DecoratedPotBlockActor.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"

#include "block/WorkbenchBlock.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/AmmoEffects.h"
#include "client/render/GunRenderer.h"
#include "client/render/SkinnedPbrDraw.h"
#include "debug/RenderDebug.h"
#include "gun/AttachmentRules.h"
#include "mod/TaczMod.h"
#include "model/AmmoVisual.h"
#include "model/BulletHole.h"
#include "model/GeoModel.h"
#include "model/GunAlpha.h"
#include "model/HeldLighting.h"
#include "model/ItemCardMesh.h"
#include "model/JavaBlockModel.h"
#include "model/LabPbrConverter.h"
#include "model/PackedUV.h"
#include "model/RenderResourceKey.h"
#include "model/TaczBlocks.h"
#include "model/ThirdPersonTransform.h"
#include "model/WorkbenchRender.h"
#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "nbt/GunNbt.h"
#include "nbt/PackItem.h"
#include "pack/BuiltinAssets.h"
#include "pack/GunPackParser.h"
#include "pack/PackItems.h"
#include "pack/ResourceId.h"

namespace tacz::client::blockrender {
namespace {

using TextureVariant = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;
namespace mb = tacz::model::blocks;
namespace jb = tacz::model::javablock;

struct RestoreShaderColor {
    ShaderColor& shader;
    mce::Color   previous;
    ~RestoreShaderColor() {
        shader.color = previous;
        shader.dirty = true;
    }
};

struct MeshPart {
    std::vector<model::Vertex>               cpuVertices;
    std::optional<mce::Mesh>                 mesh;
    uint                                     vertexCount = 0;
    std::unique_ptr<client::pbr::SkinnedMeshBox> pbrMesh;
    bool                                     pbrAttempted = false;
    std::optional<mce::Mesh>                 crackMesh;
    uint                                     crackVertexCount = 0;
};

struct BlockModelAssets {
    bool                                           failed = false;
    MeshPart                                       baseMesh;
    MeshPart                                       upperMesh;
    MeshPart                                       upperLitMesh;
    std::weak_ptr<mce::TextureGroup>               textureOwner;
    std::unique_ptr<ResourceLocation>              textureLocation;
    std::vector<std::unique_ptr<ResourceLocation>> pbrLocations;
    std::shared_ptr<BedrockTextureData>            normalData;
    std::shared_ptr<BedrockTextureData>            mersData;
    TextureVariant                                 texture;
};

struct ItemIconAssets {
    bool                              failed = false;
    std::vector<model::Vertex>        cpuVertices;
    std::optional<mce::Mesh>          mesh;
    uint                              vertexCount = 0;
    std::optional<mce::Mesh>          previewMesh;
    uint                              previewVertexCount = 0;
    std::weak_ptr<mce::TextureGroup>  textureOwner;
    std::unique_ptr<ResourceLocation> texLocation;
    TextureVariant                    texture;
    std::optional<mce::TexturePtr>    guiTexture;
};

struct ParsedJavaModel {
    bool                                      failed = false;
    jb::JavaBlockModel                        model;
    std::map<std::string, pack::ItemTransform> displayTransforms;
};

struct JavaTextureAsset {
    bool                                          failed = false;
    std::vector<uint8_t>                          rgba;
    int                                           texW = 0;
    int                                           texH = 0;
    std::weak_ptr<mce::TextureGroup>              textureOwner;
    std::unique_ptr<ResourceLocation>             textureLocation;
    std::vector<std::unique_ptr<ResourceLocation>> pbrLocations;
    std::shared_ptr<BedrockTextureData>           normalData;
    std::shared_ptr<BedrockTextureData>           mersData;
    TextureVariant                                texture;
};

inline constexpr size_t MaxTintedTextures = 256;

struct TintedTextureKey {
    std::string baseTexturePath;
    uint32_t    rgb24 = 0xFFFFFFu;
    bool        operator<(TintedTextureKey const& other) const {
        return std::tie(baseTexturePath, rgb24) < std::tie(other.baseTexturePath, other.rgb24);
    }
};

struct TintedTextureEntry {
    TintedTextureKey                  key;
    std::weak_ptr<mce::TextureGroup>  textureOwner;
    std::unique_ptr<ResourceLocation> textureLocation;
    TextureVariant                    texture;
    uint64_t                          lastUsed = 0;
};

struct GpuJavaBatch {
    std::string                                  textureId;
    bool                                         tinted      = false;
    bool                                         fullbright  = false;
    std::vector<model::Vertex>                   cpuVertices;
    std::optional<mce::Mesh>                     mesh;
    uint                                         vertexCount = 0;
    std::optional<mce::Mesh>                     previewMesh;
    uint                                         previewVertexCount = 0;
    std::unique_ptr<client::pbr::SkinnedMeshBox> pbrMesh;
    bool                                         pbrAttempted = false;
};

struct JavaMeshGroup {
    bool                      failed = false;
    std::vector<GpuJavaBatch> batches;
    std::optional<mce::Mesh>  crackMesh;
    uint                      crackVertexCount = 0;
};

struct GuiMaskRect {
    float u0 = 0.f;
    float v0 = 0.f;
    float u1 = 0.f;
    float v1 = 0.f;
};

struct JavaGuiIconAsset {
    bool                                          failed = false;
    std::weak_ptr<mce::TextureGroup>              textureOwner;
    std::unique_ptr<ResourceLocation>             texLocation;
    std::optional<mce::TexturePtr>                guiTexture;
    std::vector<uint8_t>                          alphaMask;
    int                                           maskSize = 0;
    std::shared_ptr<std::vector<GuiMaskRect> const> silhouetteRects;
};

struct CrackFrameKey {
    uint64_t world     = 0;
    uint64_t tick      = 0;
    uint32_t alphaBits = 0;
    uint32_t frameBits = 0;
    bool     operator==(CrackFrameKey const&) const = default;
};

struct WhiteTextureAsset {
    bool                              failed = false;
    std::weak_ptr<mce::TextureGroup>  textureOwner;
    std::unique_ptr<ResourceLocation> whiteLocation;
    std::unique_ptr<ResourceLocation> mersLocation;
    std::optional<mce::TexturePtr>    texture;
};

struct BlockPosKey {
    uint64_t world = 0;
    int      dim   = 0;
    int      x     = 0;
    int      y     = 0;
    int      z     = 0;
    bool     operator<(BlockPosKey const& other) const {
        return std::tie(world, dim, x, y, z) < std::tie(other.world, other.dim, other.x, other.y, other.z);
    }
};

struct TargetAnimState {
    float    oRot         = 0.f;
    float    rot          = 0.f;
    bool     lastStand    = true;
    uint64_t lastSeenTick = 0;
};

struct StatueParticleState {
    std::string cardinal     = "north";
    uint64_t    lastSeenTick = 0;
};

struct CachedSlotItem {
    ItemStack stack;
    int       rot = 0;
};

struct CachedActorSlots {
    uint64_t                                         hash = 0;
    std::array<std::optional<CachedSlotItem>, 32>    slots{};
    uint64_t                                         lastSeenTick = 0;
};

// Mutex order: cacheMutex (GPU resources), stateMutex (tick animation), and slotCacheMutex (decoded ItemStacks)
// are never nested with each other or with GunRenderer::cacheMutex.
std::mutex                                                             cacheMutex;
std::optional<model::RenderResourceKey>                                resourceKey;
uint64_t                                                               boundPackGeneration = 0;
int                                                                    boundSampler        = 0;
uint64_t                                                               resourceSerial      = 0;
uint64_t                                                               textureSerial       = 0;
std::map<std::string, BlockModelAssets>                                blockAssets;
std::map<std::string, ItemIconAssets>                                  itemAssets;
std::map<std::string, ParsedJavaModel>                                 javaModels;
std::map<std::string, JavaTextureAsset>                                javaTextures;
std::map<TintedTextureKey, TintedTextureEntry>                         tintedTextures;
uint64_t                                                               tintedUseCounter = 0;
std::map<std::string, JavaMeshGroup>                                   javaMeshes;
std::map<std::pair<std::string, std::optional<int>>, JavaGuiIconAsset> javaGuiIcons;
WhiteTextureAsset                                                      whiteTexAsset;
WhiteTextureAsset                                                      glintTileAsset;
std::optional<mce::MaterialPtr>                                        cachedWorldMaterial;
std::optional<mce::MaterialPtr>                                        cachedWorldBlendMaterial;
std::optional<mce::MaterialPtr>                                        cachedRtxCrackMaterial;
CrackFrameKey                                                          lastCrackFrameKey;
std::set<std::tuple<int, int, int, int>>                               drawnCrackRootsThisFrame;

std::mutex                                         stateMutex;
uint64_t                                           latestClientTick = 0;
std::map<BlockPosKey, TargetAnimState>             targetAnims;
std::map<BlockPosKey, StatueParticleState>         statueParticles;

std::mutex                                         slotCacheMutex;
std::map<BlockPosKey, CachedActorSlots>            slotActorCache;

bool hitSelectHooked = false;

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

void popMatrix(MatrixStack::MatrixStackRef& ref) {
    ref.stack->_isDirty = true;
    if (ref.stack->sortOrigin->has_value() && (ref.stack->stack->size() - 1) <= ref.stack->sortOrigin->value()) {
        ref.stack->sortOrigin->reset();
    }
    ref.stack->stack->pop_back();
    ref.mat   = nullptr;
    ref.stack = nullptr;
}

void releaseBlockAssets(BlockModelAssets& a) {
    a.baseMesh.mesh.reset();
    a.baseMesh.vertexCount = 0;
    a.baseMesh.pbrMesh.reset();
    a.baseMesh.pbrAttempted = false;
    a.baseMesh.crackMesh.reset();
    a.baseMesh.crackVertexCount = 0;
    a.upperMesh.mesh.reset();
    a.upperMesh.vertexCount = 0;
    a.upperMesh.pbrMesh.reset();
    a.upperMesh.pbrAttempted = false;
    a.upperMesh.crackMesh.reset();
    a.upperMesh.crackVertexCount = 0;
    a.upperLitMesh.mesh.reset();
    a.upperLitMesh.vertexCount = 0;
    a.upperLitMesh.pbrMesh.reset();
    a.upperLitMesh.pbrAttempted = false;
    a.upperLitMesh.crackMesh.reset();
    a.upperLitMesh.crackVertexCount = 0;
    a.texture = {};
    a.normalData.reset();
    a.mersData.reset();
    if (auto owner = a.textureOwner.lock()) {
        if (a.textureLocation) owner->unloadTexture(*a.textureLocation, false);
        for (auto const& loc : a.pbrLocations) {
            if (loc) owner->unloadTexture(*loc, false);
        }
    }
    a.textureOwner.reset();
    a.textureLocation.reset();
    a.pbrLocations.clear();
}

void releaseItemAssets(ItemIconAssets& a) {
    a.mesh.reset();
    a.vertexCount = 0;
    a.previewMesh.reset();
    a.previewVertexCount = 0;
    a.texture     = {};
    a.guiTexture.reset();
    if (auto owner = a.textureOwner.lock()) {
        if (a.texLocation) owner->unloadTexture(*a.texLocation, false);
    }
    a.textureOwner.reset();
    a.texLocation.reset();
}

void releaseJavaTexture(JavaTextureAsset& t) {
    t.texture = {};
    t.normalData.reset();
    t.mersData.reset();
    if (auto owner = t.textureOwner.lock()) {
        if (t.textureLocation) owner->unloadTexture(*t.textureLocation, false);
        for (auto const& loc : t.pbrLocations) {
            if (loc) owner->unloadTexture(*loc, false);
        }
    }
    t.textureOwner.reset();
    t.textureLocation.reset();
    t.pbrLocations.clear();
}

void releaseTintedTexture(TintedTextureEntry& e) {
    e.texture = {};
    if (auto owner = e.textureOwner.lock()) {
        if (e.textureLocation) owner->unloadTexture(*e.textureLocation, false);
    }
    e.textureOwner.reset();
    e.textureLocation.reset();
}

void releaseJavaMeshGroup(JavaMeshGroup& g) {
    for (auto& b : g.batches) {
        b.mesh.reset();
        b.vertexCount = 0;
        b.previewMesh.reset();
        b.previewVertexCount = 0;
        b.pbrMesh.reset();
        b.pbrAttempted = false;
    }
    g.batches.clear();
    g.crackMesh.reset();
    g.crackVertexCount = 0;
}

void releaseJavaGuiIcon(JavaGuiIconAsset& g) {
    g.guiTexture.reset();
    g.alphaMask.clear();
    g.maskSize = 0;
    g.silhouetteRects.reset();
    if (auto owner = g.textureOwner.lock()) {
        if (g.texLocation) owner->unloadTexture(*g.texLocation, false);
    }
    g.textureOwner.reset();
    g.texLocation.reset();
}

void releaseTextureAssetLocked(WhiteTextureAsset& asset) {
    asset.texture.reset();
    if (auto owner = asset.textureOwner.lock()) {
        if (asset.whiteLocation) owner->unloadTexture(*asset.whiteLocation, false);
        if (asset.mersLocation) owner->unloadTexture(*asset.mersLocation, false);
    }
    asset = {};
}

void releaseWhiteTextureLocked() {
    releaseTextureAssetLocked(whiteTexAsset);
    releaseTextureAssetLocked(glintTileAsset);
}

void resetResources(char const* reason) {
    for (auto& [k, v] : blockAssets) releaseBlockAssets(v);
    for (auto& [k, v] : itemAssets) releaseItemAssets(v);
    for (auto& [k, v] : javaTextures) releaseJavaTexture(v);
    for (auto& [k, v] : tintedTextures) releaseTintedTexture(v);
    for (auto& [k, v] : javaMeshes) releaseJavaMeshGroup(v);
    for (auto& [k, v] : javaGuiIcons) releaseJavaGuiIcon(v);
    releaseWhiteTextureLocked();
    if (!blockAssets.empty() || !itemAssets.empty() || !javaTextures.empty() || !tintedTextures.empty()
        || !javaMeshes.empty() || !javaGuiIcons.empty()) {
        logger().info("[deco-render] released assets reason={}", reason);
    }
    blockAssets.clear();
    itemAssets.clear();
    javaModels.clear();
    javaTextures.clear();
    tintedTextures.clear();
    tintedUseCounter = 0;
    javaMeshes.clear();
    javaGuiIcons.clear();
    cachedWorldMaterial.reset();
    cachedWorldBlendMaterial.reset();
    cachedRtxCrackMaterial.reset();
    drawnCrackRootsThisFrame.clear();
    lastCrackFrameKey = {};
    resourceKey.reset();
}

void releaseAllLocked(char const* reason) {
    resetResources(reason);
}

model::RenderResourceKey makeKey(IClientInstance& client, uint64_t world, void const* textures, void const* buffers) {
    auto* frameBuilder = renderDragonFrameBuilder();
    int const lighting = frameBuilder && frameBuilder->isRayTracingEnabled()
                           ? 1
                           : (frameBuilder && frameBuilder->isDeferredEnabled() ? 2 : 0);
    return {
        world,
        reinterpret_cast<uintptr_t>(&client),
        reinterpret_cast<uintptr_t>(textures),
        reinterpret_cast<uintptr_t>(buffers),
        reinterpret_cast<uintptr_t>(frameBuilder),
        lighting,
    };
}

bool ensureScopeLocked(model::RenderResourceKey const& key, pack::GunPackRegistry const& packs) {
    if (!key.ready()) {
        releaseAllLocked("resource scope unready");
        return false;
    }
    int const      sampler        = debug::gunSampler.load(std::memory_order_relaxed);
    uint64_t const packGeneration = packs.generation();
    if (resourceKey && *resourceKey == key && boundSampler == sampler && boundPackGeneration == packGeneration) {
        return true;
    }
    releaseAllLocked("world/pipeline/pack change");
    resourceKey         = key;
    boundSampler        = sampler;
    boundPackGeneration = packGeneration;
    ++resourceSerial;
    return true;
}

BedrockTexture& uploadImage(mce::TextureGroup& group, ResourceLocation const& location, mce::Image&& image) {
    cg::ImageBuffer buffer(std::move(image));
    if (boundSampler == 0) return group.uploadTexture(location, std::move(buffer));
    mce::TextureContainer container(std::move(buffer), static_cast<mce::AllowDroppingMips>(0));
    container.mDescription->mMipCount = 1;
    return group.uploadTexture(location, std::move(container), "tacz single-mip deco");
}

using PbrConverter = std::vector<uint8_t> (*)(std::span<uint8_t const>, int, int);

std::shared_ptr<BedrockTextureData> uploadBuiltinPbrVec(
    mce::TextureGroup&                              group,
    std::vector<std::unique_ptr<ResourceLocation>>& pbrLocations,
    std::string_view                                assetPathStr,
    std::string const&                              runtimeName,
    std::string_view                                bedrockSuffix,
    PbrConverter                                    convert
) {
    try {
        auto png = pack::builtinAsset(assetPathStr);
        if (!png || png->empty() || png->size() > static_cast<size_t>(std::numeric_limits<int>::max())) return {};
        int width = 0, height = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
            stbi_load_from_memory(
                reinterpret_cast<stbi_uc const*>(png->data()),
                static_cast<int>(png->size()),
                &width,
                &height,
                nullptr,
                4
            ),
            stbi_image_free
        );
        if (!decoded) return {};
        std::span<uint8_t const> rgba(decoded.get(), static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
        auto converted = convert(rgba, width, height);
        if (converted.empty()) return {};

        mce::Image image(
            static_cast<uint32>(width),
            static_cast<uint32>(height),
            mce::ImageFormat::RGBA8Unorm,
            mce::ImageUsage::Data
        );
        image.mAlphaUsage = mce::AlphaUsage::Data;
        image.setRawImage(mce::Blob(converted.data(), converted.size()));
        auto locName = runtimeName;
        locName.append(bedrockSuffix);
        pbrLocations.push_back(std::make_unique<ResourceLocation>(Core::PathView(locName), ResourceFileSystem::Raw));
        return uploadImage(group, *pbrLocations.back(), std::move(image)).mBedrockTextureData;
    } catch (std::exception const& e) {
        logger().warn("[deco-render] PBR companion {} failed: {}", assetPathStr, e.what());
    }
    return {};
}

void ensureMeshUploaded(ScreenContext& screen, std::vector<model::Vertex> const& cpuVerts, std::optional<mce::Mesh>& mesh, uint& vertexCount, char const* debugName) {
    if (mesh || cpuVerts.empty()) return;
    auto safeVertices = model::packedRepeatUVQuads(cpuVerts);
    vertexCount       = static_cast<uint>(safeVertices.size());
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(safeVertices.size()), false);
    batch.color(1.f, 1.f, 1.f, 1.f);
    for (auto const& v : safeVertices) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    mesh.emplace(batch.end(Tessellator::UploadMode::Buffered, debugName, SupplementaryFieldAutoGenerationMode{}));
}

void ensurePreviewMeshUploaded(
    ScreenContext&                    screen,
    std::vector<model::Vertex> const& cpuVerts,
    std::optional<mce::Mesh>&         mesh,
    uint&                             vertexCount,
    char const*                       debugName
) {
    if (mesh || cpuVerts.empty()) return;
    auto safeVertices = model::packedRepeatUVQuads(cpuVerts);
    vertexCount       = static_cast<uint>(safeVertices.size());
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(safeVertices.size()), false);
    batch.color(1.f, 1.f, 1.f, 0.65f);
    glm::vec2 const lightUv = model::ammo::lightUV(15);
    for (auto const& v : safeVertices) {
        batch.mNextUV[0]         = v.uv;
        batch.mNextUV[1]         = lightUv;
        batch.mNextNormal        = glm::vec4(v.normal, 0.f);
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    mesh.emplace(
        batch.end(Tessellator::UploadMode::Buffered, debugName, static_cast<SupplementaryFieldAutoGenerationMode>(3))
    );
}

bool isBoneUnder(model::GeoModel const& geo, model::Bone const& bone, std::string_view targetName) {
    if (bone.name == targetName) return true;
    int const idx = geo.find(std::string(targetName));
    if (idx < 0) return false;
    int cur = bone.parent;
    for (size_t step = 0; cur >= 0 && step < geo.bones.size(); ++step) {
        if (cur == idx) return true;
        cur = geo.bones[static_cast<size_t>(cur)].parent;
    }
    return false;
}

BlockModelAssets* ensureBlockAssetsLocked(
    IClientInstance&   client,
    ScreenContext&     screen,
    mce::TextureGroup& group,
    std::string_view   blockName
) {
    std::string const keyStr(blockName);
    auto&             assets = blockAssets[keyStr];
    if (assets.failed) return nullptr;

    bool const isTarget = mb::isTargetBlockName(blockName);
    if (assets.baseMesh.cpuVertices.empty()) {
        try {
            std::string_view const modelPath =
                isTarget ? "assets/tacz/models/bedrock/target.json" : "assets/tacz/models/bedrock/statue.json";
            std::string_view const texPath =
                isTarget ? "assets/tacz/textures/block/target.png" : "assets/tacz/textures/block/statue.png";
            std::string_view const normPath =
                isTarget ? "assets/tacz/textures/block/target_n.png" : "assets/tacz/textures/block/statue_n.png";
            std::string_view const specPath =
                isTarget ? "assets/tacz/textures/block/target_s.png" : "assets/tacz/textures/block/statue_s.png";

            auto modelBytes = pack::builtinAsset(modelPath);
            auto pngBytes   = pack::builtinAsset(texPath);
            if (!modelBytes || !pngBytes || pngBytes->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
                assets.failed = true;
                logger().warn("[deco-render] missing built-in model/texture for {}", keyStr);
                return nullptr;
            }
            auto geo = model::parseGeoModel(pack::parseJsonText(*modelBytes));
            if (isTarget) {
                assets.baseMesh.cpuVertices = model::bake(geo, [&](model::Bone const& b, model::Bone const*) {
                    if (b.name == "head" || isBoneUnder(geo, b, "head")) return model::Visit::Hide;
                    return isBoneUnder(geo, b, "target_upper") ? model::Visit::Hide : model::Visit::Draw;
                });
                assets.upperMesh.cpuVertices = model::bake(geo, [&](model::Bone const& b, model::Bone const*) {
                    if (b.name == "head" || isBoneUnder(geo, b, "head")) return model::Visit::Hide;
                    if (!isBoneUnder(geo, b, "target_upper")) return model::Visit::Hide;
                    return b.illuminated ? model::Visit::Hide : model::Visit::Draw;
                });
                auto litGeo = geo;
                for (auto& bone : litGeo.bones) {
                    if (!bone.illuminated) bone.quads.clear();
                }
                assets.upperLitMesh.cpuVertices = model::bake(litGeo, [&](model::Bone const& b, model::Bone const*) {
                    if (b.name == "head" || isBoneUnder(litGeo, b, "head")) return model::Visit::Hide;
                    return isBoneUnder(litGeo, b, "target_upper") ? model::Visit::Draw : model::Visit::Hide;
                });
            } else {
                assets.baseMesh.cpuVertices =
                    model::bake(geo, [](model::Bone const&, model::Bone const*) { return model::Visit::Draw; });
            }
            if (assets.baseMesh.cpuVertices.empty()) {
                assets.failed = true;
                logger().warn("[deco-render] empty geo mesh for {}", keyStr);
                return nullptr;
            }

            int w = 0, h = 0, ch = 0;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(
                    reinterpret_cast<stbi_uc const*>(pngBytes->data()),
                    static_cast<int>(pngBytes->size()),
                    &w,
                    &h,
                    &ch,
                    4
                ),
                stbi_image_free
            );
            if (!pixels || w <= 0 || h <= 0) {
                assets.failed = true;
                logger().warn("[deco-render] invalid PNG for {}", keyStr);
                return nullptr;
            }

            mce::Image image(
                static_cast<uint32>(w),
                static_cast<uint32>(h),
                mce::ImageFormat::RGBA8Unorm,
                mce::ImageUsage::SRGB
            );
            image.mAlphaUsage = mce::AlphaUsage::Transparent;
            image.setRawImage(mce::Blob(pixels.get(), static_cast<size_t>(w) * static_cast<size_t>(h) * 4));

            assets.textureOwner = client.getTextureGroup();
            auto runtimeName = fmt::format(
                "tacz/deco/{}/{}/{}/{}",
                resourceKey->world,
                resourceSerial,
                ++textureSerial,
                isTarget ? "target" : "statue"
            );
            assets.textureLocation = std::make_unique<ResourceLocation>(
                Core::PathView(runtimeName),
                ResourceFileSystem::Raw
            );
            auto& colorTex = uploadImage(group, *assets.textureLocation, std::move(image));

            auto normal = uploadBuiltinPbrVec(
                group, assets.pbrLocations, normPath, runtimeName, "_normal", model::convertLabPbrNormalToBedrock
            );
            auto mers = uploadBuiltinPbrVec(
                group, assets.pbrLocations, specPath, runtimeName, "_mer", model::convertLabPbrSpecularToMers
            );
            if (normal) {
                assets.normalData = normal;
                colorTex.mBedrockNormalTextureData = normal;
            }
            if (mers) {
                assets.mersData = mers;
                colorTex.mBedrockMERSTextureData = mers;
            }
            assets.texture = mce::TexturePtr(colorTex, *assets.textureLocation, cg::TextureSetLayerType::Color);

            logger().info(
                "[deco-render] loaded {} baseVerts={} upperVerts={} upperLitVerts={} normal={} mers={}",
                keyStr,
                assets.baseMesh.cpuVertices.size(),
                assets.upperMesh.cpuVertices.size(),
                assets.upperLitMesh.cpuVertices.size(),
                bool(normal),
                bool(mers)
            );
        } catch (std::exception const& e) {
            assets.failed = true;
            logger().warn("[deco-render] failed loading {}: {}", keyStr, e.what());
            return nullptr;
        }
    }

    ensureMeshUploaded(screen, assets.baseMesh.cpuVertices, assets.baseMesh.mesh, assets.baseMesh.vertexCount, "tacz deco base");
    if (!assets.upperMesh.cpuVertices.empty()) {
        ensureMeshUploaded(screen, assets.upperMesh.cpuVertices, assets.upperMesh.mesh, assets.upperMesh.vertexCount, "tacz deco upper");
    }
    if (!assets.upperLitMesh.cpuVertices.empty()) {
        ensureMeshUploaded(screen, assets.upperLitMesh.cpuVertices, assets.upperLitMesh.mesh, assets.upperLitMesh.vertexCount, "tacz deco upper lit");
    }
    return &assets;
}

ItemIconAssets* ensureItemAssetsLocked(
    IClientInstance&   client,
    ScreenContext*     screenOpt,
    mce::TextureGroup& group,
    std::string_view   blockName,
    bool               needGpuMesh
) {
    std::string const keyStr(blockName);
    auto&             assets = itemAssets[keyStr];
    if (assets.failed) return nullptr;

    bool const isTarget = mb::isTargetBlockName(blockName);
    if (!assets.texLocation) {
        try {
            std::string_view const texPath =
                isTarget ? "assets/tacz/textures/item/target.png" : "assets/tacz/textures/item/statue.png";
            auto pngBytes = pack::builtinAsset(texPath);
            if (!pngBytes || pngBytes->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
                assets.failed = true;
                return nullptr;
            }
            int w = 0, h = 0, ch = 0;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(
                    reinterpret_cast<stbi_uc const*>(pngBytes->data()),
                    static_cast<int>(pngBytes->size()),
                    &w,
                    &h,
                    &ch,
                    4
                ),
                stbi_image_free
            );
            if (!pixels || w <= 0 || h <= 0) {
                assets.failed = true;
                return nullptr;
            }
            std::span<uint8_t const> rgba(pixels.get(), static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
            auto geo = model::buildItemIconGeoModel(rgba, w, h);
            assets.cpuVertices =
                model::bake(geo, [](model::Bone const&, model::Bone const*) { return model::Visit::Draw; });

            mce::Image image(
                static_cast<uint32>(w),
                static_cast<uint32>(h),
                mce::ImageFormat::RGBA8Unorm,
                mce::ImageUsage::SRGB
            );
            image.mAlphaUsage = mce::AlphaUsage::Transparent;
            image.setRawImage(mce::Blob(pixels.get(), rgba.size()));

            assets.textureOwner = client.getTextureGroup();
            auto runtimeName = fmt::format(
                "tacz/deco-item/{}/{}/{}/{}",
                resourceKey->world,
                resourceSerial,
                ++textureSerial,
                isTarget ? "target" : "statue"
            );
            assets.texLocation = std::make_unique<ResourceLocation>(
                Core::PathView(runtimeName),
                ResourceFileSystem::Raw
            );
            auto& uploaded = uploadImage(group, *assets.texLocation, std::move(image));
            assets.guiTexture.emplace(uploaded, *assets.texLocation, cg::TextureSetLayerType::Color);
            assets.texture = mce::TexturePtr(uploaded, *assets.texLocation, cg::TextureSetLayerType::Color);
        } catch (...) {
            assets.failed = true;
            return nullptr;
        }
    }

    if (needGpuMesh && screenOpt && !assets.mesh && !assets.cpuVertices.empty()) {
        ensureMeshUploaded(*screenOpt, assets.cpuVertices, assets.mesh, assets.vertexCount, "tacz deco item");
    }
    return &assets;
}

// ---------------------------------------------------------------------------
// Java block model parsing, texture upload, baking & GUI rasterization
// ---------------------------------------------------------------------------

pack::ItemTransform defaultBlockDisplayTransform(std::string_view key) {
    if (key == "gui") return {{30.f, 225.f, 0.f}, {0.f, 0.f, 0.f}, {0.625f, 0.625f, 0.625f}};
    if (key == "ground") return {{0.f, 0.f, 0.f}, {0.f, 3.f, 0.f}, {0.25f, 0.25f, 0.25f}};
    if (key == "fixed") return {{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, {0.5f, 0.5f, 0.5f}};
    if (key == "thirdperson_righthand" || key == "thirdperson_lefthand") {
        return {{75.f, 45.f, 0.f}, {0.f, 2.5f, 0.f}, {0.375f, 0.375f, 0.375f}};
    }
    if (key == "firstperson_righthand") return {{0.f, 45.f, 0.f}, {0.f, 0.f, 0.f}, {0.4f, 0.4f, 0.4f}};
    if (key == "firstperson_lefthand") return {{0.f, 225.f, 0.f}, {0.f, 0.f, 0.f}, {0.4f, 0.4f, 0.4f}};
    return {};
}

ParsedJavaModel const* ensureParsedJavaModelLocked(std::string_view modelId) {
    std::string const key(modelId);
    auto&             entry = javaModels[key];
    if (entry.failed) return nullptr;
    if (!entry.model.elements.empty() || !entry.model.textures.empty()) return &entry;

    std::string const assetPath = jb::modelIdToBuiltinAssetPath(modelId);
    auto              bytes     = pack::builtinAsset(assetPath);
    if (!bytes) {
        entry.failed = true;
        logger().warn("[tacz-blocks] missing builtin Java model {}", assetPath);
        return nullptr;
    }

    std::string_view sv = *bytes;
    if (sv.size() >= 3 && static_cast<unsigned char>(sv[0]) == 0xEF
        && static_cast<unsigned char>(sv[1]) == 0xBB && static_cast<unsigned char>(sv[2]) == 0xBF) {
        sv.remove_prefix(3);
    }
    auto parsedJson = nlohmann::json::parse(sv, nullptr, false);
    if (parsedJson.is_discarded()) {
        entry.failed = true;
        logger().warn("[tacz-blocks] invalid JSON in Java model {}", assetPath);
        return nullptr;
    }
    auto parsedModel = jb::parseJavaBlockModelText(sv, [](std::string_view p) { return pack::builtinAsset(p); });
    if (!parsedModel) {
        entry.failed = true;
        return nullptr;
    }
    entry.model = std::move(*parsedModel);

    if (auto dispIt = parsedJson.find("display"); dispIt != parsedJson.end() && dispIt->is_object()) {
        for (auto const& [poseKey, val] : dispIt->items()) {
            if (!val.is_object()) continue;
            pack::ItemTransform tr;
            auto readArr = [&](char const* field, std::array<float, 3>& out) {
                if (auto it = val.find(field); it != val.end() && it->is_array() && it->size() >= 3) {
                    for (size_t i = 0; i < 3; ++i) {
                        if ((*it)[i].is_number()) out[i] = (*it)[i].get<float>();
                    }
                }
            };
            readArr("rotation", tr.rotation);
            readArr("translation", tr.translation);
            readArr("scale", tr.scale);
            entry.displayTransforms.emplace(poseKey, tr);
        }
    }
    return &entry;
}

pack::ItemTransform resolveJavaDisplayTransform(ParsedJavaModel const& parsed, std::string_view key) {
    if (auto it = parsed.displayTransforms.find(std::string(key)); it != parsed.displayTransforms.end()) {
        return it->second;
    }
    return defaultBlockDisplayTransform(key);
}

glm::mat4 javaItemDisplayTransform(pack::ItemTransform const& tr) {
    auto finiteOr = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
    glm::vec3 const trans{
        finiteOr(tr.translation[0], 0.f) / 16.f,
        finiteOr(tr.translation[1], 0.f) / 16.f,
        finiteOr(tr.translation[2], 0.f) / 16.f,
    };
    glm::vec3 const rotDeg{
        finiteOr(tr.rotation[0], 0.f),
        finiteOr(tr.rotation[1], 0.f),
        finiteOr(tr.rotation[2], 0.f),
    };
    glm::vec3 const scl{
        finiteOr(tr.scale[0], 1.f),
        finiteOr(tr.scale[1], 1.f),
        finiteOr(tr.scale[2], 1.f),
    };
    glm::mat4 m(1.f);
    m = glm::translate(m, trans);
    if (rotDeg.x != 0.f) m = glm::rotate(m, glm::radians(rotDeg.x), {1.f, 0.f, 0.f});
    if (rotDeg.y != 0.f) m = glm::rotate(m, glm::radians(rotDeg.y), {0.f, 1.f, 0.f});
    if (rotDeg.z != 0.f) m = glm::rotate(m, glm::radians(rotDeg.z), {0.f, 0.f, 1.f});
    m = glm::scale(m, scl);
    return glm::translate(m, {-0.5f, -0.5f, -0.5f});
}

JavaTextureAsset* ensureJavaTextureLocked(
    IClientInstance&   client,
    mce::TextureGroup* groupOpt,
    std::string_view   textureId,
    bool               needGpuUpload
) {
    std::string const key(textureId);
    auto&             tex = javaTextures[key];
    if (tex.failed) return nullptr;

    if (tex.rgba.empty()) {
        std::string const texPath = jb::textureIdToBuiltinAssetPath(textureId);
        auto              pngBytes = pack::builtinAsset(texPath);
        if (!pngBytes || pngBytes->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            tex.failed = true;
            logger().warn("[tacz-blocks] missing builtin texture {}", texPath);
            return nullptr;
        }
        int w = 0, h = 0, ch = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(
                reinterpret_cast<stbi_uc const*>(pngBytes->data()),
                static_cast<int>(pngBytes->size()),
                &w,
                &h,
                &ch,
                4
            ),
            stbi_image_free
        );
        if (!pixels || w <= 0 || h <= 0) {
            tex.failed = true;
            return nullptr;
        }
        tex.texW = w;
        tex.texH = h;
        tex.rgba.assign(pixels.get(), pixels.get() + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    }

    if (needGpuUpload && groupOpt && !tex.textureLocation) {
        mce::Image image(
            static_cast<uint32>(tex.texW),
            static_cast<uint32>(tex.texH),
            mce::ImageFormat::RGBA8Unorm,
            mce::ImageUsage::SRGB
        );
        image.mAlphaUsage = mce::AlphaUsage::Transparent;
        image.setRawImage(mce::Blob(tex.rgba.data(), tex.rgba.size()));

        tex.textureOwner = client.getTextureGroup();
        auto runtimeName = fmt::format(
            "tacz/jb/{}/{}/{}",
            resourceKey->world,
            resourceSerial,
            ++textureSerial
        );
        tex.textureLocation = std::make_unique<ResourceLocation>(Core::PathView(runtimeName), ResourceFileSystem::Raw);
        auto& uploaded      = uploadImage(*groupOpt, *tex.textureLocation, std::move(image));

        std::string const baseTexPath = jb::textureIdToBuiltinAssetPath(textureId);
        if (baseTexPath.ends_with(".png")) {
            std::string const stem     = baseTexPath.substr(0, baseTexPath.size() - 4);
            std::string const normPath = stem + "_n.png";
            std::string const specPath = stem + "_s.png";
            if (auto normal = uploadBuiltinPbrVec(
                    *groupOpt, tex.pbrLocations, normPath, runtimeName, "_normal", model::convertLabPbrNormalToBedrock)) {
                uploaded.mBedrockNormalTextureData = normal;
                tex.normalData                     = std::move(normal);
            }
            if (auto mers = uploadBuiltinPbrVec(
                    *groupOpt, tex.pbrLocations, specPath, runtimeName, "_mer", model::convertLabPbrSpecularToMers)) {
                uploaded.mBedrockMERSTextureData = mers;
                tex.mersData                     = std::move(mers);
            }
        }
        tex.texture = mce::TexturePtr(uploaded, *tex.textureLocation, cg::TextureSetLayerType::Color);
    }
    return &tex;
}

TextureVariant const* resolveJavaBatchTextureLocked(
    IClientInstance&        client,
    mce::TextureGroup&      group,
    std::string_view        textureId,
    std::optional<uint32_t> tintRgb
) {
    auto* baseTex = ensureJavaTextureLocked(client, &group, textureId, true);
    if (!baseTex || baseTex->failed || baseTex->rgba.empty() || baseTex->texW <= 0 || baseTex->texH <= 0) {
        return nullptr;
    }
    if (!tintRgb || ((*tintRgb & 0xFFFFFFu) == 0xFFFFFFu)) {
        return &baseTex->texture;
    }

    uint32_t const    rgb24           = *tintRgb & 0xFFFFFFu;
    std::string const baseTexturePath = jb::textureIdToBuiltinAssetPath(textureId);
    TintedTextureKey  key{baseTexturePath, rgb24};
    if (auto it = tintedTextures.find(key); it != tintedTextures.end()) {
        it->second.lastUsed = ++tintedUseCounter;
        return &it->second.texture;
    }

    if (tintedTextures.size() >= MaxTintedTextures) {
        auto lru = std::min_element(
            tintedTextures.begin(),
            tintedTextures.end(),
            [](auto const& a, auto const& b) { return a.second.lastUsed < b.second.lastUsed; }
        );
        if (lru != tintedTextures.end()) {
            releaseTintedTexture(lru->second);
            tintedTextures.erase(lru);
        }
    }

    uint32_t const       r = (rgb24 >> 16) & 0xFFu;
    uint32_t const       g = (rgb24 >> 8) & 0xFFu;
    uint32_t const       b = rgb24 & 0xFFu;
    std::vector<uint8_t> tintedRgba(baseTex->rgba.size());
    for (size_t i = 0; i + 3 < tintedRgba.size(); i += 4) {
        tintedRgba[i + 0] = static_cast<uint8_t>((static_cast<uint32_t>(baseTex->rgba[i + 0]) * r + 127u) / 255u);
        tintedRgba[i + 1] = static_cast<uint8_t>((static_cast<uint32_t>(baseTex->rgba[i + 1]) * g + 127u) / 255u);
        tintedRgba[i + 2] = static_cast<uint8_t>((static_cast<uint32_t>(baseTex->rgba[i + 2]) * b + 127u) / 255u);
        tintedRgba[i + 3] = baseTex->rgba[i + 3];
    }

    mce::Image image(
        static_cast<uint32>(baseTex->texW),
        static_cast<uint32>(baseTex->texH),
        mce::ImageFormat::RGBA8Unorm,
        mce::ImageUsage::SRGB
    );
    image.mAlphaUsage = mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(tintedRgba.data(), tintedRgba.size()));

    auto& entry        = tintedTextures[key];
    entry.key          = std::move(key);
    entry.textureOwner = client.getTextureGroup();
    auto runtimeName   = fmt::format(
        "tacz/jb-tint/{}/{}/{}/{:06x}",
        resourceKey->world,
        resourceSerial,
        ++textureSerial,
        rgb24
    );
    entry.textureLocation = std::make_unique<ResourceLocation>(Core::PathView(runtimeName), ResourceFileSystem::Raw);
    auto& uploaded        = uploadImage(group, *entry.textureLocation, std::move(image));
    if (baseTex->normalData) uploaded.mBedrockNormalTextureData = baseTex->normalData;
    if (baseTex->mersData) uploaded.mBedrockMERSTextureData = baseTex->mersData;
    entry.texture  = mce::TexturePtr(uploaded, *entry.textureLocation, cg::TextureSetLayerType::Color);
    entry.lastUsed = ++tintedUseCounter;
    return &entry.texture;
}

mce::TexturePtr const* ensureWhiteTextureLocked(IClientInstance& client, mce::TextureGroup& group) {
    if (whiteTexAsset.failed) return nullptr;
    if (whiteTexAsset.texture) return &*whiteTexAsset.texture;
    try {
        std::array<uint8_t, 4> const rgba{255, 255, 255, 255};
        mce::Image                   image(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
        image.mAlphaUsage = mce::AlphaUsage::Transparent;
        image.setRawImage(mce::Blob(rgba.data(), rgba.size()));

        std::string const name =
            fmt::format("tacz/jb-white/{}/{}/{}", resourceKey->world, resourceSerial, ++textureSerial);
        whiteTexAsset.whiteLocation = std::make_unique<ResourceLocation>(Core::PathView(name), ResourceFileSystem::Raw);
        auto& uploaded              = uploadImage(group, *whiteTexAsset.whiteLocation, std::move(image));

        // Emissive MERS keeps colored UI quads and 1px wireframes unshadowed in Deferred / RTX.
        std::array<uint8_t, 4> const mersPx{0, 254, 255, 0};
        mce::Image                   mers(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
        mers.mAlphaUsage = mce::AlphaUsage::Data;
        mers.setRawImage(mce::Blob(mersPx.data(), mersPx.size()));
        whiteTexAsset.mersLocation =
            std::make_unique<ResourceLocation>(Core::PathView(name + "_mer"), ResourceFileSystem::Raw);
        auto& mersTex                     = uploadImage(group, *whiteTexAsset.mersLocation, std::move(mers));
        uploaded.mBedrockMERSTextureData  = mersTex.mBedrockTextureData;

        whiteTexAsset.textureOwner = client.getTextureGroup();
        whiteTexAsset.texture.emplace(uploaded, *whiteTexAsset.whiteLocation, cg::TextureSetLayerType::Color);
        return &*whiteTexAsset.texture;
    } catch (...) {
        whiteTexAsset.failed = true;
        return nullptr;
    }
}

mce::TexturePtr const* ensureGlintTileTextureLocked(IClientInstance& client, mce::TextureGroup& group) {
    if (glintTileAsset.failed) return nullptr;
    if (glintTileAsset.texture) return &*glintTileAsset.texture;
    try {
        constexpr int          kTile   = 64;
        constexpr int          kSize   = 256; // 4x4 seamless tile
        constexpr float        kTwoPi  = 6.2831853071795864769f;
        std::vector<uint8_t>   rgba(static_cast<size_t>(kSize) * static_cast<size_t>(kSize) * 4u, 0u);
        for (int y = 0; y < kSize; ++y) {
            float const ty = static_cast<float>(y % kTile) / static_cast<float>(kTile);
            for (int x = 0; x < kSize; ++x) {
                float const tx  = static_cast<float>(x % kTile) / static_cast<float>(kTile);
                float const p1  = kTwoPi * (2.0f * tx + 2.0f * ty);
                float const p2  = kTwoPi * (1.0f * tx - 2.0f * ty);
                float const p3  = kTwoPi * (3.0f * tx + 1.0f * ty);
                float const raw = 0.55f * std::sin(p1) + 0.30f * std::cos(p2) + 0.15f * std::sin(p3);
                float const w   = 0.5f + 0.5f * raw;
                float const v   = std::pow(std::clamp((w - 0.30f) / 0.70f, 0.0f, 1.0f), 2.2f);
                size_t const off =
                    (static_cast<size_t>(y) * static_cast<size_t>(kSize) + static_cast<size_t>(x)) * 4u;
                rgba[off + 0] = static_cast<uint8_t>(std::round(std::clamp(v * 155.0f, 0.0f, 255.0f)));
                rgba[off + 1] = static_cast<uint8_t>(std::round(std::clamp(v * 64.0f, 0.0f, 255.0f)));
                rgba[off + 2] = static_cast<uint8_t>(std::round(std::clamp(v * 245.0f, 0.0f, 255.0f)));
                rgba[off + 3] = static_cast<uint8_t>(std::round(std::clamp(v * 240.0f, 0.0f, 255.0f)));
            }
        }
        mce::Image image(kSize, kSize, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
        image.mAlphaUsage = mce::AlphaUsage::Transparent;
        image.setRawImage(mce::Blob(rgba.data(), rgba.size()));

        uint64_t const    world = resourceKey ? resourceKey->world : 0;
        std::string const name =
            fmt::format("tacz/jb-glint/{}/{}/{}", world, resourceSerial, ++textureSerial);
        glintTileAsset.whiteLocation = std::make_unique<ResourceLocation>(Core::PathView(name), ResourceFileSystem::Raw);
        auto& uploaded               = uploadImage(group, *glintTileAsset.whiteLocation, std::move(image));

        glintTileAsset.textureOwner = client.getTextureGroup();
        glintTileAsset.texture.emplace(uploaded, *glintTileAsset.whiteLocation, cg::TextureSetLayerType::Color);
        return &*glintTileAsset.texture;
    } catch (...) {
        glintTileAsset.failed = true;
        return nullptr;
    }
}

JavaMeshGroup* ensureJavaMeshGroupLocked(
    IClientInstance&                client,
    ScreenContext*                  screenOpt,
    mce::TextureGroup*              groupOpt,
    std::string const&              cacheKey,
    std::span<std::string const>    modelIds,
    int                             yRotDeg,
    bool                            needGpu
) {
    auto& group = javaMeshes[cacheKey];
    if (group.failed) return nullptr;

    if (group.batches.empty()) {
        std::vector<jb::BakedQuadBatch> baked;
        for (auto const& mid : modelIds) {
            auto const* parsed = ensureParsedJavaModelLocked(mid);
            if (!parsed) {
                group.failed = true;
                return nullptr;
            }
            jb::appendBakedJavaBlockModel(baked, parsed->model, yRotDeg);
        }
        if (baked.empty()) {
            group.failed = true;
            return nullptr;
        }
        group.batches.reserve(baked.size());
        for (auto& b : baked) {
            group.batches.push_back(GpuJavaBatch{
                std::move(b.textureId),
                b.tinted,
                b.fullbright,
                std::move(b.vertices),
                std::nullopt,
                0,
            });
        }
    }

    for (auto& b : group.batches) {
        if (!ensureJavaTextureLocked(client, groupOpt, b.textureId, needGpu)) {
            group.failed = true;
            return nullptr;
        }
        if (needGpu && screenOpt && !b.mesh && !b.cpuVertices.empty()) {
            ensureMeshUploaded(*screenOpt, b.cpuVertices, b.mesh, b.vertexCount, "tacz java block");
        }
    }
    return &group;
}

model::workbench::IconBitmap rasterizeJavaGuiIcon(
    IClientInstance&             client,
    std::span<GpuJavaBatch const> batches,
    pack::ItemTransform const&   guiTransform,
    std::optional<int>           tintRgb,
    int                          outSize = 64
) {
    model::workbench::IconBitmap out;
    if (outSize <= 0 || batches.empty()) return out;
    out.width  = outSize;
    out.height = outSize;
    out.rgba.assign(static_cast<size_t>(outSize) * static_cast<size_t>(outSize) * 4, 0);
    std::vector<float> zBuffer(
        static_cast<size_t>(outSize) * static_cast<size_t>(outSize),
        -std::numeric_limits<float>::infinity()
    );

    glm::mat4 const mat     = javaItemDisplayTransform(guiTransform);
    glm::mat3 const normMat = glm::mat3(mat);
    glm::vec3 const light1  = glm::normalize(glm::vec3(0.2f, 1.0f, 0.7f));
    glm::vec3 const light2  = glm::normalize(glm::vec3(-0.2f, 0.8f, -0.7f));
    float const     sizeF   = static_cast<float>(outSize);

    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    struct ScreenVert {
        float x, y, z, u, v;
    };

    for (auto const& batch : batches) {
        auto* tex = ensureJavaTextureLocked(client, nullptr, batch.textureId, false);
        if (!tex || tex->rgba.empty() || tex->texW <= 0 || tex->texH <= 0) continue;

        float tr = 1.f, tg = 1.f, tb = 1.f;
        if (batch.tinted && tintRgb) {
            tr = static_cast<float>((*tintRgb >> 16) & 0xFF) / 255.f;
            tg = static_cast<float>((*tintRgb >> 8) & 0xFF) / 255.f;
            tb = static_cast<float>(*tintRgb & 0xFF) / 255.f;
        }

        auto rasterTri = [&](ScreenVert const& a, ScreenVert const& b, ScreenVert const& c, float shade) {
            float const area = edge(a.x, a.y, b.x, b.y, c.x, c.y);
            if (!std::isfinite(area) || std::abs(area) < 1e-6f) return;

            int const minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
            int const maxX = std::min(outSize - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
            int const minY = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
            int const maxY = std::min(outSize - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
            if (minX > maxX || minY > maxY) return;

            float const invArea = 1.0f / area;
            for (int py = minY; py <= maxY; ++py) {
                float const cy = static_cast<float>(py) + 0.5f;
                for (int px = minX; px <= maxX; ++px) {
                    float const cx = static_cast<float>(px) + 0.5f;
                    float const w0 = edge(b.x, b.y, c.x, c.y, cx, cy) * invArea;
                    float const w1 = edge(c.x, c.y, a.x, a.y, cx, cy) * invArea;
                    float const w2 = 1.0f - w0 - w1;
                    if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;

                    float const  z   = w0 * a.z + w1 * b.z + w2 * c.z;
                    size_t const idx = static_cast<size_t>(py) * static_cast<size_t>(outSize) + static_cast<size_t>(px);
                    if (z <= zBuffer[idx]) continue;

                    float const u = w0 * a.u + w1 * b.u + w2 * c.u;
                    float const v = w0 * a.v + w1 * b.v + w2 * c.v;
                    auto toIdx    = [](float coord, int dim) {
                        if (!std::isfinite(coord)) return 0;
                        if (coord < 0.f || coord > 1.f) coord -= std::floor(coord);
                        return std::clamp(static_cast<int>(std::floor(coord * static_cast<float>(dim))), 0, dim - 1);
                    };
                    size_t const off =
                        (static_cast<size_t>(toIdx(v, tex->texH)) * static_cast<size_t>(tex->texW)
                         + static_cast<size_t>(toIdx(u, tex->texW)))
                        * 4;
                    uint8_t const alpha = tex->rgba[off + 3];
                    if (alpha < 26) continue;

                    zBuffer[idx]      = z;
                    size_t const dst  = idx * 4;
                    out.rgba[dst + 0] = static_cast<uint8_t>(std::clamp<long>(std::lround(tex->rgba[off + 0] * shade * tr), 0, 255));
                    out.rgba[dst + 1] = static_cast<uint8_t>(std::clamp<long>(std::lround(tex->rgba[off + 1] * shade * tg), 0, 255));
                    out.rgba[dst + 2] = static_cast<uint8_t>(std::clamp<long>(std::lround(tex->rgba[off + 2] * shade * tb), 0, 255));
                    out.rgba[dst + 3] = 255;
                }
            }
        };

        auto const& verts = batch.cpuVertices;
        for (size_t q = 0; q + 4 <= verts.size(); q += 4) {
            std::array<ScreenVert, 4> sv{};
            std::array<glm::vec3, 4>  pos{};
            for (int k = 0; k < 4; ++k) {
                pos[k] = glm::vec3(mat * glm::vec4(verts[q + k].pos, 1.0f));
                sv[k]  = {
                    (pos[k].x + 0.5f) * sizeF,
                    (0.5f - pos[k].y) * sizeF,
                    pos[k].z,
                    verts[q + k].uv.x,
                    verts[q + k].uv.y,
                };
            }
            float shade = 1.0f;
            if (!batch.fullbright) {
                glm::vec3   n     = normMat * verts[q].normal;
                float const lenSq = glm::dot(n, n);
                if (lenSq > 1e-12f) n /= std::sqrt(lenSq);
                else {
                    glm::vec3   g      = glm::cross(pos[1] - pos[0], pos[2] - pos[0]);
                    float const gLenSq = glm::dot(g, g);
                    n                  = gLenSq > 1e-12f ? g / std::sqrt(gLenSq) : glm::vec3(0.f, 1.f, 0.f);
                }
                float const ndl1 = std::max(0.f, glm::dot(n, light1));
                float const ndl2 = std::max(0.f, glm::dot(n, light2));
                shade            = std::clamp(0.45f + 0.45f * ndl1 + 0.20f * ndl2, 0.40f, 1.0f);
            }
            rasterTri(sv[0], sv[1], sv[2], shade);
            rasterTri(sv[0], sv[2], sv[3], shade);
        }
    }
    return out;
}

std::string javaModelIdForItem(std::string_view blockName, std::optional<int> pegboardColor) {
    if (blockName == mb::GunPegboardBlockName) {
        return pegboardColor ? "tacz:block/gun_pegboard_dyed" : "tacz:block/gun_pegboard";
    }
    if (blockName == mb::GlowGunPegboardBlockName) {
        return pegboardColor ? "tacz:block/glow_gun_pegboard_dyed" : "tacz:block/glow_gun_pegboard";
    }
    if (blockName == mb::GunDisplayCaseBlockName) {
        return "tacz:block/display_case_item";
    }
    if (blockName == mb::AmmoStorageBlockName) return "tacz:block/ammo_storage";
    if (blockName == mb::AmmoStorageGoldBlockName) return "tacz:block/ammo_storage_gold";
    if (blockName == mb::AmmoStorageDiamondBlockName) return "tacz:block/ammo_storage_diamond";
    return {};
}

JavaGuiIconAsset* ensureJavaGuiIconLocked(
    IClientInstance&   client,
    mce::TextureGroup& group,
    std::string_view   keyId,
    std::optional<int> tintRgb
) {
    std::pair<std::string, std::optional<int>> key{std::string(keyId), tintRgb};
    if (javaGuiIcons.size() >= 128 && !javaGuiIcons.contains(key)) {
        for (auto it = javaGuiIcons.begin(); it != javaGuiIcons.end();) {
            if (it->first.second.has_value()) {
                releaseJavaGuiIcon(it->second);
                it = javaGuiIcons.erase(it);
                break;
            }
            ++it;
        }
    }
    auto& asset = javaGuiIcons[key];
    if (asset.failed) return nullptr;
    if (asset.guiTexture) return &asset;

    std::string const modelId =
        keyId.starts_with("tacz:item/") ? std::string(keyId) : javaModelIdForItem(keyId, tintRgb);
    if (modelId.empty()) {
        asset.failed = true;
        return nullptr;
    }
    std::array<std::string, 1> const ids{modelId};
    auto* meshGrp = ensureJavaMeshGroupLocked(client, nullptr, nullptr, "item:" + modelId + "@0", ids, 0, false);
    auto const* parsed = ensureParsedJavaModelLocked(modelId);
    if (!meshGrp || !parsed) {
        asset.failed = true;
        return nullptr;
    }
    auto const bmp = rasterizeJavaGuiIcon(client, meshGrp->batches, resolveJavaDisplayTransform(*parsed, "gui"), tintRgb, 64);
    if (bmp.rgba.empty() || bmp.width <= 0 || bmp.height <= 0) {
        asset.failed = true;
        return nullptr;
    }

    asset.maskSize = bmp.width;
    asset.alphaMask.resize(static_cast<size_t>(bmp.width) * static_cast<size_t>(bmp.height));
    for (size_t i = 0; i < asset.alphaMask.size(); ++i) {
        asset.alphaMask[i] = bmp.rgba[i * 4 + 3] > 0 ? 1u : 0u;
    }
    {
        constexpr int                 gridN = 32;
        int const                     step  = std::max(1, bmp.width / gridN);
        std::array<bool, gridN * gridN> grid{};
        for (int gy = 0; gy < gridN; ++gy) {
            for (int gx = 0; gx < gridN; ++gx) {
                bool on = false;
                for (int dy = 0; dy < step && !on; ++dy) {
                    int const py = std::min(bmp.height - 1, gy * step + dy);
                    for (int dx = 0; dx < step; ++dx) {
                        int const px = std::min(bmp.width - 1, gx * step + dx);
                        if (asset.alphaMask[static_cast<size_t>(py) * static_cast<size_t>(bmp.width) + static_cast<size_t>(px)]) {
                            on = true;
                            break;
                        }
                    }
                }
                grid[static_cast<size_t>(gy) * gridN + static_cast<size_t>(gx)] = on;
            }
        }
        struct IntRect {
            int x0, y0, x1, y1;
        };
        std::vector<IntRect> active;
        std::vector<IntRect> merged;
        for (int gy = 0; gy < gridN; ++gy) {
            std::vector<IntRect> row;
            for (int gx = 0; gx < gridN;) {
                if (!grid[static_cast<size_t>(gy) * gridN + static_cast<size_t>(gx)]) {
                    ++gx;
                    continue;
                }
                int end = gx + 1;
                while (end < gridN && grid[static_cast<size_t>(gy) * gridN + static_cast<size_t>(end)]) ++end;
                row.push_back({gx, gy, end, gy + 1});
                gx = end;
            }
            for (auto& cur : active) {
                auto it = std::find_if(row.begin(), row.end(), [&](IntRect const& r) {
                    return r.x0 == cur.x0 && r.x1 == cur.x1;
                });
                if (it != row.end()) {
                    cur.y1 = gy + 1;
                    row.erase(it);
                } else {
                    merged.push_back(cur);
                    cur.y1 = -1;
                }
            }
            active.erase(
                std::remove_if(active.begin(), active.end(), [](IntRect const& r) { return r.y1 < 0; }),
                active.end()
            );
            active.insert(active.end(), row.begin(), row.end());
        }
        merged.insert(merged.end(), active.begin(), active.end());
        auto rects = std::make_shared<std::vector<GuiMaskRect>>();
        rects->reserve(merged.size());
        float const inv = 1.0f / static_cast<float>(gridN);
        for (auto const& r : merged) {
            rects->push_back({r.x0 * inv, r.y0 * inv, r.x1 * inv, r.y1 * inv});
        }
        asset.silhouetteRects = std::move(rects);
    }

    mce::Image image(
        static_cast<uint32>(bmp.width),
        static_cast<uint32>(bmp.height),
        mce::ImageFormat::RGBA8Unorm,
        mce::ImageUsage::SRGB
    );
    image.mAlphaUsage = mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(bmp.rgba.data(), bmp.rgba.size()));
    asset.textureOwner = client.getTextureGroup();
    auto runtimeName   = fmt::format("tacz/jb-gui/{}/{}/{}", resourceKey->world, resourceSerial, ++textureSerial);
    asset.texLocation  = std::make_unique<ResourceLocation>(Core::PathView(runtimeName), ResourceFileSystem::Raw);
    auto& uploaded     = uploadImage(group, *asset.texLocation, std::move(image));
    asset.guiTexture.emplace(uploaded, *asset.texLocation, cg::TextureSetLayerType::Color);
    return &asset;
}

struct VanillaGlintParams {
    mce::Color color{0.38f, 0.19f, 0.608f, 1.0f};
    float      uvOffset1 = 0.0f;
    float      uvOffset2 = 0.0f;
    float      uvRot1    = 0.0f;
    float      uvRot2    = 0.0f;
};

VanillaGlintParams computeVanillaGlintParams() {
    auto const   now = std::chrono::steady_clock::now().time_since_epoch();
    double const sec = std::chrono::duration<double>(now).count();
    VanillaGlintParams p;
    p.uvOffset1 = static_cast<float>(std::fmod(sec / 3.0, 1.0));
    p.uvOffset2 = static_cast<float>(-std::fmod(sec / 4.873, 1.0));
    p.uvRot1    = glm::radians(-50.0f);
    p.uvRot2    = glm::radians(10.0f);
    return p;
}

glm::vec2 glintTileUV(float u, float v, float ca, float sa, float scroll) {
    float const du = (std::clamp(u, 0.0f, 1.0f) - 0.5f) * 0.85f;
    float const dv = (std::clamp(v, 0.0f, 1.0f) - 0.5f) * 0.85f;
    float const ru = du * ca - dv * sa;
    float const rv = du * sa + dv * ca;
    float const sf = scroll - std::floor(scroll); // [0, 1)
    return {
        std::clamp((1.5f + sf + ru) * 0.25f, 0.001f, 0.999f),
        std::clamp((2.0f + rv) * 0.25f, 0.001f, 0.999f),
    };
}

mce::ClientTexture const* extractClientTexture(mce::TexturePtr const& tex) {
    auto const* data = tex.mClientTexture.get();
    if (!data || data->mIsMissingTexture == IsMissingTexture::Yes) return nullptr;
    return data->mClientTexture.get() ? &data->mClientTexture.get() : nullptr;
}

mce::ClientTexture const* extractClientTextureFromVariant(TextureVariant const& var) {
    if (auto const* ptr = std::get_if<mce::TexturePtr>(&var)) {
        return extractClientTexture(*ptr);
    }
    if (auto const* ct = std::get_if<mce::ClientTexture>(&var)) {
        return ct;
    }
    return nullptr;
}

std::vector<model::Vertex> buildCrackVertices(std::span<model::Vertex const> src) {
    std::vector<model::Vertex> out;
    out.reserve(src.size());
    for (size_t i = 0; i + 3 < src.size(); i += 4) {
        model::Vertex q[4] = {src[i], src[i + 1], src[i + 2], src[i + 3]};
        float const lenU = std::clamp(glm::length(q[1].pos - q[0].pos), 1e-4f, 64.f);
        float const lenV = std::clamp(glm::length(q[3].pos - q[0].pos), 1e-4f, 64.f);
        q[0].uv = {0.f,  0.f};
        q[1].uv = {lenU, 0.f};
        q[2].uv = {lenU, lenV};
        q[3].uv = {0.f,  lenV};
        for (int k = 0; k < 4; ++k) {
            float const lenSq = glm::dot(q[k].normal, q[k].normal);
            if (lenSq > 1e-12f) {
                q[k].pos += (q[k].normal / std::sqrt(lenSq)) * 0.002f;
            }
            out.push_back(q[k]);
        }
    }
    return model::packedRepeatUVQuads(out);
}

void ensurePartCrackMeshUploadedLocked(ScreenContext& screen, MeshPart& part, char const* debugName) {
    if (part.crackMesh || part.cpuVertices.empty()) return;
    auto crackVerts = buildCrackVertices(part.cpuVertices);
    if (crackVerts.empty()) return;
    part.crackVertexCount = static_cast<uint>(crackVerts.size());
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(crackVerts.size()), false);
    if (resourceKey && resourceKey->lighting == 1) {
        batch.color(0.18f, 0.18f, 0.18f, 0.85f);
    } else {
        batch.color(1.f, 1.f, 1.f, 1.f);
    }
    for (auto const& v : crackVerts) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    part.crackMesh.emplace(batch.end(Tessellator::UploadMode::Buffered, debugName, SupplementaryFieldAutoGenerationMode{}));
}

void ensureJavaCrackMeshUploadedLocked(ScreenContext& screen, JavaMeshGroup& group) {
    if (group.crackMesh || group.batches.empty()) return;
    std::vector<model::Vertex> merged;
    for (auto const& b : group.batches) {
        auto crack = buildCrackVertices(b.cpuVertices);
        merged.insert(merged.end(), crack.begin(), crack.end());
    }
    if (merged.empty()) return;
    group.crackVertexCount = static_cast<uint>(merged.size());
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(merged.size()), false);
    if (resourceKey && resourceKey->lighting == 1) {
        batch.color(0.18f, 0.18f, 0.18f, 0.85f);
    } else {
        batch.color(1.f, 1.f, 1.f, 1.f);
    }
    for (auto const& v : merged) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    group.crackMesh.emplace(
        batch.end(Tessellator::UploadMode::Buffered, "tacz java crack", SupplementaryFieldAutoGenerationMode{})
    );
}

float queryDestroyProgressForPos(IClientInstance& client, BlockPos const& targetPos) {
    float progress = 0.f;
    if (auto* player = client.getLocalPlayer(); player && player->mGameMode) {
        auto const& gm = *player->mGameMode;
        if (gm.getDestroyBlockPos() == targetPos && gm.mDestroyProgress > 0.f) {
            progress = std::max(progress, gm.mDestroyProgress);
        }
    }
    if (auto* lr = client.getLevelRenderer()) {
        if (auto* lrp = lr->mLevelRendererPlayer.get()) {
            for (auto const& kv : lrp->mDestroyingBlockList.get()) {
                if (kv.first == targetPos) {
                    // Verified against Minecraft.Windows.exe 0x539944c / 0x539dd8c: +0x20 is float progress.
                    float const p =
                        *reinterpret_cast<float const*>(reinterpret_cast<std::byte const*>(&kv.second) + 4);
                    if (p > 0.f && p <= 1.0f) {
                        progress = std::max(progress, p);
                    }
                    break;
                }
            }
        }
    }
    return progress;
}

bool tryClaimCrackFrameDrawLocked(
    IClientInstance&        client,
    BaseActorRenderContext& context,
    uint64_t                world,
    int                     dimId,
    BlockPos const&         rootPos
) {
    auto*          lr      = client.getLevelRenderer();
    uint64_t const tickVal = lr ? lr->mTicks.get().tickID : 0;
    CrackFrameKey const frameKey{
        world,
        tickVal,
        std::bit_cast<uint32_t>(context.mFrameAlpha),
        std::bit_cast<uint32_t>(context.mLastFrameTime),
    };
    if (frameKey != lastCrackFrameKey) {
        drawnCrackRootsThisFrame.clear();
        lastCrackFrameKey = frameKey;
    }
    return drawnCrackRootsThisFrame.emplace(dimId, rootPos.x, rootPos.y, rootPos.z).second;
}

bool isMaterialResolved(mce::MaterialPtr const& mat) {
    auto const* info = mat.mRenderMaterialInfoPtr.get();
    return info && info->mPtr.get() != nullptr;
}

mce::MaterialPtr const* blockMaterialLocked(ItemInHandRenderer& renderer, IClientInstance& client, bool blended = false);

bool resolveCrackMaterialAndTex(
    IClientInstance&                          client,
    workbenchrender::CrackOverlayParam const& crack,
    int                                       stage,
    mce::MaterialPtr const*&                  outMat,
    TextureVariant&                           outTex
) {
    auto* lr  = client.getLevelRenderer();
    auto* lrp = lr ? lr->mLevelRendererPlayer.get() : nullptr;

    int const lighting = resourceKey ? resourceKey->lighting : 0;
    outMat             = nullptr;
    if (lighting == 1) {
        if (!cachedRtxCrackMaterial) {
            cachedRtxCrackMaterial.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"entity_alphablend"});
            if (!isMaterialResolved(*cachedRtxCrackMaterial)) {
                if (auto* hr = client.getItemInHandRenderer()) {
                    if (auto const* blend = blockMaterialLocked(*hr, client, true)) {
                        cachedRtxCrackMaterial.emplace(*blend);
                    }
                }
            }
        }
        if (isMaterialResolved(*cachedRtxCrackMaterial)) outMat = &*cachedRtxCrackMaterial;
    } else {
        if (lrp) {
            auto const& alphaTestMat = lrp->cracksOverlayAlphaTestMaterial.get();
            if (isMaterialResolved(alphaTestMat)) outMat = &alphaTestMat;
        }
        if (!outMat && crack.forcedMat && isMaterialResolved(*crack.forcedMat)) {
            outMat = crack.forcedMat;
        }
        if (!outMat && lrp) {
            auto const& fallbackMat = lrp->cracksOverlayBlockEntityMaterial.get();
            if (isMaterialResolved(fallbackMat)) outMat = &fallbackMat;
        }
    }
    if (!outMat) return false;

    if (crack.forceTex && static_cast<bool>(*crack.forceTex)) {
        outTex = *crack.forceTex;
        return true;
    }
    if (!lr) return false;
    auto const& frames = lr->mCrackFrames.get();
    if (stage < 0 || static_cast<size_t>(stage) >= frames.size()) return false;
    auto const& ptr  = frames[static_cast<size_t>(stage)];
    auto const* data = ptr.mClientTexture.get();
    if (!data || !data->mClientTexture.get() || data->mIsMissingTexture == IsMissingTexture::Yes) return false;
    outTex = ptr;
    return true;
}

mce::MaterialPtr const* blockMaterialLocked(ItemInHandRenderer& renderer, IClientInstance& client, bool blended) {
    auto& slot = blended ? cachedWorldBlendMaterial : cachedWorldMaterial;
    if (!slot) {
        int const lighting = resourceKey ? resourceKey->lighting : 0;
        if (lighting == 1 || lighting == 2) {
            slot.emplace(
                mce::RenderMaterialGroup::switchable(),
                HashedString{blended ? "entity_alphablend" : "entity_alphatest"}
            );
        }
        if (!slot || !isMaterialResolved(*slot)) {
            auto* selected = model::heldMaterial(
                renderer,
                lighting,
                blended,
                [&](bool blend) -> mce::MaterialPtr const* {
                    auto& dispatcher = client.getBlockEntityRenderDispatcher();
                    auto* moving = static_cast<MovingBlockActorRenderer*>(
                        dispatcher.mRenderers.get()[BlockActorRendererId::MovingBlock].get()
                    );
                    if (!moving) return nullptr;
                    auto layer = blend ? BlockRenderLayer::RenderlayerBlend : BlockRenderLayer::RenderlayerAlphatest;
                    return &moving->mBlockMaterials[static_cast<int>(layer)].get();
                }
            );
            if (selected && isMaterialResolved(*selected)) {
                slot.emplace(*selected);
            } else if (!slot || !isMaterialResolved(*slot)) {
                slot.emplace(
                    mce::RenderMaterialGroup::common(),
                    HashedString{blended ? "entity_blend" : "entity_alphatest"}
                );
            }
        }
    }
    return isMaterialResolved(*slot) ? &*slot : nullptr;
}

// ---------------------------------------------------------------------------
// Blockstate & BlockEntity helpers
// ---------------------------------------------------------------------------

bool readStateBool(CompoundTag const& states, std::string_view key, bool fallback = false) {
    if (states.contains(key, Tag::Byte)) return static_cast<int>(states[key]) != 0;
    if (states.contains(key, Tag::Int)) return static_cast<int>(states[key]) != 0;
    return fallback;
}

int readStateInt(CompoundTag const& states, std::string_view key, int fallback = 0) {
    if (states.contains(key, Tag::Int)) return static_cast<int>(states[key]);
    if (states.contains(key, Tag::Byte)) return static_cast<int>(states[key]);
    return fallback;
}

std::string readStateString(CompoundTag const& states, std::string_view key, std::string_view fallback = "") {
    if (states.contains(key, Tag::String)) {
        return static_cast<std::string const&>(states[key]);
    }
    return std::string(fallback);
}

struct DecoState {
    std::string cardinal = "north";
    int         part     = 0;
    bool        stand    = true;
};

DecoState readDecoState(Block const& block) {
    DecoState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    out.cardinal       = readStateString(states, "minecraft:cardinal_direction", "north");
    out.part           = readStateInt(states, "tacz:part", 0);
    out.stand          = readStateBool(states, "tacz:stand", true);
    return out;
}

struct PegboardBlockState {
    std::string       cardinal = "north";
    bool              dyed     = false;
    mb::PegboardShape shape    = mb::PegboardShape::Straight;
};

PegboardBlockState readPegboardState(Block const& block) {
    PegboardBlockState out;
    auto const&        ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    out.cardinal       = mb::normalizeCardinal(readStateString(states, "minecraft:cardinal_direction", "north"));
    out.dyed           = readStateBool(states, "tacz:dyed", false);
    out.shape          = mb::parsePegboardShape(readStateString(states, "tacz:shape", "straight"));
    return out;
}

struct DisplayCaseBlockState {
    std::string cardinal = "north";
    bool        locked   = true;
    bool        left     = false;
    bool        right    = false;
    bool        up       = false;
    bool        down     = false;
};

DisplayCaseBlockState readDisplayCaseState(Block const& block) {
    DisplayCaseBlockState out;
    auto const&           ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    out.cardinal       = mb::normalizeCardinal(readStateString(states, "minecraft:cardinal_direction", "north"));
    out.locked         = readStateBool(states, "tacz:locked", true);
    out.left           = readStateBool(states, "tacz:left", false);
    out.right          = readStateBool(states, "tacz:right", false);
    out.up             = readStateBool(states, "tacz:up", false);
    out.down           = readStateBool(states, "tacz:down", false);
    return out;
}

std::string readCardinalState(Block const& block) {
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return "north";
    auto const& states = ser["states"].get<CompoundTag>();
    return std::string(mb::normalizeCardinal(readStateString(states, "minecraft:cardinal_direction", "north")));
}

std::optional<int> readPegboardItemColor(ItemStackBase const& item) {
    if (item.isNull() || !item.mUserData) return std::nullopt;
    if (item.mUserData->contains("TaczPegboardColor", Tag::Int)) {
        int const c = static_cast<int>((*item.mUserData)["TaczPegboardColor"]);
        if (c >= 0) return c & 0xFFFFFF;
    }
    return std::nullopt;
}

inline constexpr std::string_view AmmoBoxItemName        = "tacz:ammo_box";
inline constexpr uint32_t         DefaultAmmoBoxColorRgb = 0x727D6Bu;
inline constexpr int              AmmoBoxStackSize       = 3; // Java SyncConfig.AMMO_BOX_STACK_SIZE default

struct AmmoBoxInfo {
    std::string ammoId;
    int         ammoCount       = 0;
    int         level           = 0;
    bool        creative        = false;
    bool        allTypeCreative = false;
    uint32_t    colorRgb        = DefaultAmmoBoxColorRgb;
};

bool isAmmoBoxItem(ItemStackBase const& item) {
    return !item.isNull() && item.getTypeName() == AmmoBoxItemName;
}

AmmoBoxInfo readAmmoBoxInfo(ItemStackBase const& item) {
    AmmoBoxInfo info;
    if (item.isNull() || !item.mUserData) return info;
    auto const& tag = *item.mUserData;
    if (tag.contains("AmmoId", Tag::String)) {
        info.ammoId = static_cast<std::string const&>(tag["AmmoId"]);
    }
    info.ammoCount       = std::max(0, readStateInt(tag, "AmmoCount", 0));
    info.level           = std::clamp(readStateInt(tag, "Level", 0), 0, 2);
    info.creative        = readStateBool(tag, "Creative", false);
    info.allTypeCreative = readStateBool(tag, "AllTypeCreative", false);
    if (tag.contains("TaczAmmoBoxColor", Tag::Int)) {
        int const c = static_cast<int>(tag["TaczAmmoBoxColor"]);
        if (c >= 0) info.colorRgb = static_cast<uint32_t>(c) & 0xFFFFFFu;
    } else if (tag.contains("display", Tag::Compound)) {
        auto const& disp = tag["display"].get<CompoundTag>();
        if (disp.contains("color", Tag::Int)) {
            int const c = static_cast<int>(disp["color"]);
            if (c >= 0) info.colorRgb = static_cast<uint32_t>(c) & 0xFFFFFFu;
        }
    }
    return info;
}

std::string_view ammoBoxModelId(AmmoBoxInfo const& info) {
    if (info.allTypeCreative) {
        return "tacz:item/ammo_box/all_type_creative_ammo_box";
    }
    bool const hasAmmo = !info.ammoId.empty() && info.ammoId != "tacz:empty";
    if (info.creative) {
        return hasAmmo ? "tacz:item/ammo_box/creative_ammo_box_close"
                       : "tacz:item/ammo_box/creative_ammo_box_open";
    }
    bool const isOpen = !hasAmmo || info.ammoCount <= 0;
    switch (info.level) {
    case 1:  return isOpen ? "tacz:item/ammo_box/gold_ammo_box_open" : "tacz:item/ammo_box/gold_ammo_box_close";
    case 2:  return isOpen ? "tacz:item/ammo_box/diamond_ammo_box_open" : "tacz:item/ammo_box/diamond_ammo_box_close";
    default: return isOpen ? "tacz:item/ammo_box/iron_ammo_box_open" : "tacz:item/ammo_box/iron_ammo_box_close";
    }
}

std::optional<int> ammoBoxBarWidth(AmmoBoxInfo const& info, pack::GunPackRegistry const* packs) {
    if (info.allTypeCreative || info.creative) return std::nullopt;
    if (info.ammoId.empty() || info.ammoId == "tacz:empty" || info.ammoCount <= 0) return std::nullopt;
    double widthPercent = 0.0;
    if (packs) {
        if (auto parsedId = pack::ResourceId::parse(info.ammoId)) {
            if (auto const* ammo = packs->ammo(*parsedId)) {
                int const    stackSize = pack::ammoStackLimit(ammo->index.stackSize);
                int const    mult      = info.level + 1;
                int const    boxMult   = std::max(1, config::activeServerConfig().ammoBoxStackSize);
                double const total     = static_cast<double>(stackSize * boxMult * mult);
                if (total > 0.0) {
                    widthPercent = std::clamp(static_cast<double>(info.ammoCount) / total, 0.0, 1.0);
                }
            }
        }
    }
    return std::clamp(static_cast<int>(1.0 + 12.0 * widthPercent), 1, 13);
}

BrightnessPair sampleMaxNeighborBrightness(BlockSource& region, BlockPos const& pos) {
    int const      minY = static_cast<int>(region.getMinHeight());
    int const      maxY = static_cast<int>(region.getMaxHeight()) - 1;
    BrightnessPair best = region.getBrightnessPair(pos);
    if (maxY < minY) return best;

    static constexpr std::array<BlockPos, 6> kOffsets{{
        {1, 0, 0},
        {-1, 0, 0},
        {0, 1, 0},
        {0, -1, 0},
        {0, 0, 1},
        {0, 0, -1},
    }};
    for (auto const& off : kOffsets) {
        BlockPos const       neighbor{pos.x + off.x, std::clamp(pos.y + off.y, minY, maxY), pos.z + off.z};
        BrightnessPair const bp = region.getBrightnessPair(neighbor);
        best.sky->mValue        = std::max(best.sky->mValue, bp.sky->mValue);
        best.block->mValue      = std::max(best.block->mValue, bp.block->mValue);
    }
    return best;
}

BlockPos sampleBrightestNeighborPos(BlockSource& region, BlockPos const& pos) {
    int const minY = static_cast<int>(region.getMinHeight());
    int const maxY = static_cast<int>(region.getMaxHeight()) - 1;
    if (maxY < minY) return pos;

    BlockPos             bestPos = pos;
    BrightnessPair const selfBp  = region.getBrightnessPair(pos);
    int bestScore = static_cast<int>(std::max(selfBp.block->mValue, selfBp.sky->mValue)) * 32
                  + static_cast<int>(selfBp.block->mValue) + static_cast<int>(selfBp.sky->mValue);

    static constexpr std::array<BlockPos, 6> kOffsets{{
        {1, 0, 0},
        {-1, 0, 0},
        {0, 1, 0},
        {0, -1, 0},
        {0, 0, 1},
        {0, 0, -1},
    }};
    for (auto const& off : kOffsets) {
        BlockPos const       neighbor{pos.x + off.x, std::clamp(pos.y + off.y, minY, maxY), pos.z + off.z};
        BrightnessPair const bp    = region.getBrightnessPair(neighbor);
        int const            score = static_cast<int>(std::max(bp.block->mValue, bp.sky->mValue)) * 32
                        + static_cast<int>(bp.block->mValue) + static_cast<int>(bp.sky->mValue);
        if (score > bestScore) {
            bestScore = score;
            bestPos   = neighbor;
        }
    }
    return bestPos;
}

void setupWorldBlockLighting(
    ScreenContext&          screen,
    BaseActorRenderContext& context,
    BlockSource&            region,
    BlockPos const&         samplePos,
    LightTexture&           light,
    bool                    fullbright
) {
    if (fullbright) {
        BrightnessPair const fb{Brightness{15}, Brightness{15}};
        ActorShaderManager::setupShaderParameters(
            screen, region, fb, glm::vec4(1.f), 1.f, false, light, Vec2{1.f, 1.f}, Vec4{0.f, 0.f, 0.f, 0.f}
        );
        return;
    }
    ActorShaderManager::setupShaderParameters(
        screen,
        region,
        samplePos,
        context.mFrameAlpha,
        context.mIgnoresLighting && !context.mForceLightingOn,
        light,
        context.mLightVolumeManager,
        Vec2{1.f, 1.f},
        Vec4{0.f, 0.f, 0.f, 0.f},
        shaderpacking::BlockLightingFlags{}
    );
}

uint64_t hashSherds(std::array<std::string, 4> const& sherds) {
    uint64_t h = 14695981039346656037ull;
    for (auto const& s : sherds) {
        h ^= s.size();
        h *= 1099511628211ull;
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ull;
        }
    }
    return h;
}

std::optional<mb::PegboardData> readPegboardData(BlockActor const* actor) {
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return std::nullopt;
    auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
    if (auto payload = mb::unpackSherdSlots(pot.mSherdItemNames.get(), mb::PegboardDataPrefix)) {
        return mb::decodePegboardData(*payload);
    }
    return std::nullopt;
}

std::optional<mb::DisplayCaseData> readDisplayCaseData(BlockActor const* actor) {
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return std::nullopt;
    auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
    if (auto payload = mb::unpackSherdSlots(pot.mSherdItemNames.get(), mb::DisplayCaseDataPrefix)) {
        return mb::decodeDisplayCaseData(*payload);
    }
    return std::nullopt;
}

ItemStack buildDisplaySlotStack(mb::StoredDisplaySlot const& slot) {
    ItemStack st;
    st.reinit(slot.itemName, 1, 0);
    if (!st.isNull() && !slot.nbtJson.empty()) {
        if (auto parsed = CompoundTag::fromSnbt(slot.nbtJson)) {
            st.setUserData(std::make_unique<CompoundTag>(std::move(*parsed)));
        }
    }
    return st;
}

std::array<std::optional<CachedSlotItem>, 32> resolveCachedActorSlots(
    BlockPosKey const&                               key,
    DecoratedPotBlockActor const&                    pot,
    std::span<std::optional<mb::StoredDisplaySlot> const> rawSlots,
    uint64_t                                         tickId
) {
    uint64_t const h = hashSherds(pot.mSherdItemNames.get());
    std::lock_guard lock(slotCacheMutex);
    auto& entry = slotActorCache[key];
    entry.lastSeenTick = tickId;
    if (entry.hash != h) {
        entry.hash = h;
        for (auto& s : entry.slots) s.reset();
        size_t const n = std::min(rawSlots.size(), entry.slots.size());
        for (size_t i = 0; i < n; ++i) {
            if (!rawSlots[i] || rawSlots[i]->itemName.empty()) continue;
            ItemStack st = buildDisplaySlotStack(*rawSlots[i]);
            if (!st.isNull()) {
                entry.slots[i] = CachedSlotItem{std::move(st), rawSlots[i]->rot};
            }
        }
    }
    return entry.slots;
}

bool canPlaceOnDisplaySlot(ItemStackBase const& item) {
    if (item.isNull()) return false;
    auto const  srvCfg  = config::activeServerConfig();
    auto const* rawItem = item.mItem.get();
    return mb::canPlaceOnPegboard(
        item.getTypeName(),
        nbt::readGun(item).has_value(),
        nbt::readAttachmentId(item).has_value(),
        nbt::readAmmoId(item).has_value(),
        srvCfg.gunPegboardWhitelistItems,
        srvCfg.gunPegboardBlacklistItems,
        [rawItem](std::string_view tag) { return rawItem && rawItem->hasTag(ItemTag{HashedString{tag}}); }
    );
}

struct ResolvedStatueGun {
    ItemStack            storage;
    ItemStackBase const* stack = nullptr;
    nbt::GunItemState    state;
};

std::optional<ResolvedStatueGun> resolveStatueGun(BlockActor const& actor) {
    if (actor.getType() != BlockActorType::DecoratedPot) return std::nullopt;
    auto const& pot = static_cast<DecoratedPotBlockActor const&>(actor);

    ItemStack const& contained = pot.mContainedItem.get();
    if (!contained.isNull()) {
        if (auto state = nbt::readGun(contained)) {
            ResolvedStatueGun res;
            res.stack = &contained;
            res.state = std::move(*state);
            return res;
        }
    }

    auto const visOpt = mb::decodeStatueGunVisual(pot.mSherdItemNames->at(0));
    if (!visOpt) return std::nullopt;
    auto const& vis = *visOpt;
    auto gunId      = pack::ResourceId::parse(vis.gunId);
    if (!gunId) return std::nullopt;

    ResolvedStatueGun res;
    res.storage.reinit(std::string(pack::itemType(pack::ItemKind::Gun)), 1, 0);
    if (res.storage.isNull()) return std::nullopt;

    auto tag = std::make_unique<CompoundTag>();
    (*tag)[nbt::GunId] = StringTag{gunId->toString()};
    if (vis.displayId) (*tag)[nbt::GunDisplayId] = StringTag{*vis.displayId};
    if (vis.gunLaserColor) (*tag)[nbt::LaserColor] = IntTag{*vis.gunLaserColor};
    for (auto const& type : gun::AttachmentTypes) {
        auto it = vis.attachments.find(std::string(type.serialized));
        if (it == vis.attachments.end()) continue;
        auto attId = pack::ResourceId::parse(it->second);
        if (!attId) continue;
        ItemStack att;
        att.reinit(std::string(pack::itemType(pack::ItemKind::Attachment)), 1, 0);
        if (att.isNull()) continue;
        nbt::writeAttachmentId(att, *attId);
        if (auto colIt = vis.attachmentLaserColors.find(std::string(type.serialized));
            colIt != vis.attachmentLaserColors.end()) {
            auto aTag                = att.mUserData ? att.mUserData->clone() : std::make_unique<CompoundTag>();
            (*aTag)[nbt::LaserColor] = IntTag{colIt->second};
            att.setUserData(std::move(aTag));
        }
        if (auto saved = att.save(SaveContext{})) {
            (*saved)["id"]    = StringTag{std::string(pack::itemType(pack::ItemKind::Attachment))};
            (*saved)["Count"] = ByteTag{1};
            (*tag)["Attachment" + std::string(type.constant)] = *saved;
        }
    }
    res.storage.setUserData(std::move(tag));
    auto parsed = nbt::readGun(res.storage);
    if (!parsed) return std::nullopt;
    res.stack = &res.storage;
    res.state = std::move(*parsed);
    return res;
}

pack::ItemTransform generatedItemTransform(workbenchrender::ItemPose pose) {
    using P = workbenchrender::ItemPose;
    switch (pose) {
    case P::FirstPersonRight:
        return {{0.f, -90.f, 25.f}, {1.13f, 3.2f, 1.13f}, {0.68f, 0.68f, 0.68f}};
    case P::FirstPersonLeft:
        return {{0.f, 90.f, -25.f}, {1.13f, 3.2f, 1.13f}, {0.68f, 0.68f, 0.68f}};
    case P::ThirdPersonRight:
    case P::ThirdPersonLeft:
        return {{0.f, 0.f, 0.f}, {0.f, 3.f, 1.f}, {0.55f, 0.55f, 0.55f}};
    case P::Ground:
        return {{0.f, 0.f, 0.f}, {0.f, 2.f, 0.f}, {0.5f, 0.5f, 0.5f}};
    case P::Fixed:
        return {{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, {1.f, 1.f, 1.f}};
    }
    return {};
}

char const* javaPoseKey(workbenchrender::ItemPose pose) {
    using P = workbenchrender::ItemPose;
    switch (pose) {
    case P::FirstPersonRight: return "firstperson_righthand";
    case P::FirstPersonLeft:  return "firstperson_lefthand";
    case P::ThirdPersonRight: return "thirdperson_righthand";
    case P::ThirdPersonLeft:  return "thirdperson_lefthand";
    case P::Ground:           return "ground";
    case P::Fixed:            return "fixed";
    }
    return "thirdperson_righthand";
}

void drawJavaBatches(
    IClientInstance&              client,
    BaseActorRenderContext&       context,
    mce::TextureGroup&            textures,
    ScreenContext&                screen,
    BlockSource&                  region,
    BlockPos const&               lightSamplePos,
    LightTexture&                 light,
    mce::MaterialPtr const&       material,
    JavaMeshGroup&                group,
    std::optional<int>            tintRgb,
    bool                          dyed,
    dragon::RenderMetadata const* renderMetadata
) {
    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};

    for (auto& batch : group.batches) {
        if (!batch.mesh || batch.vertexCount == 0) continue;
        std::optional<uint32_t> const batchTint =
            (batch.tinted && dyed && tintRgb)
                ? std::optional<uint32_t>{static_cast<uint32_t>(*tintRgb) & 0xFFFFFFu}
                : std::nullopt;
        TextureVariant const* tex = resolveJavaBatchTextureLocked(client, textures, batch.textureId, batchTint);
        if (!tex) continue;

        setupWorldBlockLighting(screen, context, region, lightSamplePos, light, batch.fullbright);

        screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
        screen.currentShaderColor.dirty = true;

        bool pbrDrawn = false;
        if (resourceKey && resourceKey->lighting == 2 && !batch.cpuVertices.empty()) {
            if (auto texIt = javaTextures.find(batch.textureId);
                texIt != javaTextures.end() && (texIt->second.mersData || texIt->second.normalData)) {
                if (!batch.pbrAttempted) {
                    batch.pbrAttempted = true;
                    auto box = std::make_unique<client::pbr::SkinnedMeshBox>();
                    if (box->build(screen, batch.cpuVertices, false, "tacz jb pbr")) {
                        batch.pbrMesh = std::move(box);
                    }
                }
                if (batch.pbrMesh) {
                    pbrDrawn = client::pbr::draw(
                        screen,
                        *batch.pbrMesh,
                        *tex,
                        texIt->second.mersData,
                        texIt->second.normalData,
                        false,
                        renderMetadata
                    );
                }
            }
        }
        if (!pbrDrawn) {
            batch.mesh->renderMesh(
                screen,
                material,
                *tex,
                0,
                batch.vertexCount,
                OffscreenCaptureDescription{},
                nullptr
            );
        }
    }
}

void drawWireframeLines(
    ScreenContext&                 screen,
    mce::MaterialPtr const&        material,
    glm::vec3 const&               relativePos,
    std::span<mb::LineSeg const>   segs,
    mce::Color const&              color
) {
    if (segs.empty() || !material.mRenderMaterialInfoPtr) return;
    auto& stack = screen.camera.worldMatrixStack.get();
    if (stack.stack->empty()) return;

    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::LineList, static_cast<int>(segs.size() * 2), false);
    batch.color(1.f, 1.f, 1.f, 1.f);
    for (auto const& seg : segs) {
        batch.vertex(seg.a.x, seg.a.y, seg.a.z);
        batch.vertex(seg.b.x, seg.b.y, seg.b.z);
    }
    auto mesh = batch.end(Tessellator::UploadMode::Buffered, "tacz block wireframe", SupplementaryFieldAutoGenerationMode{});
    if (!mesh.isValid()) return;

    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
    screen.currentShaderColor.color = color;
    screen.currentShaderColor.dirty = true;

    glm::mat4 const topMat = stack.top()._m.get();
    auto            matrix = stack.push(false);
    matrix.stack->_isDirty = true;
    matrix.mat->_m         = glm::translate(topMat, relativePos);
    try {
        mesh.renderMesh(
            screen,
            material,
            TextureVariant{},
            0,
            static_cast<uint>(segs.size() * 2),
            OffscreenCaptureDescription{},
            nullptr
        );
    } catch (...) {
        popMatrix(matrix);
        throw;
    }
    popMatrix(matrix);
}

glm::vec3 slotFrontNormal(std::string_view slotCardinal) {
    auto const c = mb::normalizeCardinal(slotCardinal);
    if (c == "south") return {0.0f, 0.0f, 1.0f};
    if (c == "east")  return {1.0f, 0.0f, 0.0f};
    if (c == "west")  return {-1.0f, 0.0f, 0.0f};
    return {0.0f, 0.0f, -1.0f};
}

void appendSlotHighlightLines(
    std::vector<mb::LineSeg>& out,
    std::string_view          slotCardinal,
    int                       localSlot0to15
) {
    auto            segs   = mb::slotHighlightWireframe(slotCardinal, localSlot0to15);
    glm::vec3 const offset = slotFrontNormal(slotCardinal) * 0.004f;
    for (auto& seg : segs) {
        seg.a += offset;
        seg.b += offset;
        out.push_back(seg);
    }
}

void drawColoredWireframeLines(
    BaseActorRenderContext&      renderContext,
    BlockSource&                 region,
    glm::vec3 const&             relativePos,
    std::span<mb::LineSeg const> segs,
    mce::Color const&            color
) {
    if (segs.empty() || !renderContext.mImpl) return;
    auto& client = renderContext.mClientInstance;
    auto& screen = renderContext.mScreenContext;
    auto& stack  = screen.camera.worldMatrixStack.get();
    if (stack.stack->empty()) return;

    auto const world    = shooter::worldToken();
    auto       textures = client.getTextureGroup();
    auto       buffers  = screen.tessellator.mBufferResourceService.lock();
    if (!world || !textures || !buffers) return;

    std::optional<mce::TexturePtr> whiteTexCopy;
    {
        auto const      key = makeKey(client, world, textures.get(), buffers.get());
        std::lock_guard lock(cacheMutex);
        auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
        if (!ensureScopeLocked(key, *packs)) return;
        if (auto const* wt = ensureWhiteTextureLocked(client, *textures)) {
            whiteTexCopy = *wt;
        }
    }

    auto* light = client.getLightTexture();
    if (!light || !whiteTexCopy) return;

    auto* moving = static_cast<MovingBlockActorRenderer*>(
        client.getBlockEntityRenderDispatcher().mRenderers.get()[BlockActorRendererId::MovingBlock].get()
    );
    mce::MaterialPtr const* material =
        moving ? &moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get()
               : &renderContext.mItemInHandRenderer.mMatBlendBlock.get();
    if (!material || !material->mRenderMaterialInfoPtr) return;

    constexpr float        radius = 0.0025f;
    std::vector<glm::vec3> quadPositions;
    quadPositions.reserve(segs.size() * 16);
    for (auto const& seg : segs) {
        glm::vec3 const delta = seg.b - seg.a;
        float const     len   = glm::length(delta);
        if (len <= 1e-6f) continue;
        glm::vec3 const dir  = delta / len;
        glm::vec3 const ref  = (std::abs(dir.y) > 0.99f) ? glm::vec3{1.f, 0.f, 0.f} : glm::vec3{0.f, 1.f, 0.f};
        glm::vec3 const uVec = glm::normalize(glm::cross(dir, ref)) * radius;
        glm::vec3 const vVec = glm::normalize(glm::cross(dir, uVec)) * radius;
        glm::vec3 const c[4] = {
            -uVec - vVec,
            uVec - vVec,
            uVec + vVec,
            -uVec + vVec,
        };
        for (int k = 0; k < 4; ++k) {
            glm::vec3 const& o0 = c[k];
            glm::vec3 const& o1 = c[(k + 1) & 3];
            quadPositions.push_back(seg.a + o0);
            quadPositions.push_back(seg.a + o1);
            quadPositions.push_back(seg.b + o1);
            quadPositions.push_back(seg.b + o0);
        }
    }
    if (quadPositions.empty()) return;

    static constexpr std::array<glm::vec2, 4> kQuadUvs{
        glm::vec2{0.0f, 0.0f},
        glm::vec2{1.0f, 0.0f},
        glm::vec2{1.0f, 1.0f},
        glm::vec2{0.0f, 1.0f},
    };
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(quadPositions.size()), false);
    batch.color(color.r, color.g, color.b, color.a);
    glm::vec2 const lightUv = model::ammo::lightUV(15);
    for (size_t i = 0; i < quadPositions.size(); ++i) {
        auto const& v            = quadPositions[i];
        batch.mNextUV[0]         = kQuadUvs[i & 3];
        batch.mNextUV[1]         = lightUv;
        batch.mNextNormal        = glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.x, v.y, v.z);
    }
    constexpr auto fields = static_cast<SupplementaryFieldAutoGenerationMode>(3);
    auto           mesh   = batch.end(Tessellator::UploadMode::Buffered, "tacz block slot wireframe", fields);
    if (!mesh.isValid()) return;

    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
    screen.currentShaderColor.color = mce::Color{1.0f, 1.0f, 1.0f, 1.0f};
    screen.currentShaderColor.dirty = true;

    BrightnessPair full;
    full.sky->mValue   = 15;
    full.block->mValue = 15;
    ActorShaderManager::setupShaderParameters(
        screen,
        region,
        full,
        glm::vec4(1.0f),
        1.0f,
        true,
        *light,
        Vec2{1.0f, 1.0f},
        Vec4{0.0f, 0.0f, 0.0f, 0.0f}
    );

    TextureVariant const whiteTex = *whiteTexCopy;
    glm::mat4 const      topMat   = stack.top()._m.get();
    auto                 matrix   = stack.push(false);
    matrix.stack->_isDirty        = true;
    matrix.mat->_m                = glm::translate(topMat, relativePos);
    try {
        std::optional<model::hole::SingleBlockScope> flags;
        if (moving) flags.emplace(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
        mesh.renderMesh(
            screen,
            *material,
            whiteTex,
            0,
            static_cast<uint>(quadPositions.size()),
            OffscreenCaptureDescription{},
            nullptr
        );
    } catch (...) {
        popMatrix(matrix);
        throw;
    }
    popMatrix(matrix);
}

static_assert(std::is_same_v<
              decltype(&LevelRendererPlayer::renderHitSelect),
              void (LevelRendererPlayer::*)(BaseActorRenderContext&, BlockSource&, BlockPos const&, bool) const>);

LL_TYPE_INSTANCE_HOOK(
    RenderHitSelectHook,
    ll::memory::HookPriority::Normal,
    LevelRendererPlayer,
    &LevelRendererPlayer::renderHitSelect,
    void,
    BaseActorRenderContext& renderContext,
    BlockSource&            region,
    BlockPos const&         pos,
    bool                    fancyGraphics
) {
    auto const world = shooter::worldToken();
    if (!world || !shooter::ownsClient(&this->mClientInstance)) {
        origin(renderContext, region, pos, fancyGraphics);
        return;
    }

    Block const&      block     = region.getBlock(pos);
    std::string const blockName = block.getTypeName();

    auto& screen = renderContext.mScreenContext;
    glm::vec3 const camera = renderContext.mImpl
                               ? glm::vec3{renderContext.mImpl->mCameraPosition->x,
                                           renderContext.mImpl->mCameraPosition->y,
                                           renderContext.mImpl->mCameraPosition->z}
                               : screen.camera.mPosition.get();
    glm::vec3 const rel{
        static_cast<float>(pos.x) - camera.x,
        static_cast<float>(pos.y) - camera.y,
        static_cast<float>(pos.z) - camera.z
    };
    mce::MaterialPtr const& outlineMat = this->mOutlineSelectionMaterial.get();

    if (mb::isTargetBlockName(blockName)) {
        auto const st = readDecoState(block);
        if (st.part == 0 && st.stand) {
            auto const lines = mb::targetLowerTWireframe(st.cardinal);
            drawWireframeLines(screen, outlineMat, rel, lines, mce::Color{0.f, 0.f, 0.f, 0.4f});
            return;
        }
        origin(renderContext, region, pos, fancyGraphics);
        return;
    }

    if (mb::isPegboardBlockName(blockName)) {
        auto const st = readPegboardState(block);
        if (st.shape != mb::PegboardShape::Straight) {
            auto const lines = mb::pegboardCornerWireframe(st.cardinal, st.shape);
            drawWireframeLines(screen, outlineMat, rel, lines, mce::Color{0.f, 0.f, 0.f, 0.4f});
        } else {
            origin(renderContext, region, pos, fancyGraphics);
        }
        return;
    }

    if (mb::isDisplayCaseBlockName(blockName)) {
        origin(renderContext, region, pos, fancyGraphics);
        return;
    }

    origin(renderContext, region, pos, fancyGraphics);
}

} // namespace

bool isTaczDecorationItem(ItemStackBase const& item) {
    return !item.isNull() && mb::isTaczDecorationBlockName(item.getTypeName());
}

bool isCustomBlockGuiItem(ItemStackBase const& item) {
    if (item.isNull()) return false;
    std::string const name = item.getTypeName();
    return mb::isTaczDecorationBlockName(name) || mb::isPegboardBlockName(name)
        || mb::isDisplayCaseBlockName(name) || mb::isAmmoStorageBlockName(name) || isAmmoBoxItem(item);
}

void enable() {
    if (!hitSelectHooked) {
        hitSelectHooked = RenderHitSelectHook::hook() == 0;
    }
    logger().info("[tacz-blocks] LevelRendererPlayer::renderHitSelect hook={}", hitSelectHooked);
}

void disable() {
    if (hitSelectHooked) {
        RenderHitSelectHook::unhook();
        hitSelectHooked = false;
    }
    releaseWorld();
}

void tick(ClientLevel& level) {
    auto client = shooter::worldToken();
    if (!client) return;
    uint64_t const tickId = level.getCurrentTick().tickID;

    std::vector<std::tuple<int, int, int, std::string>> dueStatues;
    int const                                           playerDim = [&] {
        auto ci = ll::service::getClientInstance();
        auto* p = ci ? ci->getLocalPlayer() : nullptr;
        return p ? int(p->getDimensionId()) : 0;
    }();
    {
        std::lock_guard lock(stateMutex);
        latestClientTick = tickId;
        for (auto it = targetAnims.begin(); it != targetAnims.end();) {
            if (it->first.world != client || tickId - it->second.lastSeenTick > 40) {
                it = targetAnims.erase(it);
                continue;
            }
            it->second.oRot = it->second.rot;
            it->second.rot  = mb::targetStepRotation(it->second.rot, it->second.lastStand);
            ++it;
        }
        bool const emitDue = (tickId % static_cast<uint64_t>(mb::StatueParticleIntervalTicks)) == 0;
        for (auto it = statueParticles.begin(); it != statueParticles.end();) {
            if (it->first.world != client || tickId - it->second.lastSeenTick > 40) {
                it = statueParticles.erase(it);
                continue;
            }
            if (emitDue && it->first.dim == playerDim) {
                dueStatues.emplace_back(it->first.x, it->first.y, it->first.z, it->second.cardinal);
            }
            ++it;
        }
    }
    {
        std::lock_guard lock(slotCacheMutex);
        for (auto it = slotActorCache.begin(); it != slotActorCache.end();) {
            if (it->first.world != client || tickId - it->second.lastSeenTick > 100) {
                it = slotActorCache.erase(it);
            } else {
                ++it;
            }
        }
    }

    if (!dueStatues.empty()) {
        thread_local std::mt19937             rng{std::random_device{}()};
        std::uniform_real_distribution<float> velDist(-0.02f, 0.02f);
        for (auto const& [bx, by, bz, cardinal] : dueStatues) {
            ammo::HitParticleSpec spec;
            spec.position = mb::statueParticleOrigin(bx, by, bz, cardinal);
            spec.velocity = {velDist(rng), velDist(rng), velDist(rng)};
            ammo::spawnStandardHitParticle(level, ParticleType::EndRod, spec);
        }
    }
}

namespace {

bool renderItemImpl(
    BaseActorRenderContext&   context,
    ItemStackBase const&      item,
    workbenchrender::ItemPose pose,
    bool                      useWorldPosLighting,
    float                     alpha
);

void drawFixedSlotCustomItem(
    BaseActorRenderContext& context,
    BlockSource&            region,
    BlockPos const&         pos,
    bool                    fullbright,
    ItemStackBase const&    item,
    glm::mat4 const&        itemWorld,
    float                   alpha
) {
    auto& client = context.mClientInstance;
    auto& screen = context.mScreenContext;
    auto* light  = client.getLightTexture();
    auto& stack  = screen.camera.worldMatrixStack.get();
    if (!light || stack.stack->empty()) return;

    BlockPos const lightPos = fullbright ? pos : sampleBrightestNeighborPos(region, pos);
    setupWorldBlockLighting(screen, context, region, lightPos, *light, fullbright);
    auto matrix            = stack.push(false);
    matrix.stack->_isDirty = true;
    matrix.mat->_m         = itemWorld;
    try {
        renderItemImpl(context, item, workbenchrender::ItemPose::Fixed, false, alpha);
    } catch (...) {
        popMatrix(matrix);
        throw;
    }
    popMatrix(matrix);
}

} // namespace

bool renderWorldBlockActor(
    BaseActorRenderContext&                   context,
    BlockActor&                               actor,
    BlockSource&                              region,
    Vec3 const&                               renderPos,
    workbenchrender::CrackOverlayParam const& crack,
    dragon::RenderMetadata const*             renderMetadata
) {
    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    if (!world || !context.mImpl || !shooter::ownsClient(&client)) return false;

    BlockPos const    pos         = actor.getPosition();
    Block const&      block       = region.getBlock(pos);
    std::string const blockName   = block.getTypeName();
    bool const        isCrackPass = (crack.forceTex != nullptr);

    auto& screen   = context.mScreenContext;
    auto& stack    = screen.camera.worldMatrixStack.get();
    auto  textures = client.getTextureGroup();
    auto  buffers  = screen.tessellator.mBufferResourceService.lock();
    auto* light    = client.getLightTexture();
    if (!textures || !buffers || !light || stack.stack->empty()) return false;

    auto const      camera = context.mImpl->mCameraPosition.get();
    glm::vec3 const relative{
        static_cast<float>(pos.x) - camera.x,
        static_cast<float>(pos.y) - camera.y,
        static_cast<float>(pos.z) - camera.z
    };
    glm::mat4 const topMat = stack.top()._m.get();
    int const       dimId  = static_cast<int>(region.getDimensionId());
    uint64_t        tickNow = 0;
    {
        std::lock_guard lock(stateMutex);
        tickNow = latestClientTick;
    }

    auto resolveStageForSingle = [&](BlockPos const& p) -> int {
        if (isCrackPass) return std::clamp(crack.breakingAmount, 0, 9);
        float const prog = queryDestroyProgressForPos(client, p);
        return prog > 0.f ? std::clamp(static_cast<int>(prog * 10.0f), 0, 9) : -1;
    };

    // 1. Target / Statue (Bedrock GeoModels)
    if (mb::isTaczDecorationBlockName(blockName)) {
        auto state = readDecoState(block);
        if (state.part != 0 && !isCrackPass) {
            return true;
        }
        BlockPos const rootPos  = (state.part != 0) ? BlockPos{pos.x, pos.y - 1, pos.z} : pos;
        BlockPos const upperPos = {rootPos.x, rootPos.y + 1, rootPos.z};
        if (state.part != 0) {
            Block const& rootBlock = region.getBlock(rootPos);
            if (rootBlock.getTypeName() != blockName) return true;
            state = readDecoState(rootBlock);
            if (state.part != 0) return true;
        }
        bool const isTarget = mb::isTargetBlockName(blockName);

        float hingeDeg = 0.f;
        if (isTarget) {
            std::lock_guard lock(stateMutex);
            auto& anim        = targetAnims[{world, dimId, rootPos.x, rootPos.y, rootPos.z}];
            if (!isCrackPass) {
                anim.lastStand    = state.stand;
                anim.lastSeenTick = tickNow;
            }
            float const alpha = std::clamp(context.mFrameAlpha, 0.f, 1.f);
            hingeDeg          = -std::lerp(anim.oRot, anim.rot, alpha);
        }

        int crackStage = -1;
        if (isCrackPass) {
            crackStage = std::clamp(crack.breakingAmount, 0, 9);
        } else {
            float const prog = std::max(
                queryDestroyProgressForPos(client, rootPos),
                queryDestroyProgressForPos(client, upperPos)
            );
            if (prog > 0.f) crackStage = std::clamp(static_cast<int>(prog * 10.0f), 0, 9);
        }

        glm::vec3 const rootRelative{
            static_cast<float>(rootPos.x) - camera.x,
            static_cast<float>(rootPos.y) - camera.y,
            static_cast<float>(rootPos.z) - camera.z
        };
        int const maxTargetDist = config::clientConfig().targetRenderDistance;
        if (maxTargetDist <= 0
            || glm::dot(rootRelative, rootRelative)
                > static_cast<float>(maxTargetDist) * static_cast<float>(maxTargetDist)) {
            return true;
        }
        glm::mat4 const baseWorld =
            glm::translate(topMat, rootRelative)
            * (isTarget ? mb::targetWorldBaseMatrix(state.cardinal) : mb::statueWorldBaseMatrix(state.cardinal));

        {
            auto const      key = makeKey(client, world, textures.get(), buffers.get());
            std::lock_guard lock(cacheMutex);
            auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
            if (!ensureScopeLocked(key, *packs)) return false;

            auto* assets = ensureBlockAssetsLocked(client, screen, *textures, blockName);
            if (!assets || !assets->baseMesh.mesh || assets->baseMesh.vertexCount == 0) return false;

            mce::MaterialPtr const* crackMat = nullptr;
            TextureVariant          crackTex;
            bool                    drawCrack = false;
            if (crackStage >= 0) {
                ensurePartCrackMeshUploadedLocked(screen, assets->baseMesh, "tacz deco base crack");
                if (isTarget) {
                    ensurePartCrackMeshUploadedLocked(screen, assets->upperMesh, "tacz deco upper crack");
                    ensurePartCrackMeshUploadedLocked(screen, assets->upperLitMesh, "tacz deco upper lit crack");
                }
                if (assets->baseMesh.crackMesh && assets->baseMesh.crackVertexCount > 0
                    && resolveCrackMaterialAndTex(client, crack, crackStage, crackMat, crackTex)
                    && tryClaimCrackFrameDrawLocked(client, context, world, dimId, rootPos)) {
                    drawCrack = true;
                }
            }
            if (isCrackPass && !drawCrack) return true;

            auto const* material = isCrackPass ? crackMat : blockMaterialLocked(context.mItemInHandRenderer, client);
            if (!material) return false;

            setupWorldBlockLighting(screen, context, region, rootPos, *light, false);

            auto drawPart = [&](MeshPart& part) {
                bool pbrDrawn = false;
                if (resourceKey && resourceKey->lighting == 2 && (assets->mersData || assets->normalData)
                    && !part.cpuVertices.empty()) {
                    if (!part.pbrAttempted) {
                        part.pbrAttempted = true;
                        auto box = std::make_unique<client::pbr::SkinnedMeshBox>();
                        if (box->build(screen, part.cpuVertices, false, "tacz deco pbr")) {
                            part.pbrMesh = std::move(box);
                        }
                    }
                    if (part.pbrMesh) {
                        pbrDrawn = client::pbr::draw(
                            screen,
                            *part.pbrMesh,
                            assets->texture,
                            assets->mersData,
                            assets->normalData,
                            false,
                            renderMetadata
                        );
                    }
                }
                if (!pbrDrawn) {
                    part.mesh->renderMesh(
                        screen,
                        *material,
                        assets->texture,
                        0,
                        part.vertexCount,
                        OffscreenCaptureDescription{},
                        nullptr
                    );
                }
            };

            auto matrix            = stack.push(false);
            matrix.stack->_isDirty = true;
            matrix.mat->_m         = baseWorld;
            try {
                if (!isCrackPass) {
                    drawPart(assets->baseMesh);
                }
                if (drawCrack && crackMat) {
                    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
                    screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                    screen.currentShaderColor.dirty = true;
                    assets->baseMesh.crackMesh->renderMesh(
                        screen,
                        *crackMat,
                        crackTex,
                        0,
                        assets->baseMesh.crackVertexCount,
                        OffscreenCaptureDescription{},
                        nullptr
                    );
                }
                if (isTarget
                    && ((assets->upperMesh.mesh && assets->upperMesh.vertexCount > 0)
                        || (assets->upperLitMesh.mesh && assets->upperLitMesh.vertexCount > 0))) {
                    glm::vec3 const pivot = mb::targetUpperPivotModelSpace();
                    glm::mat4       um    = glm::translate(baseWorld, pivot);
                    if (hingeDeg != 0.f) {
                        um = glm::rotate(um, glm::radians(hingeDeg), {1.f, 0.f, 0.f});
                    }
                    um             = glm::translate(um, -pivot);
                    matrix.mat->_m = um;
                    if (!isCrackPass) {
                        if (assets->upperMesh.mesh && assets->upperMesh.vertexCount > 0) {
                            drawPart(assets->upperMesh);
                        }
                        if (assets->upperLitMesh.mesh && assets->upperLitMesh.vertexCount > 0) {
                            BrightnessPair const fullbright{Brightness{15}, Brightness{15}};
                            ActorShaderManager::setupShaderParameters(
                                screen,
                                region,
                                fullbright,
                                glm::vec4(1.f),
                                1.f,
                                false,
                                *light,
                                Vec2{1.f, 1.f},
                                Vec4{0.f, 0.f, 0.f, 0.f}
                            );
                            drawPart(assets->upperLitMesh);
                        }
                    }
                    if (drawCrack && crackMat) {
                        if (!isCrackPass) {
                            setupWorldBlockLighting(screen, context, region, rootPos, *light, false);
                        }
                        RestoreShaderColor const restoreColor{
                            screen.currentShaderColor,
                            screen.currentShaderColor.color
                        };
                        screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                        screen.currentShaderColor.dirty = true;
                        if (assets->upperMesh.crackMesh && assets->upperMesh.crackVertexCount > 0) {
                            assets->upperMesh.crackMesh->renderMesh(
                                screen,
                                *crackMat,
                                crackTex,
                                0,
                                assets->upperMesh.crackVertexCount,
                                OffscreenCaptureDescription{},
                                nullptr
                            );
                        }
                        if (assets->upperLitMesh.crackMesh && assets->upperLitMesh.crackVertexCount > 0) {
                            assets->upperLitMesh.crackMesh->renderMesh(
                                screen,
                                *crackMat,
                                crackTex,
                                0,
                                assets->upperLitMesh.crackVertexCount,
                                OffscreenCaptureDescription{},
                                nullptr
                            );
                        }
                    }
                }
            } catch (...) {
                popMatrix(matrix);
                throw;
            }
            popMatrix(matrix);
        }

        if (!isCrackPass && !isTarget) {
            auto resolvedGun = resolveStatueGun(actor);
            {
                std::lock_guard lock(stateMutex);
                BlockPosKey const pk{world, dimId, rootPos.x, rootPos.y, rootPos.z};
                if (resolvedGun) {
                    statueParticles[pk] = StatueParticleState{state.cardinal, latestClientTick};
                } else {
                    statueParticles.erase(pk);
                }
            }
            if (resolvedGun && resolvedGun->stack) {
                auto const nowMs =
                    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                        .count();
                glm::mat4 const gunWorld = glm::translate(topMat, rootRelative) * mb::statueGunMatrix(state.cardinal, nowMs);
                render::drawFixedWorldGun(
                    context,
                    region,
                    rootPos,
                    renderPos,
                    *resolvedGun->stack,
                    resolvedGun->state,
                    gunWorld,
                    true
                );
            }
        }
        return true;
    }

    // 2. Gun Pegboard & Glow Gun Pegboard
    if (mb::isPegboardBlockName(blockName)) {
        auto const st      = readPegboardState(block);
        bool const isGlow  = mb::isGlowPegboardBlockName(blockName);
        auto const pegData = readPegboardData(&actor);
        bool const dyed    = st.dyed;
        std::optional<int> pegColor;
        if (pegData && pegData->color) {
            pegColor = pegData->color;
            block::workbench::clearPredictedPegboardColor(pos);
        } else if (dyed) {
            pegColor = block::workbench::lookupPredictedPegboardColor(pos);
        }
        int        yRot    = jb::javaBlockYRotationForCardinal(st.cardinal);
        if (st.shape == mb::PegboardShape::CornerRight) {
            yRot = (yRot + 90) % 360;
        }
        std::string modelId = isGlow ? "tacz:block/glow_gun_pegboard" : "tacz:block/gun_pegboard";
        if (st.shape != mb::PegboardShape::Straight) modelId += "_corner";
        if (dyed) modelId += "_dyed";
        int const crackStage = resolveStageForSingle(pos);

        {
            auto const      key = makeKey(client, world, textures.get(), buffers.get());
            std::lock_guard lock(cacheMutex);
            auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
            if (!ensureScopeLocked(key, *packs)) return false;

            std::array<std::string, 1> const ids{modelId};
            std::string const                cacheKey = fmt::format("{}@{}", modelId, yRot);
            auto* meshGroup = ensureJavaMeshGroupLocked(client, &screen, textures.get(), cacheKey, ids, yRot, true);
            if (!meshGroup) return false;

            mce::MaterialPtr const* crackMat = nullptr;
            TextureVariant          crackTex;
            bool                    drawCrack = false;
            if (crackStage >= 0) {
                ensureJavaCrackMeshUploadedLocked(screen, *meshGroup);
                if (meshGroup->crackMesh && meshGroup->crackVertexCount > 0
                    && resolveCrackMaterialAndTex(client, crack, crackStage, crackMat, crackTex)
                    && tryClaimCrackFrameDrawLocked(client, context, world, dimId, pos)) {
                    drawCrack = true;
                }
            }
            if (isCrackPass && !drawCrack) return true;

            auto const* material = isCrackPass ? crackMat : blockMaterialLocked(context.mItemInHandRenderer, client);
            if (!material) return false;

            auto                 matrix     = stack.push(false);
            matrix.stack->_isDirty          = true;
            matrix.mat->_m                  = glm::translate(topMat, relative);
            try {
                if (!isCrackPass) {
                    drawJavaBatches(
                        client,
                        context,
                        *textures,
                        screen,
                        region,
                        pos,
                        *light,
                        *material,
                        *meshGroup,
                        pegColor,
                        dyed,
                        renderMetadata
                    );
                }
                if (drawCrack && crackMat) {
                    setupWorldBlockLighting(screen, context, region, pos, *light, false);
                    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
                    screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                    screen.currentShaderColor.dirty = true;
                    meshGroup->crackMesh->renderMesh(
                        screen,
                        *crackMat,
                        crackTex,
                        0,
                        meshGroup->crackVertexCount,
                        OffscreenCaptureDescription{},
                        nullptr
                    );
                }
            } catch (...) {
                popMatrix(matrix);
                throw;
            }
            popMatrix(matrix);
        }
        if (isCrackPass) return true;
        {
            int const maxDist = config::clientConfig().targetRenderDistance;
            if (maxDist <= 0
                || glm::dot(relative, relative) > static_cast<float>(maxDist) * static_cast<float>(maxDist)) {
                return true;
            }
        }

        // Render mounted items & 0.65f ghost preview (cacheMutex is unlocked)
        std::array<std::optional<CachedSlotItem>, 32> cachedSlots{};
        if (pegData && actor.getType() == BlockActorType::DecoratedPot) {
            cachedSlots = resolveCachedActorSlots(
                {world, dimId, pos.x, pos.y, pos.z},
                static_cast<DecoratedPotBlockActor const&>(actor),
                pegData->slots,
                tickNow
            );
            for (int s = 0; s < 32; ++s) {
                if (!mb::isPegboardSlotActive(st.shape, s)) continue;
                auto const& itemOpt = cachedSlots[static_cast<size_t>(s)];
                if (!itemOpt) continue;
                glm::mat4 const itemWorld =
                    glm::translate(topMat, relative) * mb::displaySlotWorldMatrix(st.cardinal, st.shape, s, itemOpt->rot);
                if (isCustomBlockGuiItem(itemOpt->stack)) {
                    drawFixedSlotCustomItem(context, region, pos, isGlow, itemOpt->stack, itemWorld, 1.0f);
                } else {
                    render::drawFixedWorldPackItem(
                        context,
                        region,
                        pos,
                        renderPos,
                        itemOpt->stack,
                        itemWorld,
                        isGlow,
                        1.0f
                    );
                }
            }
        }
        return true;
    }

    // 3. Gun Display Case
    if (mb::isDisplayCaseBlockName(blockName)) {
        auto const st         = readDisplayCaseState(block);
        int const  yRot       = jb::javaBlockYRotationForCardinal(st.cardinal);
        auto const caseData   = readDisplayCaseData(&actor);
        int const  crackStage = resolveStageForSingle(pos);

        {
            auto const      key = makeKey(client, world, textures.get(), buffers.get());
            std::lock_guard lock(cacheMutex);
            auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
            if (!ensureScopeLocked(key, *packs)) return false;

            auto const        parts    = jb::displayCaseModelParts(st.left, st.right, st.up, st.down, st.locked);
            std::string const cacheKey = fmt::format(
                "dc:{}{}{}{}{}@{}",
                st.left ? 1 : 0,
                st.right ? 1 : 0,
                st.up ? 1 : 0,
                st.down ? 1 : 0,
                st.locked ? 1 : 0,
                yRot
            );
            auto* meshGroup = ensureJavaMeshGroupLocked(client, &screen, textures.get(), cacheKey, parts, yRot, true);
            if (!meshGroup) return false;

            mce::MaterialPtr const* crackMat = nullptr;
            TextureVariant          crackTex;
            bool                    drawCrack = false;
            if (crackStage >= 0) {
                ensureJavaCrackMeshUploadedLocked(screen, *meshGroup);
                if (meshGroup->crackMesh && meshGroup->crackVertexCount > 0
                    && resolveCrackMaterialAndTex(client, crack, crackStage, crackMat, crackTex)
                    && tryClaimCrackFrameDrawLocked(client, context, world, dimId, pos)) {
                    drawCrack = true;
                }
            }
            if (isCrackPass && !drawCrack) return true;

            auto const* material = isCrackPass ? crackMat : blockMaterialLocked(context.mItemInHandRenderer, client);
            if (!material) return false;

            auto                 matrix     = stack.push(false);
            matrix.stack->_isDirty          = true;
            matrix.mat->_m                  = glm::translate(topMat, relative);
            try {
                if (!isCrackPass) {
                    drawJavaBatches(
                        client,
                        context,
                        *textures,
                        screen,
                        region,
                        pos,
                        *light,
                        *material,
                        *meshGroup,
                        std::nullopt,
                        false,
                        renderMetadata
                    );
                }
                if (drawCrack && crackMat) {
                    setupWorldBlockLighting(screen, context, region, pos, *light, false);
                    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
                    screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                    screen.currentShaderColor.dirty = true;
                    meshGroup->crackMesh->renderMesh(
                        screen,
                        *crackMat,
                        crackTex,
                        0,
                        meshGroup->crackVertexCount,
                        OffscreenCaptureDescription{},
                        nullptr
                    );
                }
            } catch (...) {
                popMatrix(matrix);
                throw;
            }
            popMatrix(matrix);
        }
        if (isCrackPass) return true;
        {
            int const maxDist = config::clientConfig().targetRenderDistance;
            if (maxDist <= 0
                || glm::dot(relative, relative) > static_cast<float>(maxDist) * static_cast<float>(maxDist)) {
                return true;
            }
        }

        std::array<std::optional<CachedSlotItem>, 32> cachedSlots{};
        if (caseData && actor.getType() == BlockActorType::DecoratedPot) {
            cachedSlots = resolveCachedActorSlots(
                {world, dimId, pos.x, pos.y, pos.z},
                static_cast<DecoratedPotBlockActor const&>(actor),
                caseData->slots,
                tickNow
            );
            for (int s = 0; s < 16; ++s) {
                auto const& itemOpt = cachedSlots[static_cast<size_t>(s)];
                if (!itemOpt) continue;
                glm::mat4 const itemWorld =
                    glm::translate(topMat, relative)
                    * mb::displaySlotWorldMatrix(st.cardinal, mb::PegboardShape::Straight, s, itemOpt->rot);
                if (isCustomBlockGuiItem(itemOpt->stack)) {
                    drawFixedSlotCustomItem(context, region, pos, true, itemOpt->stack, itemWorld, 1.0f);
                } else {
                    render::drawFixedWorldPackItem(
                        context,
                        region,
                        pos,
                        renderPos,
                        itemOpt->stack,
                        itemWorld,
                        true,
                        1.0f
                    );
                }
            }
        }
        return true;
    }

    // 4. Ammo Storage (Iron, Gold, Diamond)
    if (mb::isAmmoStorageBlockName(blockName)) {
        std::string const cardinal   = readCardinalState(block);
        int const         yRot       = jb::javaBlockYRotationForCardinal(cardinal);
        std::string const modelId    = javaModelIdForItem(blockName, std::nullopt);
        int const         crackStage = resolveStageForSingle(pos);
        if (modelId.empty()) return false;

        auto const      key = makeKey(client, world, textures.get(), buffers.get());
        std::lock_guard lock(cacheMutex);
        auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
        if (!ensureScopeLocked(key, *packs)) return false;

        std::array<std::string, 1> const ids{modelId};
        std::string const                cacheKey  = fmt::format("{}@{}", modelId, yRot);
        auto*                            meshGroup = ensureJavaMeshGroupLocked(client, &screen, textures.get(), cacheKey, ids, yRot, true);
        if (!meshGroup) return false;

        mce::MaterialPtr const* crackMat = nullptr;
        TextureVariant          crackTex;
        bool                    drawCrack = false;
        if (crackStage >= 0) {
            ensureJavaCrackMeshUploadedLocked(screen, *meshGroup);
            if (meshGroup->crackMesh && meshGroup->crackVertexCount > 0
                && resolveCrackMaterialAndTex(client, crack, crackStage, crackMat, crackTex)
                && tryClaimCrackFrameDrawLocked(client, context, world, dimId, pos)) {
                drawCrack = true;
            }
        }
        if (isCrackPass && !drawCrack) return true;

        auto const* material = isCrackPass ? crackMat : blockMaterialLocked(context.mItemInHandRenderer, client);
        if (!material) return false;

        BlockPos const       lightPos   = sampleBrightestNeighborPos(region, pos);
        auto                 matrix     = stack.push(false);
        matrix.stack->_isDirty          = true;
        matrix.mat->_m                  = glm::translate(topMat, relative);
        try {
            if (!isCrackPass) {
                drawJavaBatches(
                    client,
                    context,
                    *textures,
                    screen,
                    region,
                    lightPos,
                    *light,
                    *material,
                    *meshGroup,
                    std::nullopt,
                    false,
                    renderMetadata
                );
            }
            if (drawCrack && crackMat) {
                setupWorldBlockLighting(screen, context, region, lightPos, *light, false);
                RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
                screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                screen.currentShaderColor.dirty = true;
                meshGroup->crackMesh->renderMesh(
                    screen,
                    *crackMat,
                    crackTex,
                    0,
                    meshGroup->crackVertexCount,
                    OffscreenCaptureDescription{},
                    nullptr
                );
            }
        } catch (...) {
            popMatrix(matrix);
            throw;
        }
        popMatrix(matrix);
        return true;
    }

    return false;
}

namespace {

void drawDisplaySlotPreviewImpl(LevelRendererPlayer const&, BaseActorRenderContext& context) {
    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    if (!world || !context.mImpl || !shooter::ownsClient(&client)) return;

    auto* player = client.getLocalPlayer();
    auto* level  = client.getLevel();
    if (!player || !level) return;

    auto const& hit = level->getHitResult();
    if (hit.mType != HitResultType::Tile) return;

    auto& screen = context.mScreenContext;
    auto& stack  = screen.camera.worldMatrixStack.get();
    if (stack.stack->empty()) return;

    BlockSource&      region    = player->getDimensionBlockSource();
    BlockPos const    pos       = hit.mBlock;
    Block const&      block     = region.getBlock(pos);
    std::string const blockName = block.getTypeName();

    bool const isPegboard    = mb::isPegboardBlockName(blockName);
    bool const isDisplayCase = !isPegboard && mb::isDisplayCaseBlockName(blockName);
    if (!isPegboard && !isDisplayCase) return;

    auto const      camera = context.mImpl->mCameraPosition.get();
    glm::vec3 const relative{
        static_cast<float>(pos.x) - camera.x,
        static_cast<float>(pos.y) - camera.y,
        static_cast<float>(pos.z) - camera.z
    };
    int const maxDist = config::clientConfig().targetRenderDistance;
    if (maxDist <= 0 || glm::dot(relative, relative) > static_cast<float>(maxDist) * static_cast<float>(maxDist)) {
        return;
    }

    int const dimId   = static_cast<int>(region.getDimensionId());
    uint64_t  tickNow = 0;
    {
        std::lock_guard lock(stateMutex);
        tickNow = latestClientTick;
    }
    BlockActor const*                             actor = region.getBlockEntity(pos);
    std::array<std::optional<CachedSlotItem>, 32> cachedSlots{};
    bool const shiftHeld = block::workbench::isShiftInputHeld(*player);

    glm::dvec3 const localHit{
        static_cast<double>(hit.mPos.x) - static_cast<double>(pos.x),
        static_cast<double>(hit.mPos.y) - static_cast<double>(pos.y),
        static_cast<double>(hit.mPos.z) - static_cast<double>(pos.z),
    };
    glm::mat4 const topMat = stack.top()._m.get();
    Vec3 const      renderPos{relative.x, relative.y, relative.z};

    if (isPegboard) {
        auto const st      = readPegboardState(block);
        bool const isGlow  = mb::isGlowPegboardBlockName(blockName);
        auto const pegData = readPegboardData(actor);
        if (pegData && actor && actor->getType() == BlockActorType::DecoratedPot) {
            cachedSlots = resolveCachedActorSlots(
                {world, dimId, pos.x, pos.y, pos.z},
                static_cast<DecoratedPotBlockActor const&>(*actor),
                pegData->slots,
                tickNow
            );
        }

        if (shiftHeld) {
            std::vector<mb::LineSeg> redLines;
            for (int s = 0; s < 32; ++s) {
                if (!mb::isPegboardSlotActive(st.shape, s)) continue;
                bool const occ =
                    (pegData && pegData->slots[static_cast<size_t>(s)].has_value())
                    || cachedSlots[static_cast<size_t>(s)].has_value();
                if (!occ) continue;
                appendSlotHighlightLines(redLines, mb::displaySlotFacing(st.cardinal, st.shape, s), s % 16);
            }
            drawColoredWireframeLines(context, region, relative, redLines, mce::Color{1.f, 0.f, 0.f, 1.f});
            return;
        }

        if (auto slotOpt = mb::pegboardHitToSlot(st.cardinal, st.shape, localHit)) {
            bool const occupied =
                (pegData && pegData->slots[static_cast<size_t>(*slotOpt)].has_value())
                || cachedSlots[static_cast<size_t>(*slotOpt)].has_value();
            ItemStack const& held = player->getSelectedItem();
            if (!occupied && canPlaceOnDisplaySlot(held)) {
                glm::mat4 const previewWorld =
                    glm::translate(topMat, relative) * mb::displaySlotWorldMatrix(st.cardinal, st.shape, *slotOpt, 0);
                if (isCustomBlockGuiItem(held)) {
                    drawFixedSlotCustomItem(context, region, pos, isGlow, held, previewWorld, 0.65f);
                } else {
                    render::drawFixedWorldPackItem(
                        context,
                        region,
                        pos,
                        renderPos,
                        held,
                        previewWorld,
                        isGlow,
                        0.65f
                    );
                }
            }
            std::vector<mb::LineSeg> lines;
            appendSlotHighlightLines(lines, mb::displaySlotFacing(st.cardinal, st.shape, *slotOpt), *slotOpt % 16);
            mce::Color const col = occupied ? mce::Color{1.f, 0.f, 0.f, 1.f} : mce::Color{1.f, 1.f, 0.f, 1.f};
            drawColoredWireframeLines(context, region, relative, lines, col);
        }
        return;
    }

    auto const st = readDisplayCaseState(block);
    if (st.locked) return;
    auto const caseData = readDisplayCaseData(actor);
    if (caseData && actor && actor->getType() == BlockActorType::DecoratedPot) {
        cachedSlots = resolveCachedActorSlots(
            {world, dimId, pos.x, pos.y, pos.z},
            static_cast<DecoratedPotBlockActor const&>(*actor),
            caseData->slots,
            tickNow
        );
    }

    if (shiftHeld) {
        std::vector<mb::LineSeg> redLines;
        for (int s = 0; s < 16; ++s) {
            bool const occ =
                (caseData && caseData->slots[static_cast<size_t>(s)].has_value())
                || cachedSlots[static_cast<size_t>(s)].has_value();
            if (!occ) continue;
            appendSlotHighlightLines(redLines, st.cardinal, s);
        }
        drawColoredWireframeLines(context, region, relative, redLines, mce::Color{1.f, 0.f, 0.f, 1.f});
        return;
    }

    if (auto slotOpt = mb::displayCaseHitToSlot(st.cardinal, localHit)) {
        bool const occupied =
            (caseData && caseData->slots[static_cast<size_t>(*slotOpt)].has_value())
            || cachedSlots[static_cast<size_t>(*slotOpt)].has_value();
        ItemStack const& held = player->getSelectedItem();
        if (!occupied && canPlaceOnDisplaySlot(held)) {
            glm::mat4 const previewWorld =
                glm::translate(topMat, relative)
                * mb::displaySlotWorldMatrix(st.cardinal, mb::PegboardShape::Straight, *slotOpt, 0);
            if (isCustomBlockGuiItem(held)) {
                drawFixedSlotCustomItem(context, region, pos, true, held, previewWorld, 0.65f);
            } else {
                render::drawFixedWorldPackItem(
                    context,
                    region,
                    pos,
                    renderPos,
                    held,
                    previewWorld,
                    true,
                    0.65f
                );
            }
        }
        std::vector<mb::LineSeg> lines;
        appendSlotHighlightLines(lines, st.cardinal, *slotOpt);
        mce::Color const col = occupied ? mce::Color{1.f, 0.f, 0.f, 1.f} : mce::Color{1.f, 1.f, 0.f, 1.f};
        drawColoredWireframeLines(context, region, relative, lines, col);
    }
}

bool renderItemImpl(
    BaseActorRenderContext&   context,
    ItemStackBase const&      item,
    workbenchrender::ItemPose pose,
    bool                      useWorldPosLighting,
    float                     alpha
) {
    if (!isCustomBlockGuiItem(item)) return false;
    std::string const blockName = item.getTypeName();

    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    if (!world || !context.mImpl || !shooter::ownsClient(&client)) return false;

    auto& screen   = context.mScreenContext;
    auto& stack    = screen.camera.worldMatrixStack.get();
    auto  textures = client.getTextureGroup();
    auto  buffers  = screen.tessellator.mBufferResourceService.lock();
    if (!textures || !buffers || stack.stack->empty()) return false;

    auto const key = makeKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
    if (!ensureScopeLocked(key, *packs)) return false;

    auto&       renderer = context.mItemInHandRenderer;
    bool const  uiPass   = screen.isDrawingUI;
    bool const  blended  = alpha < 0.999f;
    auto*       moving   = (blended && !uiPass)
                             ? static_cast<MovingBlockActorRenderer*>(
                                   client.getBlockEntityRenderDispatcher()
                                       .mRenderers.get()[BlockActorRendererId::MovingBlock]
                                       .get()
                               )
                             : nullptr;
    mce::MaterialPtr const* previewMat =
        (moving && isMaterialResolved(moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)]))
            ? &moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get()
            : nullptr;
    bool const  usePreviewMesh = previewMat != nullptr;
    auto const* material = uiPass
                             ? ((blended ? renderer.mMatBlendBlock : renderer.mMatAlphaBlock).get().mRenderMaterialInfoPtr
                                    ? &(blended ? renderer.mMatBlendBlock : renderer.mMatAlphaBlock).get()
                                    : nullptr)
                             : (usePreviewMesh ? previewMat : blockMaterialLocked(renderer, client, blended));
    if (!material) return false;

    if (useWorldPosLighting) {
        if (auto* player = client.getLocalPlayer()) {
            model::setupHeldLighting(renderer, screen, context, *player);
        }
    }

    glm::mat4 base = stack.top()._m.get();
    if (pose == workbenchrender::ItemPose::FirstPersonRight || pose == workbenchrender::ItemPose::FirstPersonLeft) {
        base = glm::translate(
            base,
            model::workbench::firstPersonHandAnchor(pose == workbenchrender::ItemPose::FirstPersonRight)
        );
    } else if (pose == workbenchrender::ItemPose::ThirdPersonRight || pose == workbenchrender::ItemPose::ThirdPersonLeft) {
        base = model::thirdPersonJavaHandMatrix(base);
    }

    if (mb::isTaczDecorationBlockName(blockName)) {
        auto* assets = ensureItemAssetsLocked(client, &screen, *textures, blockName, true);
        if (!assets || !assets->mesh || assets->vertexCount == 0) return false;

        if (usePreviewMesh) {
            ensurePreviewMeshUploaded(screen, assets->cpuVertices, assets->previewMesh, assets->previewVertexCount, "tacz deco preview");
        }
        auto const& drawMesh  = (usePreviewMesh && assets->previewMesh && assets->previewVertexCount > 0)
                                    ? *assets->previewMesh
                                    : *assets->mesh;
        uint const  drawCount = (usePreviewMesh && assets->previewMesh && assets->previewVertexCount > 0)
                                    ? assets->previewVertexCount
                                    : assets->vertexCount;

        glm::mat4 const worldMatrix = base * model::workbench::itemDisplayTransform(generatedItemTransform(pose));
        RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
        screen.currentShaderColor.color =
            usePreviewMesh ? mce::Color{1.f, 1.f, 1.f, 1.f} : mce::Color{1.f, 1.f, 1.f, alpha};
        screen.currentShaderColor.dirty = true;

        auto matrix            = stack.push(false);
        matrix.stack->_isDirty = true;
        matrix.mat->_m         = worldMatrix;
        try {
            std::optional<model::hole::SingleBlockScope> sbScope;
            if (usePreviewMesh) sbScope.emplace(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
            drawMesh.renderMesh(
                screen,
                *material,
                assets->texture,
                0,
                drawCount,
                OffscreenCaptureDescription{},
                nullptr
            );
        } catch (...) {
            popMatrix(matrix);
            throw;
        }
        popMatrix(matrix);
        return true;
    }

    // Java block items & Ammo Box
    bool const         isBox   = isAmmoBoxItem(item);
    AmmoBoxInfo        boxInfo{};
    std::optional<int> tintRgb;
    std::string        modelId;
    if (isBox) {
        boxInfo = readAmmoBoxInfo(item);
        tintRgb = static_cast<int>(boxInfo.colorRgb);
        modelId = std::string(ammoBoxModelId(boxInfo));
    } else {
        tintRgb = mb::isPegboardBlockName(blockName) ? readPegboardItemColor(item) : std::nullopt;
        modelId = javaModelIdForItem(blockName, tintRgb);
    }
    if (modelId.empty()) return false;
    bool const hasGlint = (isBox && (boxInfo.creative || boxInfo.allTypeCreative)) || item.isEnchanted();

    std::array<std::string, 1> const ids{modelId};
    auto* meshGroup = ensureJavaMeshGroupLocked(client, &screen, textures.get(), "item:" + modelId + "@0", ids, 0, true);
    auto const* parsed = ensureParsedJavaModelLocked(modelId);
    if (!meshGroup || !parsed) return false;

    auto const      tr          = resolveJavaDisplayTransform(*parsed, javaPoseKey(pose));
    glm::mat4 const worldMatrix = base * javaItemDisplayTransform(tr);

    RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
    auto matrix = stack.push(false);
    matrix.stack->_isDirty          = true;
    matrix.mat->_m                  = worldMatrix;
    try {
        int const lighting = resourceKey ? resourceKey->lighting : 0;
        for (auto& batch : meshGroup->batches) {
            if (!batch.mesh || batch.vertexCount == 0) continue;
            std::optional<uint32_t> const batchTint =
                (batch.tinted && tintRgb)
                    ? std::optional<uint32_t>{static_cast<uint32_t>(*tintRgb) & 0xFFFFFFu}
                    : std::nullopt;
            TextureVariant const* tex = resolveJavaBatchTextureLocked(client, *textures, batch.textureId, batchTint);
            if (!tex) continue;

            if (usePreviewMesh) {
                ensurePreviewMeshUploaded(screen, batch.cpuVertices, batch.previewMesh, batch.previewVertexCount, "tacz java preview");
            }
            auto const& drawMesh  = (usePreviewMesh && batch.previewMesh && batch.previewVertexCount > 0)
                                        ? *batch.previewMesh
                                        : *batch.mesh;
            uint const  drawCount = (usePreviewMesh && batch.previewMesh && batch.previewVertexCount > 0)
                                        ? batch.previewVertexCount
                                        : batch.vertexCount;

            screen.currentShaderColor.color =
                usePreviewMesh ? mce::Color{1.f, 1.f, 1.f, 1.f} : mce::Color{1.f, 1.f, 1.f, alpha};
            screen.currentShaderColor.dirty = true;
            std::optional<model::hole::SingleBlockScope> sbScope;
            if (usePreviewMesh) sbScope.emplace(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
            drawMesh.renderMesh(
                screen,
                *material,
                *tex,
                0,
                drawCount,
                OffscreenCaptureDescription{},
                nullptr
            );
        }
        if (hasGlint && !blended) {
            try {
                bool const                     isRtx = (lighting == 1);
                static mce::MaterialPtr const  worldGlintMat(
                    mce::RenderMaterialGroup::switchable(), HashedString{"charged_creeper"}
                );
                static mce::MaterialPtr const rtxGlintMat(
                    mce::RenderMaterialGroup::common(), HashedString{"entity_alphablend"}
                );
                mce::MaterialPtr const* glintMat = isRtx
                                                       ? (rtxGlintMat.mRenderMaterialInfoPtr
                                                              ? &rtxGlintMat
                                                              : blockMaterialLocked(renderer, client, true))
                                                       : (worldGlintMat.mRenderMaterialInfoPtr ? &worldGlintMat : nullptr);
                mce::TexturePtr const* glintTexPtr = ensureGlintTileTextureLocked(client, *textures);
                if (glintMat && glintTexPtr && extractClientTexture(*glintTexPtr)) {
                    auto const                 gp = computeVanillaGlintParams();
                    std::vector<model::Vertex> glintQuads;
                    float const                normalPush = isRtx ? 0.003f : 0.002f;
                    for (auto const& batch : meshGroup->batches) {
                        if (batch.cpuVertices.size() < 4) continue;
                        glintQuads.reserve(glintQuads.size() + batch.cpuVertices.size() * 2);
                        for (int pass = 0; pass < 2; ++pass) {
                            float const ang = pass == 0 ? gp.uvRot1 : gp.uvRot2;
                            float const off = pass == 0 ? gp.uvOffset1 : gp.uvOffset2;
                            float const ca  = std::cos(ang);
                            float const sa  = std::sin(ang);
                            for (size_t q = 0; q + 3 < batch.cpuVertices.size(); q += 4) {
                                for (size_t k = 0; k < 4; ++k) {
                                    model::Vertex vtx = batch.cpuVertices[q + k];
                                    float const   lenSq = glm::dot(vtx.normal, vtx.normal);
                                    if (lenSq > 1e-12f) {
                                        vtx.pos += (vtx.normal / std::sqrt(lenSq)) * normalPush;
                                    }
                                    vtx.uv = glintTileUV(vtx.uv.x, vtx.uv.y, ca, sa, off);
                                    glintQuads.push_back(vtx);
                                }
                            }
                        }
                    }
                    if (!glintQuads.empty()) {
                        Tessellator glintTess(screen.tessellator.mBufferResourceService);
                        glintTess.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(glintQuads.size()), false);
                        if (isRtx) {
                            glintTess.color(0.80f * alpha, 0.80f * alpha, 0.80f * alpha, 0.70f * alpha);
                        } else {
                            glintTess.color(0.65f * alpha, 0.65f * alpha, 0.65f * alpha, 1.0f);
                        }
                        for (auto const& v : glintQuads) {
                            glintTess.mNextUV[0]  = v.uv;
                            glintTess.mNextUV[1]  = glm::vec2{0.9375f, 0.9375f};
                            glintTess.mNextNormal = glm::vec4(v.normal, 0.f);
                            glintTess.vertex(v.pos.x, v.pos.y, v.pos.z);
                        }
                        auto glintMesh = glintTess.end(
                            Tessellator::UploadMode::Buffered,
                            "tacz ammo box 3d glint",
                            SupplementaryFieldAutoGenerationMode{}
                        );
                        if (glintMesh.isValid()) {
                            if (!uiPass && !isRtx) {
                                if (auto* player = client.getLocalPlayer()) {
                                    if (auto* lightTex = client.getLightTexture()) {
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
                                            *lightTex,
                                            Vec2{1.f, 1.f},
                                            Vec4{0.f, 0.f, 1.f, 1.f}
                                        );
                                    }
                                }
                            }
                            screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
                            screen.currentShaderColor.dirty = true;
                            TextureVariant const glintVar{*glintTexPtr};
                            glintMesh.renderMesh(
                                screen,
                                *glintMat,
                                glintVar,
                                0,
                                static_cast<uint>(glintQuads.size()),
                                OffscreenCaptureDescription{},
                                nullptr
                            );
                        }
                    }
                }
            } catch (...) {}
        }
    } catch (...) {
        popMatrix(matrix);
        throw;
    }
    popMatrix(matrix);
    return true;
}

} // namespace

bool renderItem(
    BaseActorRenderContext&   context,
    ItemStackBase const&      item,
    workbenchrender::ItemPose pose,
    bool                      useWorldPosLighting
) {
    return renderItemImpl(context, item, pose, useWorldPosLighting, 1.0f);
}

namespace {

struct ResolvedGuiVisual {
    mce::TexturePtr                                 iconTexture;
    bool                                            enchanted = false;
    std::shared_ptr<std::vector<GuiMaskRect> const> silhouetteRects;
};

std::optional<ResolvedGuiVisual> resolveGuiVisualLocked(
    IClientInstance&   client,
    mce::TextureGroup& group,
    std::string_view   keyId,
    std::optional<int> tintRgb,
    bool               enchanted
) {
    if (!keyId.starts_with("tacz:item/") && mb::isTaczDecorationBlockName(keyId)) {
        auto* assets = ensureItemAssetsLocked(client, nullptr, group, keyId, false);
        if (!assets || !assets->guiTexture) return std::nullopt;
        return ResolvedGuiVisual{*assets->guiTexture, false, nullptr};
    }
    if (keyId.starts_with("tacz:item/") || mb::isPegboardBlockName(keyId) || mb::isDisplayCaseBlockName(keyId)
        || mb::isAmmoStorageBlockName(keyId)) {
        auto* asset = ensureJavaGuiIconLocked(client, group, keyId, tintRgb);
        if (!asset || !asset->guiTexture) return std::nullopt;
        return ResolvedGuiVisual{*asset->guiTexture, enchanted, asset->silhouetteRects};
    }
    return std::nullopt;
}

bool drawTexturedUiQuad(
    ScreenContext&          screen,
    mce::MaterialPtr const& material,
    TextureVariant const&   texture,
    float                   x0,
    float                   y0,
    float                   x1,
    float                   y1,
    mce::Color const&       color,
    char const*             debugName
) {
    Tessellator quad(screen.tessellator.mBufferResourceService);
    quad.begin({}, mce::PrimitiveMode::QuadList, 4, false);
    quad.color(1.f, 1.f, 1.f, 1.f);
    quad.mNextUV[0] = glm::vec2{0.f, 1.f}; quad.vertex(x0, y1, 0.f);
    quad.mNextUV[0] = glm::vec2{1.f, 1.f}; quad.vertex(x1, y1, 0.f);
    quad.mNextUV[0] = glm::vec2{1.f, 0.f}; quad.vertex(x1, y0, 0.f);
    quad.mNextUV[0] = glm::vec2{0.f, 0.f}; quad.vertex(x0, y0, 0.f);
    auto mesh = quad.end(Tessellator::UploadMode::Buffered, debugName, SupplementaryFieldAutoGenerationMode::None);
    if (!mesh.isValid()) return false;

    screen.currentShaderColor.color = color;
    screen.currentShaderColor.dirty = true;
    mesh.renderMesh(screen, material, texture, 0, 4, OffscreenCaptureDescription{}, nullptr);
    return true;
}

bool drawUiSilhouetteGlintOverlay(
    ScreenContext&               screen,
    mce::TexturePtr const&       glintTex,
    std::span<GuiMaskRect const> rects,
    float                        x0,
    float                        y0,
    float                        x1,
    float                        y1,
    float                        alpha,
    char const*                  debugName
) {
    if (rects.empty() || !extractClientTexture(glintTex)) return false;

    static mce::MaterialPtr const glintMat(
        mce::RenderMaterialGroup::common(), HashedString{"ui_texture_and_color_blur_additive"}
    );
    if (!glintMat.mRenderMaterialInfoPtr) return false;

    auto const                 gp = computeVanillaGlintParams();
    float const                w  = x1 - x0;
    float const                h  = y1 - y0;
    std::vector<model::Vertex> glintQuads;
    glintQuads.reserve(rects.size() * 8);
    for (int pass = 0; pass < 2; ++pass) {
        float const ang = pass == 0 ? gp.uvRot1 : gp.uvRot2;
        float const off = pass == 0 ? gp.uvOffset1 : gp.uvOffset2;
        float const ca  = std::cos(ang);
        float const sa  = std::sin(ang);
        for (auto const& r : rects) {
            float const px0 = x0 + r.u0 * w;
            float const px1 = x0 + r.u1 * w;
            float const py0 = y0 + r.v0 * h;
            float const py1 = y0 + r.v1 * h;
            model::Vertex q[4]{};
            q[0].pos = {px0, py1, 0.f}; q[0].uv = glintTileUV(r.u0, r.v1, ca, sa, off);
            q[1].pos = {px1, py1, 0.f}; q[1].uv = glintTileUV(r.u1, r.v1, ca, sa, off);
            q[2].pos = {px1, py0, 0.f}; q[2].uv = glintTileUV(r.u1, r.v0, ca, sa, off);
            q[3].pos = {px0, py0, 0.f}; q[3].uv = glintTileUV(r.u0, r.v0, ca, sa, off);
            glintQuads.insert(glintQuads.end(), std::begin(q), std::end(q));
        }
    }
    if (glintQuads.empty()) return false;

    Tessellator quad(screen.tessellator.mBufferResourceService);
    quad.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(glintQuads.size()), false);
    quad.color(0.55f * alpha, 0.55f * alpha, 0.55f * alpha, 1.0f);
    for (auto const& v : glintQuads) {
        quad.mNextUV[0] = v.uv;
        quad.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    auto mesh = quad.end(Tessellator::UploadMode::Buffered, debugName, SupplementaryFieldAutoGenerationMode::None);
    if (!mesh.isValid()) return false;

    screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
    screen.currentShaderColor.dirty = true;
    TextureVariant const glintVar{glintTex};
    mesh.renderMesh(screen, glintMat, glintVar, 0, static_cast<uint>(glintQuads.size()), OffscreenCaptureDescription{}, nullptr);
    return true;
}

bool drawGuiIconImpl(
    MinecraftUIRenderContext& context,
    std::string_view          keyId,
    std::optional<int>        tintRgb,
    bool                      enchanted,
    std::optional<int>        barWidth,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
) {
    auto const world  = shooter::worldToken();
    auto&      client = context.mClient;
    if (!world || !shooter::ownsClient(&client) || !context.mTextureGroup) return false;

    auto&      screen  = context.mScreenContext;
    auto       buffers = screen.tessellator.mBufferResourceService.lock();
    auto const key     = makeKey(client, world, context.mTextureGroup.get(), buffers.get());

    std::optional<ResolvedGuiVisual> visual;
    std::optional<mce::TexturePtr>   glintTexCopy;
    {
        std::lock_guard lock(cacheMutex);
        auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
        if (!ensureScopeLocked(key, *packs)) return false;
        visual = resolveGuiVisualLocked(client, *context.mTextureGroup, keyId, tintRgb, enchanted);
        if (visual && visual->enchanted && visual->silhouetteRects && !visual->silhouetteRects->empty()) {
            if (auto const* gt = ensureGlintTileTextureLocked(client, *context.mTextureGroup)) {
                glintTexCopy = *gt;
            }
        }
    }
    if (!visual) return false;

    auto const* data = visual->iconTexture.mClientTexture.get();
    if (!data || !data->mClientTexture.get() || data->mIsMissingTexture == IsMissingTexture::Yes) return false;
    context.drawImage(*data->mClientTexture, pos, size, {0.f, 0.f}, {1.f, 1.f}, false);
    context.flushImages(mce::Color{1.f, 1.f, 1.f, 1.f}, alpha, HashedString{"ui_textured_and_glcolor"});

    if (glintTexCopy && visual->enchanted && visual->silhouetteRects && !visual->silhouetteRects->empty()) {
        try {
            RestoreShaderColor const restore{screen.currentShaderColor, screen.currentShaderColor.color};
            drawUiSilhouetteGlintOverlay(
                screen,
                *glintTexCopy,
                *visual->silhouetteRects,
                pos.x,
                pos.y,
                pos.x + size.x,
                pos.y + size.y,
                alpha,
                "tacz ammo box gui glint"
            );
        } catch (...) {}
    }

    if (barWidth && size.x > 0.f && size.y > 0.f) {
        float const sx = size.x / 16.f;
        float const sy = size.y / 16.f;
        context.fillRectangle(
            RectangleArea{pos.x + 2.f * sx, pos.x + 15.f * sx, pos.y + 13.f * sy, pos.y + 15.f * sy},
            mce::Color{0.f, 0.f, 0.f, 1.f},
            alpha
        );
        context.fillRectangle(
            RectangleArea{
                pos.x + 2.f * sx,
                pos.x + (2.f + static_cast<float>(*barWidth)) * sx,
                pos.y + 13.f * sy,
                pos.y + 14.f * sy
            },
            mce::Color{0.f, 1.f, 0.f, 1.f},
            alpha
        );
        context.flushImages(mce::Color{1.f, 1.f, 1.f, 1.f}, 1.f, HashedString{"ui_fillColor"});
    }
    return true;
}

} // namespace

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    std::string_view          blockName,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
) {
    return drawGuiIconImpl(context, blockName, std::nullopt, false, std::nullopt, pos, size, alpha);
}

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    ItemStackBase const&      item,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
) {
    if (!isCustomBlockGuiItem(item)) return false;
    if (isAmmoBoxItem(item)) {
        AmmoBoxInfo const        info      = readAmmoBoxInfo(item);
        std::string_view const   modelId   = ammoBoxModelId(info);
        bool const               enchanted = info.creative || info.allTypeCreative || item.isEnchanted();
        auto const               packs     = TaczMod::getInstance().gunPacksSnapshot();
        std::optional<int> const barWidth  = ammoBoxBarWidth(info, packs.get());
        return drawGuiIconImpl(
            context,
            modelId,
            static_cast<int>(info.colorRgb),
            enchanted,
            barWidth,
            pos,
            size,
            alpha
        );
    }
    std::string const blockName = item.getTypeName();
    return drawGuiIconImpl(
        context,
        blockName,
        mb::isPegboardBlockName(blockName) ? readPegboardItemColor(item) : std::nullopt,
        false,
        std::nullopt,
        pos,
        size,
        alpha
    );
}

bool drawGuiQuad(
    BaseActorRenderContext& context,
    ItemStackBase const&    item,
    float                   x,
    float                   y,
    float                   scale,
    float                   alpha,
    float                   light
) {
    if (!isCustomBlockGuiItem(item)) return false;
    float const iconSize = 16.f * scale;
    if (!(iconSize > 0.f) || !std::isfinite(iconSize) || !std::isfinite(x) || !std::isfinite(y)) return false;

    auto const world    = shooter::worldToken();
    auto&      client   = context.mClientInstance;
    auto       textures = client.getTextureGroup();
    if (!world || !shooter::ownsClient(&client) || !textures) return false;

    auto&      screen  = context.mScreenContext;
    auto       buffers = screen.tessellator.mBufferResourceService.lock();
    auto const key     = makeKey(client, world, textures.get(), buffers.get());

    bool const         isBox = isAmmoBoxItem(item);
    std::string        keyId;
    std::optional<int> tintRgb;
    bool               enchanted = false;
    std::optional<int> barWidth;

    std::optional<ResolvedGuiVisual> visual;
    std::optional<mce::TexturePtr>   whiteTexCopy;
    std::optional<mce::TexturePtr>   glintTexCopy;
    {
        std::lock_guard lock(cacheMutex);
        auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
        if (!ensureScopeLocked(key, *packs)) return false;

        if (isBox) {
            AmmoBoxInfo const info = readAmmoBoxInfo(item);
            keyId                  = std::string(ammoBoxModelId(info));
            tintRgb                = static_cast<int>(info.colorRgb);
            enchanted              = info.creative || info.allTypeCreative || item.isEnchanted();
            barWidth               = ammoBoxBarWidth(info, packs.get());
        } else {
            keyId   = item.getTypeName();
            tintRgb = mb::isPegboardBlockName(keyId) ? readPegboardItemColor(item) : std::nullopt;
        }
        visual = resolveGuiVisualLocked(client, *textures, keyId, tintRgb, enchanted);
        if (visual && barWidth) {
            if (auto const* wt = ensureWhiteTextureLocked(client, *textures)) {
                whiteTexCopy = *wt;
            }
        }
        if (visual && visual->enchanted && visual->silhouetteRects && !visual->silhouetteRects->empty()) {
            if (auto const* gt = ensureGlintTileTextureLocked(client, *textures)) {
                glintTexCopy = *gt;
            }
        }
    }
    if (!visual) return false;

    mce::MaterialPtr const material(mce::RenderMaterialGroup::common(), HashedString{"ui_textured_and_glcolor"});
    if (!material.mRenderMaterialInfoPtr) return false;

    RestoreShaderColor const restore{screen.currentShaderColor, screen.currentShaderColor.color};
    mce::Color const         iconCol{light, light, light, alpha};
    if (!drawTexturedUiQuad(
            screen,
            material,
            visual->iconTexture,
            x,
            y,
            x + iconSize,
            y + iconSize,
            iconCol,
            "tacz deco gui"
        )) {
        return false;
    }
    if (glintTexCopy && visual->enchanted && visual->silhouetteRects && !visual->silhouetteRects->empty()) {
        try {
            drawUiSilhouetteGlintOverlay(
                screen,
                *glintTexCopy,
                *visual->silhouetteRects,
                x,
                y,
                x + iconSize,
                y + iconSize,
                alpha,
                "tacz deco gui glint"
            );
        } catch (...) {}
    }
    if (barWidth && whiteTexCopy) {
        TextureVariant const whiteTex = *whiteTexCopy;
        drawTexturedUiQuad(
            screen,
            material,
            whiteTex,
            x + 2.f * scale,
            y + 13.f * scale,
            x + 15.f * scale,
            y + 15.f * scale,
            mce::Color{0.f, 0.f, 0.f, alpha},
            "tacz ammo box bar bg"
        );
        drawTexturedUiQuad(
            screen,
            material,
            whiteTex,
            x + 2.f * scale,
            y + 13.f * scale,
            x + (2.f + static_cast<float>(*barWidth)) * scale,
            y + 14.f * scale,
            mce::Color{0.f, light, 0.f, alpha},
            "tacz ammo box bar fill"
        );
    }
    return true;
}

void onPackReload() {
    {
        std::lock_guard lock(cacheMutex);
        boundPackGeneration = 0;
        releaseAllLocked("pack reload");
    }
    std::lock_guard lock(slotCacheMutex);
    slotActorCache.clear();
}

void releaseWorld() {
    {
        std::lock_guard lock(cacheMutex);
        releaseAllLocked("world exit");
    }
    {
        std::lock_guard lock(stateMutex);
        latestClientTick = 0;
        targetAnims.clear();
        statueParticles.clear();
    }
    std::lock_guard lock(slotCacheMutex);
    slotActorCache.clear();
}

void drawDisplaySlotPreview(LevelRendererPlayer const& renderer, BaseActorRenderContext& context) {
    drawDisplaySlotPreviewImpl(renderer, context);
}

} // namespace tacz::client::blockrender
